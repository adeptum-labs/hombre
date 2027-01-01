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

#include "failing_memory.hpp"
#include "gfx_rig.hpp"
#include "hid_mouse.hpp"
#include "intuition_rig.hpp"
#include "libs/chrome/chrome.hpp"
#include "libs/chrome/chrome_amiga.hpp"
#include "libs/chrome/chrome_skins.hpp"
#include "libs/chrome_palette.hpp"
#include "libs/display_modes.hpp"
#include "libs/keymap_library/keymap_library.hpp"
#include "libs/raster.hpp"
#include "libs/utility/utility.hpp"
#include "hardware/video_timing.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using gfx_test::Base;
using gfx_test::GfxRig;
using gfx_test::kData;
using gfx_test::logged;
using namespace intuition_test;

namespace hombre {

// The requester state EasyRequestArgs keeps is not part of its public API;
// the tests read it to aim the pointer and to count the buttons.
struct IntuitionTest {
    static u32 alert_screen(const Intuition& g) { return g.alert_.screen; }

    static void end_task(Intuition& g, u32 task) { Intuition::task_ended(&g, task, false); }

    static u32 button_count(const Intuition& g, u32 window) {
        const Intuition::Requester* req = g.find_requester(window);
        return req != nullptr ? req->button_count : 0;
    }

    static Rect button(const Intuition& g, u32 window, u32 index) {
        const Intuition::Requester* req = g.find_requester(window);
        if (req == nullptr || index >= req->button_count) {
            return Rect{0, 0, -1, -1};
        }
        return req->buttons[index];
    }

    static u32 text_runs(const Intuition& g, u32 window) {
        const Intuition::Requester* req = g.find_requester(window);
        return req != nullptr ? req->run_count : 0;
    }

    static u32 text_bytes(const Intuition& g, u32 window) {
        const Intuition::Requester* req = g.find_requester(window);
        return req != nullptr ? req->text_bytes : 0;
    }

    static Rect text_box(const Intuition& g, u32 window) {
        const Intuition::Requester* req = g.find_requester(window);
        return req != nullptr ? req->text_box : Rect{0, 0, -1, -1};
    }

    static std::string label(const Intuition& g, u32 window, u32 index) {
        const Intuition::Requester* req = g.find_requester(window);
        if (req == nullptr || index >= req->button_count) {
            return std::string();
        }
        return std::string(req->labels[index], req->label_length[index]);
    }

    static u32 requester_window(const Intuition& g) {
        return g.requesters_.empty() ? 0 : g.requesters_[0].window;
    }

    // Everything Intuition keeps for screens, windows, queued messages,
    // requesters and gadget hooks.
    static usize records_kept(const Intuition& g) {
        return g.screens_.size() + g.windows_.size() + g.messages_.size() +
               g.screen_records_.size() + g.window_records_.size() + g.requesters_.size() +
               g.gadget_hooks_.size();
    }

    static const Intuition::ScreenModePrefs& screen_mode(const Intuition& g) {
        return g.wb_mode_;
    }

    static void show_front_mode(Intuition& g, u32 mode_id) { g.show_front_mode(mode_id); }

    // Whether the screen has seen the display's last palette change, and
    // how many changes wait.
    static bool palette_seen(const Intuition& g, u32 screen) {
        const Intuition::ScreenRecord* rec = g.find_screen_record(screen);
        return rec != nullptr && g.display_ != nullptr &&
               rec->palette_gen == g.display_->palette_gen;
    }

    static bool copper_full(const Intuition& g, u32 screen) {
        const Intuition::ScreenRecord* rec = g.find_screen_record(screen);
        return rec != nullptr && rec->copper_full;
    }

    static bool copper_beyond(const Intuition& g, u32 screen) {
        const Intuition::ScreenRecord* rec = g.find_screen_record(screen);
        return rec != nullptr && rec->copper_beyond;
    }

    static usize changes_waiting(const Intuition& g) { return g.changes_.size(); }
};

}

namespace {

constexpr u32 kTagList = kData + 0x100;
constexpr u32 kWinTitle = kData + 0x600;
constexpr u32 kMenu = kData + 0x700;
constexpr u32 kMenu2 = kData + 0x750;
constexpr u32 kItem0 = kData + 0x7A0;
constexpr u32 kItem1 = kData + 0x7E0;
constexpr u32 kItem2 = kData + 0x820;
constexpr u32 kSub0 = kData + 0x860;
constexpr u32 kSub1 = kData + 0x8A0;
constexpr u32 kMenuA = kData + 0xB00;
constexpr u32 kMenuB = kData + 0xB80;
constexpr u32 kItemA0 = kData + 0xC00;
constexpr u32 kItemA1 = kData + 0xC40;
constexpr u32 kItemA2 = kData + 0xC80;
constexpr u32 kItemB0 = kData + 0xD00;
constexpr u32 kItemB1 = kData + 0xD40;
constexpr u32 kSubItem0 = kData + 0xD80;
constexpr u32 kSubItem1 = kData + 0xDC0;
constexpr u32 kFillA0 = kData + 0xE00;
constexpr u32 kFillA1 = kData + 0xE20;
constexpr u32 kFillA2 = kData + 0xE40;
constexpr u32 kFillB0 = kData + 0xE80;
constexpr u32 kFillB1 = kData + 0xEA0;
constexpr u32 kFillSub0 = kData + 0xEC0;
constexpr u32 kFillSub1 = kData + 0xEE0;
constexpr u32 kTextA0 = kData + 0xF00;
constexpr u32 kTextA1 = kData + 0xF20;
constexpr u32 kTextA2 = kData + 0xF40;
constexpr u32 kTextB0 = kData + 0xF80;
constexpr u32 kTextB1 = kData + 0xFA0;
constexpr u32 kTextSub0 = kData + 0xFC0;
constexpr u32 kTextSub1 = kData + 0xFE0;
constexpr u32 kMenuFile = kData + 0x1080;
constexpr u32 kMenuEdit = kData + 0x10A0;
constexpr u32 kEasy = kData + 0x2000;
constexpr u32 kEasyTitle = kData + 0x2040;
constexpr u32 kEasyText = kData + 0x2080;
constexpr u32 kEasyGadgets = kData + 0x20C0;
constexpr u32 kEasyArgs = kData + 0x2100;
constexpr u32 kEasyArg0 = kData + 0x2140;
constexpr u32 kEasyArg1 = kData + 0x2180;
constexpr u32 kEasyArg2 = kData + 0x21C0;
constexpr u32 kIdcmpOut = kData + 0x2200;
constexpr u32 kEasyMessage = kData + 0x2240;
constexpr u32 kEasyTask = kData + 0x2280;
constexpr u32 kIPrefs = kData + 0x2300;
constexpr u32 kAutoBodyText0 = kData + 0x2400;
constexpr u32 kAutoBodyText1 = kData + 0x2440;
constexpr u32 kAutoPosText = kData + 0x2480;
constexpr u32 kAutoNegText = kData + 0x24C0;
constexpr u32 kAutoBody0 = kData + 0x2500;
constexpr u32 kAutoBody1 = kData + 0x2520;
constexpr u32 kAutoPos = kData + 0x2540;
constexpr u32 kAutoNeg = kData + 0x2560;
constexpr u32 kAlertText = kData + 0x4000;

// struct Menu, struct MenuItem and struct IntuiText
constexpr u32 mu_NextMenu = 0;
constexpr u32 mu_LeftEdge = 4;
constexpr u32 mu_TopEdge = 6;
constexpr u32 mu_Width = 8;
constexpr u32 mu_Height = 10;
constexpr u32 mu_Flags = 12;
constexpr u32 mu_MenuName = 14;
constexpr u32 mu_FirstItem = 18;
constexpr u32 mi_NextItem = 0;
constexpr u32 mi_LeftEdge = 4;
constexpr u32 mi_TopEdge = 6;
constexpr u32 mi_Width = 8;
constexpr u32 mi_Height = 10;
constexpr u32 mi_Flags = 12;
constexpr u32 mi_MutualExclude = 14;
constexpr u32 mi_ItemFill = 18;
constexpr u32 mi_Command = 26;
constexpr u32 mi_SubItem = 28;
constexpr u32 mi_NextSelect = 32;
constexpr u32 it_LeftEdge = 4;
constexpr u32 it_TopEdge = 6;
constexpr u32 it_IText = 12;
constexpr u32 it_NextText = 16;
constexpr u16 MENUENABLED = 0x0001;
constexpr u16 CHECKIT = 0x0001;
constexpr u16 ITEMTEXT = 0x0002;
constexpr u16 MENUTOGGLE = 0x0008;
constexpr u16 ITEMENABLED = 0x0010;
constexpr u16 HIGHCOMP = 0x0040;
constexpr u16 CHECKED = 0x0100;
constexpr u16 MENUNULL = 0xFFFF;
constexpr u32 IDCMP_MENUPICK = 0x00000100;
constexpr u32 kMenuIdcmp = IDCMP_MENUPICK | IDCMP_MOUSEBUTTONS;
constexpr u32 WFLG_RMBTRAP = 0x00010000;
constexpr u32 WFLG_MENUSTATE = 0x00008000;
constexpr u16 COMMSEQ = 0x0004;

// struct DrawInfo
constexpr u32 dri_NumPens = 2;
constexpr u32 dri_Pens = 4;
constexpr u32 dri_Font = 8;
constexpr u32 dri_Depth = 12;

// struct Image
constexpr u32 img_LeftEdge = 0;
constexpr u32 img_TopEdge = 2;
constexpr u32 img_Width = 4;
constexpr u32 img_Height = 6;
constexpr u32 img_Depth = 8;
constexpr u32 img_ImageData = 10;
constexpr u32 img_PlanePick = 14;
constexpr u32 img_PlaneOnOff = 15;
constexpr u32 img_NextImage = 16;

u32 put_image(GfxRig& r, u32 at, i32 left, i32 top, u32 width, u32 height, u32 depth, u32 data,
              u32 plane_pick, u32 plane_on_off, u32 next = 0) {
    r.put16(at + img_LeftEdge, static_cast<u32>(left));
    r.put16(at + img_TopEdge, static_cast<u32>(top));
    r.put16(at + img_Width, width);
    r.put16(at + img_Height, height);
    r.put16(at + img_Depth, depth);
    r.put32(at + img_ImageData, data);
    r.put8(at + img_PlanePick, plane_pick);
    r.put8(at + img_PlaneOnOff, plane_on_off);
    r.put32(at + img_NextImage, next);
    return at;
}

void draw_image_at(GfxRig& r, u32 rp, u32 image, i32 left, i32 top) {
    r.cpu().a[0] = rp;
    r.cpu().a[1] = image;
    r.cpu().d[0] = static_cast<u32>(left);
    r.cpu().d[1] = static_cast<u32>(top);
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DrawImage), ExitReason::Halt);
}

void erase_image_at(GfxRig& r, u32 rp, u32 image, i32 left, i32 top) {
    r.cpu().a[0] = rp;
    r.cpu().a[1] = image;
    r.cpu().d[0] = static_cast<u32>(left);
    r.cpu().d[1] = static_cast<u32>(top);
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::EraseImage), ExitReason::Halt);
}

void draw_image_state_at(GfxRig& r, u32 rp, u32 image, i32 left, i32 top, u32 state,
                         u32 draw_info = 0) {
    r.cpu().a[0] = rp;
    r.cpu().a[1] = image;
    r.cpu().d[0] = static_cast<u32>(left);
    r.cpu().d[1] = static_cast<u32>(top);
    r.cpu().d[2] = state;
    r.cpu().a[2] = draw_info;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DrawImageState), ExitReason::Halt);
}

u32 open_tags(GfxRig& r, u32 new_screen, u32 tags) {
    r.cpu().a[0] = new_screen;
    r.cpu().a[1] = tags;
    return r.result(Base::Intuition, intuition_lvo::OpenScreenTagList);
}

void set_iprefs(GfxRig& r, u32 prefs, u32 size, u32 type) {
    r.cpu().a[0] = prefs;
    r.cpu().d[0] = size;
    r.cpu().d[1] = type;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::SetIPrefs), 0u);
}

// One type 8 palette record, then the terminator.
u32 put_palette_pref(GfxRig& r, u32 pen, u32 red, u32 green, u32 blue) {
    r.put16(kIPrefs, pen);
    r.put16(kIPrefs + 2, red);
    r.put16(kIPrefs + 4, green);
    r.put16(kIPrefs + 6, blue);
    r.put16(kIPrefs + 8, 0xFFFF);
    return 10;
}

// A type 9 header and the 13 words of the 3.1 pens, with bar_block in
// BARBLOCKPEN's place.
u32 put_pen_prefs(GfxRig& r, u32 kind, u32 bar_block) {
    const u32 pens[13] = {0, 1, 1, 2, 1, 3, 1, 0, 2, 1, bar_block, 1, 0xFFFF};
    r.put16(kIPrefs, 13);
    r.put16(kIPrefs + 2, kind);
    r.put32(kIPrefs + 4, 0);
    for (u32 i = 0; i < 13; ++i) {
        r.put16(kIPrefs + 8 + i * 2, pens[i]);
    }
    return 8 + 13 * 2;
}

// A struct IFontPrefs at prefs: the TextAttr, the name it points to and
// the word for what the font is.
u32 put_font_prefs(GfxRig& r, u32 prefs, const char* name, u32 y_size, u32 type) {
    r.put32(prefs + ta_Name, prefs + TextAttr_SIZEOF);
    r.put16(prefs + ta_YSize, y_size);
    r.put8(prefs + ta_Style, 0);
    r.put8(prefs + ta_Flags, 0);
    r.str(prefs + TextAttr_SIZEOF, name);
    r.put16(prefs + 44, type);
    return 46;
}

// The hasklig font of y_size, opened through the OpenFont vector and
// closed again: the TextFont address whose accessors the test reads.
u32 font_address(GfxRig& r, u32 y_size) {
    r.str(kBuffer + 0x40, "hasklig.font");
    r.put32(kBuffer + ta_Name, kBuffer + 0x40);
    r.put16(kBuffer + ta_YSize, y_size);
    r.put8(kBuffer + ta_Style, 0);
    r.put8(kBuffer + ta_Flags, 0);
    r.cpu().a[0] = kBuffer;
    const u32 font = r.result(Base::Graphics, graphics_lvo::OpenFont);
    CHECK(font != 0);
    r.cpu().a[1] = font;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::CloseFont), ExitReason::Halt);
    CHECK_EQ(r.get16(font + tf_Accessors), 0u);
    return font;
}

// What the Workbench hooks of CloseWorkBench and OpenWorkBench did.
struct WorkbenchHookState {
    u32 closes = 0;
    u32 opens = 0;
};

bool close_workbench_hook(void* ctx) {
    ++static_cast<WorkbenchHookState*>(ctx)->closes;
    return true;
}

void open_workbench_hook(void* ctx) {
    ++static_cast<WorkbenchHookState*>(ctx)->opens;
}

u32 screen_pixel(GfxRig& r, u32 screen, i32 x, i32 y) {
    r.cpu().a[1] = screen + sc_RastPort;
    r.cpu().d[0] = static_cast<u32>(x);
    r.cpu().d[1] = static_cast<u32>(y);
    return r.result(Base::Graphics, graphics_lvo::ReadPixel);
}

bool refreshed(GfxRig& r, u32 screen, i32 x0, i32 y0, i32 x1, i32 y1) {
    for (usize i = 0; i < r.refreshes.size(); ++i) {
        const Rect& d = r.refreshes[i];
        if (r.refreshed_screens[i] == screen && d.x0 == x0 && d.y0 == y0 && d.x1 == x1 &&
            d.y1 == y1) {
            return true;
        }
    }
    return false;
}

// The free heap in 4096-byte blocks, measured by allocating until it is
// exhausted and freeing the blocks again.
u32 heap_capacity(GfxRig& r) {
    std::vector<u32> blocks;
    for (;;) {
        const u32 at = r.exec.raw_alloc(4096, MEMF_PUBLIC);
        if (at == 0) {
            break;
        }
        blocks.push_back(at);
    }
    const u32 count = static_cast<u32>(blocks.size());
    for (u32 at : blocks) {
        r.exec.raw_free(at, 4096);
    }
    return count;
}

u32 open_win_tags(GfxRig& r, u32 new_window, u32 tags) {
    r.cpu().a[0] = new_window;
    r.cpu().a[1] = tags;
    return r.result(Base::Intuition, intuition_lvo::OpenWindowTagList);
}

std::vector<u8> screen_planes(GfxRig& r, u32 screen) {
    const u32 bitmap = screen + sc_BitMap;
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    const u32 rows = r.get16(bitmap + bm_Rows);
    const u32 bytes = bpr * rows;
    const u32 plane0 = r.get32(bitmap + bm_Planes);
    const u32 plane1 = r.get32(bitmap + bm_Planes + 4);
    std::vector<u8> out(bytes * 2);
    for (u32 i = 0; i < bytes; ++i) {
        out[i] = static_cast<u8>(r.get8(plane0 + i));
        out[bytes + i] = static_cast<u8>(r.get8(plane1 + i));
    }
    return out;
}

std::vector<u8> window_planes(GfxRig& r, u32 window) {
    const u32 rp = r.get32(window + wd_RPort);
    const u32 bitmap = r.get32(rp + rp_BitMap);
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    const u32 rows = r.get16(bitmap + bm_Rows);
    const u32 bytes = bpr * rows;
    std::vector<u8> out(bytes * 2);
    for (u32 plane = 0; plane < 2; ++plane) {
        const u32 base = r.get32(bitmap + bm_Planes + plane * 4);
        for (u32 i = 0; i < bytes; ++i) {
            out[plane * bytes + i] = static_cast<u8>(r.get8(base + i));
        }
    }
    return out;
}

bool changed_only_inside(const std::vector<u8>& before, const std::vector<u8>& after, u32 bpr,
                         u32 rows, i32 x0, i32 y0, i32 x1, i32 y1) {
    const u32 bytes = bpr * rows;
    const u32 bx0 = static_cast<u32>(x0) >> 3;
    const u32 bx1 = static_cast<u32>(x1) >> 3;
    for (u32 plane = 0; plane < 2; ++plane) {
        for (u32 row = 0; row < rows; ++row) {
            for (u32 byte = 0; byte < bpr; ++byte) {
                const u32 at = plane * bytes + row * bpr + byte;
                if (after[at] == before[at]) {
                    continue;
                }
                if (row < static_cast<u32>(y0) || row > static_cast<u32>(y1) || byte < bx0 ||
                    byte > bx1) {
                    return false;
                }
            }
        }
    }
    return true;
}

void screen_font_is_a_textattr_naming_topaz() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 attr = r.get32(screen + sc_Font);
    CHECK(attr != 0);
    CHECK_EQ(r.get16(attr + ta_YSize), 8u);
    CHECK(r.read_str(r.get32(attr + ta_Name)) == "topaz.font");
}

// A quiet screen shows no title bar, so a window opens where it asks.
void windows_of_a_quiet_screen_open_where_they_ask() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    r.put16(kNewScreen + ns_Type, CUSTOMSCREEN | SCREENQUIET);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    CHECK(r.get8(screen + sc_BarHeight) > 3);
    put_new_window(r, kNewWindow, 20, 3, 200, 100, 0, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get16(window + wd_TopEdge), 3u);
}

void open_screen_builds_struct_bitmap_and_colormap() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_Width), 640u);
    CHECK_EQ(r.get16(screen + sc_Height), 400u);
    CHECK_EQ(r.get8(screen + sc_BarHeight), 14u);
    CHECK_EQ(r.get8(screen + sc_WBorTop), 6u);
    CHECK_EQ(r.get8(screen + sc_WBorLeft), 2u);
    CHECK_EQ(r.get8(screen + sc_WBorRight), 2u);
    CHECK_EQ(r.get8(screen + sc_WBorBottom), 2u);
    CHECK_EQ(r.get8(screen + sc_DetailPen), 0u);
    CHECK_EQ(r.get8(screen + sc_BlockPen), 1u);
    CHECK_EQ(r.get32(screen + sc_Title), 0u);

    const u32 bitmap = screen + sc_BitMap;
    CHECK_EQ(r.get8(bitmap + bm_Flags), 0u);
    CHECK_EQ(r.get8(bitmap + bm_Depth), 2u);
    CHECK_EQ(r.get16(bitmap + bm_BytesPerRow), 80u);
    CHECK_EQ(r.get16(bitmap + bm_Rows), 400u);
    CHECK(r.get32(bitmap + bm_Planes) != 0);
    CHECK(r.get32(bitmap + bm_Planes + 4) != 0);
    for (u32 plane = 2; plane < 8; ++plane) {
        CHECK_EQ(r.get32(bitmap + bm_Planes + plane * 4), 0u);
    }

    const u32 vp = screen + sc_ViewPort;
    const u32 map = r.get32(vp + vp_ColorMap);
    CHECK(map != 0);
    CHECK_EQ(r.get16(vp + vp_DWidth), 640u);
    CHECK_EQ(r.get16(vp + vp_DHeight), 400u);
    CHECK_EQ(r.get8(map + cm_Type), COLORMAP_TYPE_V39);
    CHECK_EQ(r.get16(map + cm_Count), 32u);
    CHECK_EQ(r.get16(map + cm_Bp_0_base), 0u);
    CHECK_EQ(r.get16(map + cm_Bp_1_base), 8u);
    CHECK_EQ(r.get16(map + cm_SpriteBase_Even), 16u);
    CHECK_EQ(r.get16(map + cm_SpriteBase_Odd), 16u);
    const u32 colors = r.get32(map + cm_ColorTable);
    const u32 low_colors = r.get32(map + cm_LowColorBits);
    CHECK(colors != 0);
    CHECK(low_colors != 0);
    CHECK_EQ(r.get16(colors), 0x0AAAu);
    CHECK_EQ(r.get16(colors + 2), 0x0000u);
    CHECK_EQ(r.get16(colors + 4), 0x0FFFu);
    CHECK_EQ(r.get16(colors + 6), 0x068Bu);
    CHECK_EQ(r.get16(low_colors), 0x0AAAu);
    CHECK_EQ(r.get16(low_colors + 2), 0x0000u);
    CHECK_EQ(r.get16(low_colors + 4), 0x0FFFu);
    CHECK_EQ(r.get16(low_colors + 6), 0x068Bu);

    CHECK_EQ(r.intuition.front_screen(), screen);
    CHECK_EQ(r.display.front_screen, screen);
}

void open_screen_clears_and_draws_title_bar() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    // The bar is BARBLOCKPEN with BARTRIMPEN under it.
    CHECK_EQ(screen_pixel(r, screen, 5, 5), 2u);
    CHECK_EQ(screen_pixel(r, screen, 0, 0), 2u);
    CHECK_EQ(screen_pixel(r, screen, 639, 13), 2u);
    CHECK_EQ(screen_pixel(r, screen, 0, 14), 1u);
    CHECK_EQ(screen_pixel(r, screen, 5, 14), 1u);
    CHECK_EQ(screen_pixel(r, screen, 639, 14), 1u);
    CHECK_EQ(screen_pixel(r, screen, 5, 15), 0u);
    CHECK_EQ(screen_pixel(r, screen, 10, 300), 0u);
    CHECK_EQ(screen_pixel(r, screen, 639, 399), 0u);
}

void open_screen_makes_it_front_and_refreshes_the_whole_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    CHECK_EQ(r.display.front_screen, screen);
    CHECK(!r.refreshes.empty());
    CHECK_EQ(r.refreshes[0].x0, 0);
    CHECK_EQ(r.refreshes[0].y0, 0);
    CHECK_EQ(r.refreshes[0].x1, 639);
    CHECK_EQ(r.refreshes[0].y1, 399);
    CHECK(refreshed(r, screen, 0, 0, 639, 399));
}

// Every screen has a RasInfo with its bitmap, and the display is told which
// screens it shows: the front one alone while it is at the top.
void screens_publish_their_view() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    CHECK(first != 0 && second != 0);
    const u32 ras_info = r.get32(second + sc_ViewPort + vp_RasInfo);
    CHECK(ras_info != 0);
    CHECK_EQ(r.get32(ras_info + ri_BitMap), second + sc_BitMap);
    CHECK_EQ(r.display.shown_count, 1u);
    CHECK_EQ(r.display.shown[0].screen, second);
    CHECK_EQ(r.display.shown[0].bitmap, second + sc_BitMap);
    CHECK_EQ(u32{r.display.shown[0].view_width}, 640u);
    CHECK_EQ(u32{r.display.shown[0].view_height}, 400u);
}

// A NewScreen's TopEdge places the screen, and the one behind shows above
// it; closing the front one leaves the other alone at the top.
void top_edge_places_a_new_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    r.put16(kNewScreen + ns_TopEdge, 100);
    const u32 second = open_new(r, kNewScreen);
    CHECK_EQ(r.get16(second + sc_TopEdge), 100u);
    CHECK_EQ(r.get16(second + sc_ViewPort + vp_DyOffset), 100u);
    CHECK_EQ(r.display.shown_count, 2u);
    CHECK_EQ(u32{r.display.shown[0].top}, 100u);
    CHECK_EQ(r.display.shown[1].screen, first);
    r.cpu().a[0] = second;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
    CHECK_EQ(r.display.shown_count, 1u);
    CHECK_EQ(r.display.shown[0].screen, first);
}

void move(GfxRig& r, u32 screen, i32 dy) {
    r.cpu().a[0] = screen;
    r.cpu().d[0] = 0;
    r.cpu().d[1] = static_cast<u32>(dy);
    r.call(Base::Intuition, intuition_lvo::MoveScreen);
}

// MoveScreen moves as far as it may: the title bar stays on the view, the
// top no higher than row 0. The screen behind shows above a moved one.
void move_screen_moves_as_far_as_it_may() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    move(r, second, 100);
    CHECK_EQ(r.get16(second + sc_TopEdge), 100u);
    CHECK_EQ(r.display.shown_count, 2u);
    CHECK_EQ(r.display.shown[0].screen, second);
    CHECK_EQ(r.display.shown[1].screen, first);
    CHECK_EQ(r.refreshed_screens.back(), second);
    move(r, second, 1000);
    CHECK_EQ(r.get16(second + sc_TopEdge),
             static_cast<u32>(400 - chrome::Metrics{}.bar_height() - 1));
    move(r, second, -2000);
    CHECK_EQ(r.get16(second + sc_TopEdge), 0u);
    CHECK_EQ(r.get16(second + sc_LeftEdge), 0u);
    CHECK_EQ(r.display.shown_count, 1u);
}

// A screen opened with SA_Draggable FALSE moves only with SPOS_FORCEDRAG.
void screen_position_moves_a_fixed_screen_only_when_forced() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 tags = r.tags(kTagList, {{SA_Draggable, 0}, {TAG_DONE, 0}});
    const u32 screen = open_tags(r, kNewScreen, tags);
    const auto position = [&](u32 flags, i32 y) {
        r.cpu().a[0] = screen;
        r.cpu().d[0] = flags;
        r.cpu().d[1] = 0;
        r.cpu().d[2] = static_cast<u32>(y);
        r.cpu().d[3] = 0;
        r.cpu().d[4] = 0;
        r.call(Base::Intuition, intuition_lvo::ScreenPosition);
    };
    position(SPOS_ABSOLUTE, 50);
    CHECK_EQ(r.get16(screen + sc_TopEdge), 0u);
    position(SPOS_ABSOLUTE | SPOS_FORCEDRAG, 50);
    CHECK_EQ(r.get16(screen + sc_TopEdge), 50u);
    move(r, screen, 10);
    CHECK_EQ(r.get16(screen + sc_TopEdge), 50u);
    position(SPOS_RELATIVE | SPOS_FORCEDRAG, -20);
    CHECK_EQ(r.get16(screen + sc_TopEdge), 30u);
}

// Relative moves left for later while another task holds IntuitionBase
// add up when they are made.
void relative_screen_moves_left_for_later_add_up() {
    GfxRig r;
    constexpr u32 holder = kData + 0x900;
    constexpr u32 mover = kData + 0x980;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    r.exec.set_this_task(holder);
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::LockIBase), 0u);
    r.exec.set_this_task(mover);
    for (u32 i = 0; i < 100; ++i) {
        move(r, screen, 1);
    }
    CHECK_EQ(r.get16(screen + sc_TopEdge), 0u);
    r.exec.set_this_task(holder);
    r.cpu().a[0] = 0;
    r.call(Base::Intuition, intuition_lvo::UnlockIBase);
    r.intuition.run_input();
    CHECK_EQ(r.get16(screen + sc_TopEdge), 100u);
}

// ScreenPosition takes any LONG: the extremes move the screen as far as
// it may, without overflowing.
void screen_position_takes_the_extreme_longs() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    const u32 lowest = static_cast<u32>(400 - chrome::Metrics{}.bar_height() - 1);
    const auto position = [&](u32 flags, u32 y1, u32 y2) {
        r.cpu().a[0] = screen;
        r.cpu().d[0] = flags;
        r.cpu().d[1] = 0;
        r.cpu().d[2] = y1;
        r.cpu().d[3] = 0;
        r.cpu().d[4] = y2;
        r.call(Base::Intuition, intuition_lvo::ScreenPosition);
        return r.get16(screen + sc_TopEdge);
    };
    position(SPOS_ABSOLUTE, 50, 0);
    CHECK_EQ(position(SPOS_RELATIVE, 0x7FFFFFFFu, 0), lowest);
    CHECK_EQ(position(SPOS_RELATIVE, 0x7FFFFFFFu, 0), lowest);
    CHECK_EQ(position(SPOS_RELATIVE, 0x80000000u, 0), 0u);
    CHECK_EQ(position(SPOS_RELATIVE, 0x80000000u, 0), 0u);
    CHECK_EQ(position(SPOS_ABSOLUTE, 0x7FFFFFFFu, 0), lowest);
    CHECK_EQ(position(SPOS_ABSOLUTE, 0x80000000u, 0), 0u);
    CHECK_EQ(position(SPOS_MAKEVISIBLE, 0x80000000u, 0x80000000u), lowest);
    CHECK_EQ(position(SPOS_MAKEVISIBLE, 0x7FFFFFFFu, 0x7FFFFFFFu), 0u);
}

// ScreenDepth orders a screen; WBenchToFront and WBenchToBack order the
// default screen and say 0 without one.
void screen_depth_and_wbench_calls_order_the_screens() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    const auto depth = [&](u32 screen, u32 flags) {
        r.cpu().a[0] = screen;
        r.cpu().d[0] = flags;
        r.cpu().a[1] = 0;
        r.call(Base::Intuition, intuition_lvo::ScreenDepth);
    };
    depth(second, SDEPTH_TOBACK);
    CHECK_EQ(r.intuition.front_screen(), first);
    depth(second, SDEPTH_TOFRONT);
    CHECK_EQ(r.intuition.front_screen(), second);
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::WBenchToFront), 0u);
    r.intuition.set_default_screen(first);
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::WBenchToFront), 1u);
    CHECK_EQ(r.intuition.front_screen(), first);
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::WBenchToBack), 1u);
    CHECK_EQ(r.intuition.front_screen(), second);
}

// With the front screen moved down, a click above it reaches the window
// of the screen behind, in that screen's pixels, and every screen knows
// where the pointer is on it.
void a_click_above_a_moved_screen_reaches_the_screen_behind() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, first, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    r.cpu().a[0] = window;
    r.cpu().d[0] = IDCMP_MOUSEBUTTONS;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);
    const u32 port = r.get32(window + wd_UserPort);
    const u32 second = open_new(r, kNewScreen);
    move(r, second, 200);
    r.intuition.pointer_event(80, 90, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(80, 90, 0, 0, kMouseLeft, false);
    const u32 head = r.get32(port + mp_MsgList + LH_HEAD);
    CHECK(r.get32(head + LN_SUCC) != 0);
    CHECK_EQ(r.get16(first + sc_MouseY), 90u);
    CHECK_EQ(static_cast<i16>(r.get16(second + sc_MouseY)), -110);
}

// Input that cannot wait waits for the locks of the screen the pointer is
// over: while another task holds the Layer_Info of the screen behind, a
// move over it is left in the queue, and a move over the front screen goes.
void pointer_input_waits_for_the_screen_under_the_pointer() {
    GfxRig r;
    constexpr u32 holder = kData + 0x900;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    move(r, second, 200);
    r.intuition.pointer_event(80, 300, 0, 0, 0, true);
    CHECK_EQ(r.get16(first + sc_MouseY), 300u);
    CHECK_EQ(r.get16(second + sc_MouseY), 100u);

    const u32 task = r.exec.this_task();
    const u32 lock = first + sc_LayerInfo + li_Lock;
    r.exec.set_this_task(holder);
    r.cpu().a[0] = lock;
    r.call(Base::Exec, exec_lvo::ObtainSemaphore);
    r.exec.set_this_task(task);
    r.intuition.pointer_event(80, 50, 0, 0, 0, true);
    CHECK_EQ(r.get16(first + sc_MouseY), 300u);
    r.intuition.pointer_event(80, 320, 0, 0, 0, true);
    CHECK_EQ(r.get16(second + sc_MouseY), 120u);
    r.intuition.pointer_event(80, 50, 0, 0, 0, true);
    CHECK_EQ(r.get16(first + sc_MouseY), 320u);

    r.exec.set_this_task(holder);
    r.cpu().a[0] = lock;
    r.call(Base::Exec, exec_lvo::ReleaseSemaphore);
    r.exec.set_this_task(task);
    r.intuition.run_input();
    CHECK_EQ(r.get16(first + sc_MouseY), 50u);
}

// Absolute pointer positions convert from a screen's pixels to the shown
// mode's, from the screen's top and clamped to the display; tablet values
// spread over the whole view, relative moves add in the screen's pixels,
// and a pixel of the mode stays the pixel asked through the pointer grid.
void absolute_pointer_positions_convert_to_the_shown_mode() {
    GfxRig r;
    const u32 pal_lowres = display_modes::kLores | display_modes::kPalMonitorId;
    const u32 pal_hires = display_modes::kHires | display_modes::kPalMonitorId;
    const u32 low = open_tags(r, 0, r.tags(kTagList, {{SA_DisplayID, pal_lowres},
                                                      {SA_Depth, 2}, {TAG_DONE, 0}}));
    CHECK(low != 0);
    const u32 hires = open_tags(r, 0, r.tags(kTagList, {{SA_DisplayID, pal_hires},
                                                        {SA_Depth, 2}, {TAG_DONE, 0}}));
    CHECK(hires != 0);
    CHECK_EQ(r.display.mode_width, 640u);
    CHECK_EQ(r.display.mode_height, 256u);

    // 100,50 of a 320-wide screen behind, shown in a 640-wide mode.
    i32 x = 100;
    i32 y = 50;
    CHECK(r.intuition.pointer_from_screen(low, x, y));
    CHECK_EQ(x, 200);
    CHECK_EQ(y, 50);
    // Clamped to the display.
    x = -100;
    y = -1000;
    CHECK(r.intuition.pointer_from_screen(low, x, y));
    CHECK_EQ(x, 0);
    CHECK_EQ(y, 0);
    x = 1000;
    y = 1000;
    CHECK(r.intuition.pointer_from_screen(low, x, y));
    CHECK_EQ(x, 639);
    CHECK_EQ(y, 255);

    // The front screen moved down 60: y -10 of its top is row 50.
    move(r, hires, 60);
    CHECK_EQ(r.get16(hires + sc_TopEdge), 60u);
    x = 100;
    y = -10;
    CHECK(r.intuition.pointer_from_screen(hires, x, y));
    CHECK_EQ(x, 100);
    CHECK_EQ(y, 50);

    // A tablet value of 250 in 1000 over the 640-wide view.
    i32 tx = 0;
    i32 ty = 0;
    CHECK(r.intuition.pointer_from_tablet(1000, 1000, 250, 250, tx, ty));
    CHECK_EQ(tx, 159);
    CHECK_EQ(ty, 63);
    CHECK(!r.intuition.pointer_from_tablet(0, 1000, 250, 250, tx, ty));
    CHECK(!r.intuition.pointer_from_tablet(1000, 0, 250, 250, tx, ty));
    CHECK(!r.intuition.pointer_from_screen(0xDEADBEEFu, x, y));

    // A relative move of 10,5 pixels of the low screen behind, from the
    // pointer at 200,100 of the shown 640-wide mode.
    x = 10;
    y = 5;
    CHECK(r.intuition.pointer_move_from_screen(low, 200, 100, x, y));
    CHECK_EQ(x, 220);
    CHECK_EQ(y, 105);

    // The other way round: the hires screen behind, the low one shown.
    CHECK(r.intuition.close_screen(hires));
    CHECK(r.intuition.close_screen(low));
    const u32 hires_back = open_tags(r, 0, r.tags(kTagList, {{SA_DisplayID, pal_hires},
                                                             {SA_Depth, 2}, {TAG_DONE, 0}}));
    CHECK(hires_back != 0);
    const u32 low_front = open_tags(r, 0, r.tags(kTagList, {{SA_DisplayID, pal_lowres},
                                                            {SA_Depth, 2}, {TAG_DONE, 0}}));
    CHECK(low_front != 0);
    CHECK_EQ(r.display.mode_width, 320u);
    CHECK_EQ(r.display.mode_height, 256u);
    x = 100;
    y = 50;
    CHECK(r.intuition.pointer_from_screen(hires_back, x, y));
    CHECK_EQ(x, 50);
    CHECK_EQ(y, 50);

    // The pointer grid gives the pixel asked back when it rounds up.
    PointerState state(kPointerGridWidth, kPointerGridHeight);
    state.set_mode_position(100, 50, 640, 256);
    CHECK_EQ(state.screen_x(640), 100);
    CHECK_EQ(state.screen_y(256), 50);
    state.set_mode_position(100, 50, 320, 256);
    CHECK_EQ(state.screen_x(320), 100);
    state.set_mode_position(-5, 500, 640, 256);
    CHECK_EQ(state.screen_x(640), 0);
    CHECK_EQ(state.screen_y(256), 255);
}

// The depth gadget of a screen showing behind brings it to the front.
void the_depth_gadget_of_a_screen_behind_brings_it_forward() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    move(r, second, 200);
    const Rect cell = Intuition::screen_depth_box_rect(640);
    r.intuition.pointer_event(cell.x0 + 2, 3, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(cell.x0 + 2, 3, 0, 0, kMouseLeft, false);
    CHECK_EQ(r.intuition.front_screen(), first);
}

// A title bar dragged down moves its screen with the pointer; dragged
// above the top, the screen stops at row 0.
void dragging_a_title_bar_moves_its_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    r.intuition.pointer_event(100, 3, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(100, 103, kMouseLeft, 0, 0, true);
    r.intuition.pointer_event(100, 103, 0, 0, kMouseLeft, false);
    CHECK_EQ(r.get16(second + sc_TopEdge), 100u);
    CHECK_EQ(r.display.shown[1].screen, first);
    r.intuition.pointer_event(100, 103, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(100, 0, kMouseLeft, 0, 0, true);
    r.intuition.pointer_event(100, 0, 0, 0, kMouseLeft, false);
    CHECK_EQ(r.get16(second + sc_TopEdge), 0u);
}

u32 alloc_buffer(GfxRig& r, u32 screen, u32 flags) {
    r.cpu().a[0] = screen;
    r.cpu().a[1] = 0;
    r.cpu().d[0] = flags;
    return r.result(Base::Intuition, intuition_lvo::AllocScreenBuffer);
}

// A copy buffer holds the screen as it was; the one ChangeScreenBuffer
// installs is in the RasInfo and on the display; freeing the buffers and
// closing the screen gives every byte back.
void screen_buffers_swap_the_shown_bitmap() {
    GfxRig r;
    const u32 before = heap_capacity(r);
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    const u32 own = alloc_buffer(r, screen, SB_SCREEN_BITMAP);
    const u32 copy = alloc_buffer(r, screen, SB_COPY_BITMAP);
    CHECK(own != 0 && copy != 0);
    CHECK_EQ(r.get32(own + sb_BitMap), screen + sc_BitMap);
    const u32 bitmap = r.get32(copy + sb_BitMap);
    CHECK(bitmap != screen + sc_BitMap);
    CHECK_EQ(r.get8(bitmap + bm_Depth), 2u);
    CHECK(r.get32(copy + sb_DBufInfo) != 0);
    CHECK_EQ(r.get8(r.get32(bitmap + bm_Planes) + 3 * 40),
             r.get8(r.get32(screen + sc_BitMap + bm_Planes) + 3 * 40));
    r.cpu().a[0] = screen;
    r.cpu().a[1] = copy;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ChangeScreenBuffer), 1u);
    CHECK_EQ(r.get32(r.get32(screen + sc_ViewPort + vp_RasInfo) + ri_BitMap), bitmap);
    CHECK_EQ(r.display.shown[0].bitmap, bitmap);
    for (const u32 sb : {own, copy}) {
        r.cpu().a[0] = screen;
        r.cpu().a[1] = sb;
        r.call(Base::Intuition, intuition_lvo::FreeScreenBuffer);
    }
    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
    CHECK_EQ(heap_capacity(r), before);
}

// A program that animates its screen by hand gives the ViewPort's RasInfo
// another bitmap and has the screens' View made anew: the screen shows it,
// with no copper list of its own.
void make_vport_shows_a_screens_other_bitmap() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    const u32 copy = alloc_buffer(r, screen, SB_COPY_BITMAP);
    const u32 bitmap = r.get32(copy + sb_BitMap);
    const u32 vp = screen + sc_ViewPort;
    r.put32(r.get32(vp + vp_RasInfo) + ri_BitMap, bitmap);
    const u32 view = r.result(Base::Intuition, intuition_lvo::ViewAddress);
    r.cpu().a[0] = view;
    r.cpu().a[1] = vp;
    CHECK_EQ(r.result(Base::Graphics, graphics_lvo::MakeVPort), 0u);
    CHECK_EQ(r.display.shown[0].bitmap, bitmap);
    CHECK_EQ(r.get32(vp + vp_DspIns), 0u);
    r.cpu().a[1] = view;
    CHECK_EQ(r.result(Base::Graphics, graphics_lvo::MrgCop), 0u);
    r.cpu().a[1] = view;
    r.call(Base::Graphics, graphics_lvo::LoadView);
    CHECK_EQ(r.display.shown[0].bitmap, bitmap);
    CHECK(!r.graphics.program_view_shown());
}

// A screen over the program's own BitMap shows it as the program filled it,
// names its planes, and leaves it alone when it closes.
void open_screen_takes_the_programs_bitmap() {
    GfxRig r;
    r.cpu().d[0] = 40 * 200 * 2 + BitMap_SIZEOF;
    r.cpu().d[1] = MEMF_CHIP | MEMF_CLEAR;
    const u32 planes = r.result(Base::Exec, exec_lvo::AllocMem);
    const u32 bitmap = planes + 40 * 200 * 2;
    r.cpu().a[0] = bitmap;
    r.cpu().d[0] = 2;
    r.cpu().d[1] = 320;
    r.cpu().d[2] = 200;
    r.call(Base::Graphics, graphics_lvo::InitBitMap);
    r.put32(bitmap + bm_Planes, planes);
    r.put32(bitmap + bm_Planes + 4, planes + 40 * 200);
    r.put16(planes + 40 * 100, 0xA5C3);
    r.put16(planes + 40 * 200 + 40 * 100, 0x0F0F);
    const u32 before = heap_capacity(r);

    const auto check = [&](u32 screen) {
        CHECK(screen != 0);
        CHECK_EQ(r.display.shown[0].bitmap, bitmap);
        CHECK_EQ(r.get32(r.get32(screen + sc_ViewPort + vp_RasInfo) + ri_BitMap), bitmap);
        CHECK_EQ(r.get32(screen + sc_RastPort + rp_BitMap), bitmap);
        CHECK_EQ(r.get32(screen + sc_BitMap + bm_Planes), planes);
        CHECK_EQ(r.get32(screen + sc_BitMap + bm_Planes + 4), planes + 40 * 200);
        CHECK_EQ(r.get16(planes + 40 * 100), 0xA5C3u);
        CHECK_EQ(r.get16(planes + 40 * 200 + 40 * 100), 0x0F0Fu);
        r.cpu().a[0] = screen;
        r.call(Base::Intuition, intuition_lvo::CloseScreen);
        CHECK_EQ(heap_capacity(r), before);
        CHECK_EQ(r.get16(planes + 40 * 100), 0xA5C3u);
    };
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    r.put16(kNewScreen + ns_Type, CUSTOMSCREEN | CUSTOMBITMAP | SCREENQUIET);
    r.put32(kNewScreen + ns_CustomBitMap, bitmap);
    check(open_new(r, kNewScreen));
    CHECK_EQ(r.get16(planes), 0u);

    // With a title bar, which goes into the program's bitmap.
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    check(open_tags(r, kNewScreen, r.tags(kTagList, {{SA_BitMap, bitmap}, {TAG_DONE, 0}})));
    CHECK(r.get16(planes + 40 * 200 + 40 * 3) != 0);

    // Without CUSTOMBITMAP the field does not count.
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    r.put32(kNewScreen + ns_CustomBitMap, bitmap);
    const u32 screen = open_new(r, kNewScreen);
    CHECK_EQ(r.display.shown[0].bitmap, screen + sc_BitMap);
}

// A program flips two bitmaps of its own through the screen's RasInfo:
// MakeScreen shows the one it names, and so does RemakeDisplay.
void make_screen_shows_the_bitmap_the_rasinfo_names() {
    GfxRig r;
    r.cpu().d[0] = 2 * (40 * 200 + BitMap_SIZEOF);
    r.cpu().d[1] = MEMF_CHIP | MEMF_CLEAR;
    const u32 planes = r.result(Base::Exec, exec_lvo::AllocMem);
    const u32 bitmaps = planes + 2 * 40 * 200;
    for (u32 n = 0; n < 2; ++n) {
        r.cpu().a[0] = bitmaps + n * BitMap_SIZEOF;
        r.cpu().d[0] = 1;
        r.cpu().d[1] = 320;
        r.cpu().d[2] = 200;
        r.call(Base::Graphics, graphics_lvo::InitBitMap);
        r.put32(bitmaps + n * BitMap_SIZEOF + bm_Planes, planes + n * 40 * 200);
    }
    put_new_screen(r, kNewScreen, 320, 200, 1, 0, 1, 0);
    r.put16(kNewScreen + ns_Type, CUSTOMSCREEN | CUSTOMBITMAP | SCREENQUIET);
    r.put32(kNewScreen + ns_CustomBitMap, bitmaps);
    const u32 screen = open_new(r, kNewScreen);
    const u32 ras_info = r.get32(screen + sc_ViewPort + vp_RasInfo);
    for (u32 turn = 1; turn < 6; ++turn) {
        const u32 next = bitmaps + turn % 2 * BitMap_SIZEOF;
        r.put32(ras_info + ri_BitMap, next);
        r.cpu().a[0] = screen;
        CHECK_EQ(r.result(Base::Intuition, turn < 4 ? intuition_lvo::MakeScreen
                                                    : intuition_lvo::RemakeDisplay),
                 0u);
        CHECK_EQ(r.display.shown[0].bitmap, next);
        r.call(Base::Intuition, intuition_lvo::RethinkDisplay);
        CHECK_EQ(r.display.shown[0].bitmap, next);
    }
}

// A buffer of the screen's bitmap keeps one that freed buffers left shown,
// and one it shares with a buffer freed later: showing another buffer frees
// neither, and closing the screen gives every byte back.
void a_buffer_of_the_shown_bitmap_keeps_it_from_being_freed() {
    GfxRig r;
    const u32 before = heap_capacity(r);
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    const auto change = [&](u32 sb) {
        r.cpu().a[0] = screen;
        r.cpu().a[1] = sb;
        return r.result(Base::Intuition, intuition_lvo::ChangeScreenBuffer);
    };
    const auto release = [&](u32 sb) {
        r.cpu().a[0] = screen;
        r.cpu().a[1] = sb;
        r.call(Base::Intuition, intuition_lvo::FreeScreenBuffer);
    };
    const u32 own = alloc_buffer(r, screen, SB_SCREEN_BITMAP);
    const u32 other = alloc_buffer(r, screen, 0);
    CHECK_EQ(change(other), 1u);
    const u32 left_shown = r.get32(other + sb_BitMap);
    release(own);
    release(other);

    const u32 first = alloc_buffer(r, screen, SB_SCREEN_BITMAP);
    const u32 second = alloc_buffer(r, screen, 0);
    CHECK(first != 0 && second != 0);
    CHECK_EQ(r.get32(first + sb_BitMap), left_shown);
    u32 held = heap_capacity(r);
    CHECK_EQ(change(second), 1u);
    CHECK_EQ(heap_capacity(r), held);
    CHECK_EQ(change(first), 1u);
    CHECK_EQ(r.display.shown[0].bitmap, left_shown);

    const u32 third = alloc_buffer(r, screen, SB_SCREEN_BITMAP);
    CHECK_EQ(r.get32(third + sb_BitMap), left_shown);
    release(first);
    held = heap_capacity(r);
    CHECK_EQ(change(second), 1u);
    CHECK_EQ(heap_capacity(r), held);
    CHECK_EQ(change(third), 1u);
    CHECK_EQ(r.display.shown[0].bitmap, left_shown);
    release(second);
    release(third);
    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
    CHECK_EQ(heap_capacity(r), before);
}

// SB_COPY_BITMAP copies the screen into a bitmap the program gives too.
void a_copy_buffer_fills_the_bitmap_the_program_gives() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    r.cpu().d[0] = 320;
    r.cpu().d[1] = 200;
    r.cpu().d[2] = 2;
    r.cpu().d[3] = BMF_CLEAR;
    r.cpu().a[0] = 0;
    const u32 bitmap = r.result(Base::Graphics, graphics_lvo::AllocBitMap);
    CHECK(bitmap != 0);
    r.put8(r.get32(screen + sc_BitMap + bm_Planes + 4) + 150 * 40 + 7, 0xA5);
    r.cpu().a[0] = screen;
    r.cpu().a[1] = bitmap;
    r.cpu().d[0] = SB_COPY_BITMAP;
    const u32 sb = r.result(Base::Intuition, intuition_lvo::AllocScreenBuffer);
    CHECK(sb != 0);
    CHECK_EQ(r.get32(sb + sb_BitMap), bitmap);
    CHECK_EQ(r.get8(r.get32(bitmap + bm_Planes + 4) + 150 * 40 + 7), 0xA5u);
}

// No swap while the user drags the screen: ChangeScreenBuffer says 0.
void change_screen_buffer_waits_for_a_drag_to_end() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    const u32 copy = alloc_buffer(r, screen, SB_COPY_BITMAP);
    r.intuition.pointer_event(100, 3, kMouseLeft, kMouseLeft, 0, false);
    r.cpu().a[0] = screen;
    r.cpu().a[1] = copy;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ChangeScreenBuffer), 0u);
    r.intuition.pointer_event(100, 3, 0, 0, kMouseLeft, false);
    r.cpu().a[0] = screen;
    r.cpu().a[1] = copy;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ChangeScreenBuffer), 1u);
}

void open_screen_taglist_reads_sa_tags() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    r.str(kTitle, "H");
    const u32 tags = r.tags(kTagList, {{SA_Width, 320}, {SA_Height, 200},
                                       {SA_Title, kTitle}, {TAG_DONE, 0}});
    const u32 screen = open_tags(r, kNewScreen, tags);
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_Width), 320u);
    CHECK_EQ(r.get16(screen + sc_Height), 200u);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 2u);
    CHECK_EQ(r.get16(screen + sc_BitMap + bm_BytesPerRow), 40u);

    // The title outlives the caller's string.
    const u32 title = r.get32(screen + sc_Title);
    CHECK(title != 0);
    CHECK(title != kTitle);
    CHECK(r.read_str(title) == "H");
    CHECK_EQ(r.get32(screen + sc_DefaultTitle), title);

    // The title is drawn in BARDETAILPEN (pen 1) over the bar in BARBLOCKPEN (pen 2).
    CHECK_EQ(screen_pixel(r, screen, 1, 3), 1u);
    CHECK_EQ(screen_pixel(r, screen, 2, 3), 1u);
    CHECK_EQ(screen_pixel(r, screen, 3, 3), 2u);
    CHECK(refreshed(r, screen, 0, 0, 319, 199));

    // A null NewScreen takes the tags and the defaults.
    const u32 short_tags = r.tags(kTagList, {{SA_Width, 100}, {SA_Height, 50}, {TAG_DONE, 0}});
    const u32 second = open_tags(r, 0, short_tags);
    CHECK(second != 0);
    CHECK_EQ(r.get16(second + sc_Width), 100u);
    CHECK_EQ(r.get16(second + sc_Height), 50u);
    CHECK_EQ(r.get8(second + sc_BitMap + bm_Depth), 1u);
    CHECK_EQ(r.display.front_screen, second);
}

constexpr u32 kViewHires = 0x8000;
constexpr u32 kViewLace = 0x0004;
constexpr u32 kModeHiresLace = 0x8004;
constexpr u32 kModePalLowRes = 0x21000;
constexpr u32 kModePalSuperLace = 0x29024;
constexpr u32 kModePalEhb = 0x21080;
constexpr u32 kModeUnknown = 0x31004;
constexpr u32 kStdSize = 0xFFFFFFFF;
constexpr u32 kErrorCode = kBuffer;
constexpr u32 kDClip = kBuffer + 0x20;

u32 vp_mode_id(GfxRig& r, u32 screen) {
    r.cpu().a[0] = screen + sc_ViewPort;
    return r.result(Base::Graphics, graphics_lvo::GetVPModeID);
}

void open_screen_view_modes_choose_the_default_monitor_mode() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 0, 0, 2, 0, 1, 0);
    r.put16(kNewScreen + ns_ViewModes, kViewHires | kViewLace);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_Width), 640u);
    CHECK_EQ(r.get16(screen + sc_Height), 400u);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_Modes), kModeHiresLace);
    CHECK_EQ(vp_mode_id(r, screen), kModeHiresLace);
    CHECK_EQ(r.intuition.screen_mode_id(screen), kModeHiresLace);

    // Without mode bits a NewScreen that is not 640x400 is Low Res.
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    const u32 low = open_new(r, kNewScreen);
    CHECK(low != 0);
    CHECK_EQ(r.get16(low + sc_ViewPort + vp_Modes), 0u);
    CHECK_EQ(r.intuition.screen_mode_id(low), 0u);
    CHECK_EQ(r.get16(low + sc_ViewPort + vp_DWidth), 320u);
}

// A view mode with the extended bit is the low half of a 32 bit mode ID,
// here of a VGA mode, so only the old flags in it count: the screen is High
// Res and not Super High Res.
void open_screen_ignores_the_rest_of_a_truncated_mode_id() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 200, 3, 0, 1, 0);
    r.put16(kNewScreen + ns_ViewModes, 0x9020);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_Modes), kViewHires);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_DWidth), 640u);
    CHECK_EQ(r.display.mode_width, 640u);
}

void open_screen_standard_size_without_view_modes_keeps_workbench_mode() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 0, 0, 5, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_Width), 640u);
    CHECK_EQ(r.get16(screen + sc_Height), 400u);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 5u);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_Modes), kModeHiresLace);
    CHECK_EQ(r.intuition.screen_mode_id(screen), kModeHiresLace);
}

void open_screen_display_id_gives_the_modes_size() {
    GfxRig r;
    const u32 tags = r.tags(kTagList, {{SA_DisplayID, kModePalLowRes}, {SA_Width, kStdSize},
                                       {SA_Height, kStdSize}, {SA_Depth, 5}, {TAG_DONE, 0}});
    const u32 screen = open_tags(r, 0, tags);
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_Width), 320u);
    CHECK_EQ(r.get16(screen + sc_Height), 256u);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 5u);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_DWidth), 320u);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_DHeight), 256u);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_Modes), 0u);
    CHECK_EQ(r.intuition.screen_mode_id(screen), kModePalLowRes);
    CHECK_EQ(vp_mode_id(r, screen), kModePalLowRes);

    r.cpu().a[0] = screen;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    CHECK_EQ(r.intuition.screen_mode_id(screen), Intuition::kInvalidModeId);
    r.cpu().a[0] = screen + sc_ViewPort;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::GetVPModeID), ExitReason::Halt);
}

void open_screen_display_id_of_a_super_hires_mode() {
    GfxRig r;
    const u32 tags = r.tags(kTagList, {{SA_DisplayID, kModePalSuperLace}, {SA_Depth, 2},
                                       {TAG_DONE, 0}});
    const u32 screen = open_tags(r, 0, tags);
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_Width), 1280u);
    CHECK_EQ(r.get16(screen + sc_Height), 512u);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_Modes), 0x8024u);
    CHECK_EQ(vp_mode_id(r, screen), kModePalSuperLace);
}

// The front screen's monitor decides whether the machine is a PAL or an
// NTSC one, and ExecBase and GfxBase say which; the default monitor keeps
// the standard there is.
void the_front_screen_picks_the_video_standard() {
    static u64 now = 1000;
    g_video_timing.init([](void*) -> u64 { return now; }, nullptr, VideoStandard::Ntsc);
    GfxRig r;
    const u32 exec = r.base(Base::Exec);
    const u32 gfx = r.base(Base::Graphics);
    constexpr u32 kVBlankFrequency = 530;
    constexpr u32 kPowerSupplyFrequency = 531;
    constexpr u32 kEClockFrequency = 568;
    constexpr u32 kDisplayFlags = 206;
    constexpr u32 kNormalDisplayRows = 216;
    const auto expect_pal = [&](bool pal) {
        CHECK_EQ(g_video_timing.standard(), pal ? VideoStandard::Pal : VideoStandard::Ntsc);
        CHECK_EQ(r.get8(exec + kVBlankFrequency), pal ? 50u : 60u);
        CHECK_EQ(r.get8(exec + kPowerSupplyFrequency), pal ? 50u : 60u);
        CHECK_EQ(r.get32(exec + kEClockFrequency), pal ? 709379u : 715909u);
        CHECK_EQ(r.get16(gfx + kDisplayFlags), pal ? 0x14u : 0x01u);
        CHECK_EQ(r.get16(gfx + kNormalDisplayRows), pal ? 256u : 200u);
    };
    expect_pal(false);

    const u32 pal_tags = r.tags(kTagList, {{SA_DisplayID, kModePalSuperLace}, {SA_Depth, 2},
                                           {TAG_DONE, 0}});
    const u32 pal = open_tags(r, 0, pal_tags);
    CHECK(pal != 0);
    expect_pal(true);

    const u32 ntsc_tags = r.tags(kTagList, {{SA_DisplayID, 0x19004u}, {SA_Depth, 2},
                                            {TAG_DONE, 0}});
    const u32 ntsc = open_tags(r, 0, ntsc_tags);
    CHECK(ntsc != 0);
    expect_pal(false);

    now += 50000;
    r.intuition.screen_to_front(pal);
    expect_pal(true);

    put_new_screen(r, kNewScreen, 0, 0, 2, 0, 1, 0);
    r.put16(kNewScreen + ns_ViewModes, kViewHires | kViewLace);
    const u32 native = open_new(r, kNewScreen);
    CHECK(native != 0);
    expect_pal(true);
    // Named by its view modes alone on a PAL machine, a screen is one of the
    // PAL monitor and shows all of its lines.
    CHECK_EQ(vp_mode_id(r, native), 0x29004u);
    CHECK_EQ(r.get16(native + sc_Height), 512u);
    CHECK_EQ(r.get16(native + sc_ViewPort + vp_DHeight), 512u);

    r.intuition.screen_to_front(ntsc);
    expect_pal(false);
    r.cpu().a[0] = ntsc;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    // So is one that asks for a mode of the default monitor, or for nothing
    // but the standard size.
    const u32 named = open_tags(r, 0, r.tags(kTagList, {{SA_DisplayID, 0x8000u},
                                                        {SA_Depth, 2}, {TAG_DONE, 0}}));
    CHECK(named != 0);
    CHECK_EQ(vp_mode_id(r, named), 0x29000u);
    CHECK_EQ(r.get16(named + sc_Height), 256u);
    put_new_screen(r, kNewScreen, 0, 0, 2, 0, 1, 0);
    const u32 plain = open_new(r, kNewScreen);
    CHECK(plain != 0);
    CHECK_EQ(r.get16(plain + sc_Height), 512u);
    r.cpu().a[0] = plain;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    r.cpu().a[0] = named;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    // The screen that is in front now was opened as a PAL one.
    expect_pal(true);
    g_video_timing.init(nullptr, nullptr, VideoStandard::Ntsc);
}

void display_mode_geometry_follows_the_front_screen() {
    GfxRig r;
    CHECK_EQ(r.display.mode_width, 640u);
    CHECK_EQ(r.display.mode_height, 400u);
    CHECK_EQ(r.display.mode_flags, 0u);

    put_new_screen(r, kNewScreen, 0, 0, 2, 0, 1, 0);
    r.put16(kNewScreen + ns_ViewModes, kViewHires | kViewLace);
    const u32 hires = open_new(r, kNewScreen);
    CHECK_EQ(r.display.mode_width, 640u);
    CHECK_EQ(r.display.mode_height, 400u);
    CHECK_EQ(r.display.mode_flags, display_modes::find(kModeHiresLace)->flags);
    CHECK_EQ(r.display.mode_ticks_x, 22u);
    CHECK_EQ(r.display.mode_ticks_y, 22u);

    const u32 tags = r.tags(kTagList, {{SA_DisplayID, kModePalSuperLace}, {SA_Depth, 2},
                                       {TAG_DONE, 0}});
    const u32 super = open_tags(r, 0, tags);
    CHECK(hires != 0 && super != 0);
    CHECK_EQ(r.display.mode_width, 1280u);
    CHECK_EQ(r.display.mode_height, 512u);
    CHECK_EQ(r.display.mode_flags, display_modes::find(kModePalSuperLace)->flags);
    CHECK_EQ(r.display.mode_ticks_x, 11u);
    CHECK_EQ(r.display.mode_ticks_y, 22u);

    r.intuition.screen_to_front(hires);
    CHECK_EQ(r.display.mode_width, 640u);
    CHECK_EQ(r.display.mode_height, 400u);
    CHECK_EQ(r.display.mode_ticks_x, 22u);
    CHECK_EQ(r.display.mode_ticks_y, 22u);

    r.intuition.screen_to_front(super);
    CHECK_EQ(r.display.mode_width, 1280u);
    CHECK_EQ(r.display.mode_ticks_x, 11u);
    CHECK_EQ(r.display.mode_ticks_y, 22u);

    // The mode of the screen that comes to the front when the front one closes.
    r.cpu().a[0] = super;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    CHECK_EQ(r.display.mode_width, 640u);
    CHECK_EQ(r.display.mode_height, 400u);
    CHECK_EQ(r.display.mode_ticks_x, 22u);
    CHECK_EQ(r.display.mode_ticks_y, 22u);

    r.cpu().a[0] = hires;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    CHECK_EQ(r.display.mode_width, 640u);
    CHECK_EQ(r.display.mode_flags, 0u);

    IntuitionTest::show_front_mode(r.intuition, kModeUnknown);
    CHECK_EQ(r.display.mode_ticks_x, 22u);
    CHECK_EQ(r.display.mode_ticks_y, 22u);
}

void open_screen_dclip_sets_the_standard_size() {
    GfxRig r;
    r.put16(kDClip + ra_MinX, 0);
    r.put16(kDClip + ra_MinY, 0);
    r.put16(kDClip + ra_MaxX, 359);
    r.put16(kDClip + ra_MaxY, 279);
    const u32 tags = r.tags(kTagList, {{SA_DisplayID, kModePalLowRes}, {SA_DClip, kDClip},
                                       {SA_Width, kStdSize}, {SA_Height, kStdSize},
                                       {SA_Depth, 2}, {TAG_DONE, 0}});
    const u32 screen = open_tags(r, 0, tags);
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_Width), 360u);
    CHECK_EQ(r.get16(screen + sc_Height), 280u);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_DWidth), 320u);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_DHeight), 256u);
}

void open_screen_too_deep_or_unknown_mode_fails_with_an_error_code() {
    GfxRig r;
    r.put32(kErrorCode, 0);
    u32 tags = r.tags(kTagList, {{SA_DisplayID, kModePalEhb}, {SA_Depth, 7},
                                 {SA_ErrorCode, kErrorCode}, {TAG_DONE, 0}});
    CHECK_EQ(open_tags(r, 0, tags), 0u);
    CHECK_EQ(r.get32(kErrorCode), OSERR_TOODEEP);

    tags = r.tags(kTagList, {{SA_DisplayID, kModeUnknown}, {SA_ErrorCode, kErrorCode},
                             {TAG_DONE, 0}});
    CHECK_EQ(open_tags(r, 0, tags), 0u);
    CHECK_EQ(r.get32(kErrorCode), OSERR_UNKNOWNMODE);
    CHECK_EQ(r.intuition.front_screen(), 0u);

    // The caller may leave out SA_ErrorCode.
    tags = r.tags(kTagList, {{SA_DisplayID, kModeUnknown}, {TAG_DONE, 0}});
    CHECK_EQ(open_tags(r, 0, tags), 0u);
}

struct ChipLimitFor {
    explicit ChipLimitFor(display_modes::ChipLimit limit) {
        display_modes::set_chip_limit(limit);
    }
    ~ChipLimitFor() { display_modes::set_chip_limit(display_modes::ChipLimit::Aa); }
};

constexpr u32 kModePalHiresHam = 0x29800;
constexpr u32 kModePalSuper = 0x29020;

u32 open_limited(display_modes::ChipLimit limit, u32 mode, u32 depth, u32 expected_error) {
    GfxRig r;
    const ChipLimitFor held(limit);
    r.put32(kErrorCode, 0);
    const u32 tags =
        mode == 0 ? r.tags(kTagList, {{SA_Width, 640}, {SA_Height, 400}, {SA_Depth, depth},
                                      {SA_ErrorCode, kErrorCode}, {TAG_DONE, 0}})
                  : r.tags(kTagList, {{SA_DisplayID, mode}, {SA_Depth, depth},
                                      {SA_ErrorCode, kErrorCode}, {TAG_DONE, 0}});
    const u32 screen = open_tags(r, 0, tags);
    CHECK_EQ(r.get32(kErrorCode), expected_error);
    return screen;
}

// Under OCS and ECS a screen in an Amiga mode has the depths those chips
// have, and none in a mode they lack; the Workbench kind keeps its depth.
void open_screen_keeps_to_the_chips() {
    using display_modes::ChipLimit;
    CHECK_EQ(open_limited(ChipLimit::Ecs, kModePalLowRes, 6, OSERR_TOODEEP), 0u);
    CHECK(open_limited(ChipLimit::Ecs, kModePalLowRes, 5, 0) != 0);
    CHECK(open_limited(ChipLimit::Ecs, kModePalEhb, 6, 0) != 0);
    CHECK_EQ(open_limited(ChipLimit::Ecs, kModePalHiresHam, 6, OSERR_NOCHIPS), 0u);
    CHECK(open_limited(ChipLimit::Ecs, kModePalSuper, 2, 0) != 0);
    CHECK_EQ(open_limited(ChipLimit::Ecs, kModePalSuper, 3, OSERR_TOODEEP), 0u);
    CHECK_EQ(open_limited(ChipLimit::Ocs, kModePalSuper, 1, OSERR_NOCHIPS), 0u);
    // 640 by 400 and no mode: the Workbench kind, in High Res Laced.
    CHECK(open_limited(ChipLimit::Ecs, 0, 5, 0) != 0);
    CHECK(open_limited(ChipLimit::Ocs, 0, 8, 0) != 0);
    CHECK(open_limited(ChipLimit::Aa, kModePalHiresHam, 8, 0) != 0);
}

void open_screen_null_newscreen_and_taglist_gives_zero_and_faults() {
    GfxRig r;
    r.cpu().a[0] = 0;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::OpenScreenTagList), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
    CHECK_EQ(r.intuition.front_screen(), 0u);
}

void open_screen_out_of_memory_returns_zero_and_frees() {
    GfxRig r;
    std::vector<u32> blocks;
    for (;;) {
        const u32 at = r.exec.raw_alloc(4096, MEMF_PUBLIC);
        if (at == 0) {
            break;
        }
        blocks.push_back(at);
    }
    CHECK(!blocks.empty());
    const u32 hole = blocks[0];
    r.exec.raw_free(hole, 4096);

    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK_EQ(open_new(r, kNewScreen), 0u);
    CHECK(logged("intuition: no memory for a screen"));

    // The screen allocation the failed open made came back.
    const u32 restored = r.exec.raw_alloc(4096, MEMF_PUBLIC);
    CHECK(restored != 0);
    r.exec.raw_free(restored, 4096);
    for (u32 at : blocks) {
        if (at != hole) {
            r.exec.raw_free(at, 4096);
        }
    }
}

void open_screen_limit_returns_zero() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 64, 64, 2, 0, 1, 0);
    u32 front = 0;
    for (u32 i = 0; i < Intuition::kMaxScreens; ++i) {
        front = open_new(r, kNewScreen);
        CHECK(front != 0);
    }
    CHECK_EQ(r.display.front_screen, front);
    CHECK_EQ(open_new(r, kNewScreen), 0u);
    CHECK(logged("intuition: screen limit reached"));
    CHECK_EQ(r.display.front_screen, front);
}

void more_than_four_screens_open_in_depth_order() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 64, 64, 2, 0, 1, 0);
    std::vector<u32> screens;
    for (u32 i = 0; i < 10; ++i) {
        screens.push_back(open_new(r, kNewScreen));
        CHECK(screens.back() != 0);
    }
    CHECK_EQ(r.intuition.front_screen(), screens.back());
    // Each screen opens in front: the one behind it is its NextScreen.
    for (usize i = 1; i < screens.size(); ++i) {
        CHECK_EQ(r.get32(screens[i]), screens[i - 1]);
    }
    CHECK_EQ(r.get32(screens[0]), 0u);

    r.intuition.screen_to_front(screens[3]);
    CHECK_EQ(r.intuition.front_screen(), screens[3]);
    CHECK_EQ(r.get32(screens[3]), screens[9]);
    CHECK_EQ(r.get32(screens[4]), screens[2]);

    for (u32 screen : screens) {
        CHECK(r.intuition.close_screen(screen));
    }
    CHECK_EQ(r.intuition.front_screen(), 0u);
}

void close_screen_twice_and_null_are_ignored() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 64, 64, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.cpu().a[0] = screen;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    const usize refreshes = r.refreshes.size();
    CHECK_EQ(r.intuition.front_screen(), 0u);
    CHECK_EQ(r.display.front_screen, 0u);
    CHECK_EQ(r.refreshed_screens.back(), 0u);
    CHECK_EQ(r.refreshes.back().x1, 63);

    r.cpu().a[0] = screen;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    CHECK_EQ(r.refreshes.size(), refreshes);
    CHECK_EQ(r.intuition.front_screen(), 0u);
}

void close_front_screen_promotes_next() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 64, 64, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    CHECK(first != 0 && second != 0);
    CHECK_EQ(r.display.front_screen, second);
    CHECK_EQ(r.get32(second), first);
    CHECK_EQ(r.get32(first), 0u);

    const usize before = r.refreshes.size();
    r.cpu().a[0] = second;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    CHECK_EQ(r.intuition.front_screen(), first);
    CHECK_EQ(r.display.front_screen, first);
    CHECK_EQ(r.get32(first), 0u);
    CHECK_EQ(r.refreshes.size(), before + 1);
    CHECK_EQ(r.refreshed_screens.back(), first);
    CHECK_EQ(r.refreshes.back().x0, 0);
    CHECK_EQ(r.refreshes.back().x1, 63);

    r.cpu().a[0] = first;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    CHECK_EQ(r.intuition.front_screen(), 0u);
    CHECK_EQ(r.display.front_screen, 0u);
}

void reopen_after_close_reuses_memory() {
    GfxRig r;
    const u32 before = heap_capacity(r);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    u32 screens[4] = {0, 0, 0, 0};
    for (u32& screen : screens) {
        screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
    }
    for (u32 screen : screens) {
        r.cpu().a[0] = screen;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    }
    CHECK_EQ(r.intuition.front_screen(), 0u);
    CHECK_EQ(heap_capacity(r), before);

    const u32 again = open_new(r, kNewScreen);
    CHECK(again != 0);
    r.cpu().a[0] = again;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
}

void get_screen_data_copies_struct() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 100, 50, 2, 3, 4, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    r.cpu().a[0] = kBuffer;
    r.cpu().d[0] = Screen_SIZEOF;
    r.cpu().d[1] = CUSTOMSCREEN;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::GetScreenData), 1u);
    CHECK_EQ(r.get16(kBuffer + sc_Width), 100u);
    CHECK_EQ(r.get16(kBuffer + sc_Height), 50u);
    CHECK_EQ(r.get8(kBuffer + sc_DetailPen), 3u);
    CHECK_EQ(r.get8(kBuffer + sc_BlockPen), 4u);
    CHECK_EQ(r.get8(kBuffer + sc_BitMap + bm_Depth), 2u);

    // WBENCHSCREEN names the front screen too while there is no Workbench.
    r.cpu().a[0] = kBuffer;
    r.cpu().d[0] = 4;
    r.cpu().d[1] = 1;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::GetScreenData), 1u);
    CHECK_EQ(r.get16(kBuffer), 0u);

    r.cpu().a[0] = kBuffer;
    r.cpu().d[0] = 4;
    r.cpu().d[1] = CUSTOMSCREEN;
    r.cpu().a[1] = 0x123456;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::GetScreenData), 0u);

    r.cpu().a[0] = kBuffer;
    r.cpu().d[0] = 4;
    r.cpu().d[1] = 12345;
    r.cpu().a[1] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::GetScreenData), 0u);
}

u32 colormap_rgb24(const GfxRig& r, u32 map, u32 pen) {
    const u32 hi = r.get16(r.get32(map + cm_ColorTable) + pen * 2);
    const u32 lo = r.get16(r.get32(map + cm_LowColorBits) + pen * 2);
    const u32 red = (((hi >> 8) & 0xF) << 4) | ((lo >> 8) & 0xF);
    const u32 green = (((hi >> 4) & 0xF) << 4) | ((lo >> 4) & 0xF);
    const u32 blue = ((hi & 0xF) << 4) | (lo & 0xF);
    return (red << 16) | (green << 8) | blue;
}

// A screen blanker sizes its screen by the DisplayClip of the front one.
void a_screens_view_port_extra_has_its_display_clip() {
    GfxRig r;
    const u32 screen = open_tags(r, 0, r.tags(kTagList, {{SA_DisplayID, kModePalLowRes},
                                                         {SA_Depth, 2},
                                                         {TAG_DONE, 0}}));
    CHECK(screen != 0);
    const u32 vp = screen + sc_ViewPort;
    const u32 tags = r.tags(kTagList, {{VTAG_VIEWPORTEXTRA_GET, 0}, {TAG_DONE, 0}});
    r.cpu().a[0] = r.get32(vp + vp_ColorMap);
    r.cpu().a[1] = tags;
    CHECK_EQ(r.result(Base::Graphics, graphics_lvo::VideoControl), 0u);
    CHECK_EQ(r.get32(tags), VTAG_VIEWPORTEXTRA_SET);
    const u32 extra = r.get32(tags + 4);
    CHECK(extra != 0);
    CHECK_EQ(r.get32(extra + vpe_ViewPort), vp);
    CHECK_EQ(r.get16(extra + vpe_DisplayClip + ra_MinX), 0u);
    CHECK_EQ(r.get16(extra + vpe_DisplayClip + ra_MinY), 0u);
    CHECK_EQ(r.get16(extra + vpe_DisplayClip + ra_MaxX), 319u);
    CHECK_EQ(r.get16(extra + vpe_DisplayClip + ra_MaxY), 255u);
}

// SA_Colors sets single pens, SA_Colors32 whole runs of them.
void a_screen_opens_with_its_programs_colours() {
    constexpr u32 kSpecs = kData + 0x2800;
    constexpr u32 kTable = kData + 0x2840;
    GfxRig r;
    u32 at = kSpecs;
    for (const u32 word : {2u, 0xFu, 0u, 8u, 0u, 1u, 2u, 3u, 0xFFFFu, 0u, 0u, 0u}) {
        r.put16(at, word);
        at += 2;
    }
    r.put32(kTable, 1u << 16 | 3);
    r.put32(kTable + 4, 0x12000000);
    r.put32(kTable + 8, 0x34000000);
    r.put32(kTable + 12, 0x56000000);
    r.put32(kTable + 16, 0);
    const u32 screen = open_tags(r, 0, r.tags(kTagList, {{SA_Depth, 2},
                                                         {SA_Colors, kSpecs},
                                                         {SA_Colors32, kTable},
                                                         {TAG_DONE, 0}}));
    CHECK(screen != 0);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    CHECK_EQ(colormap_rgb24(r, map, 0), 0x112233u);
    CHECK_EQ(colormap_rgb24(r, map, 2), 0xFF0088u);
    CHECK_EQ(colormap_rgb24(r, map, 3), 0x123456u);
}

void open_screen_honours_depth_and_allocates_planes() {
    GfxRig r;
    const u32 before = heap_capacity(r);
    // A 128x64 screen without mode bits is Low Res: depth 0 gives one
    // plane, and more planes than the mode has fail.
    put_new_screen(r, kNewScreen, 128, 64, 9, 0, 1, 0);
    CHECK_EQ(open_new(r, kNewScreen), 0u);
    const u32 requests[] = {8, 3, 0};
    const u32 expected[] = {8, 3, 1};
    for (u32 idx = 0; idx < 3; ++idx) {
        put_new_screen(r, kNewScreen, 128, 64, requests[idx], 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        const u32 want = expected[idx];
        CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), want);
        for (u32 plane = 0; plane < 8; ++plane) {
            const u32 ptr = r.get32(screen + sc_BitMap + bm_Planes + plane * 4);
            if (plane < want) {
                CHECK(ptr != 0);
            } else {
                CHECK_EQ(ptr, 0u);
            }
        }
        r.cpu().a[0] = kBuffer;
        r.cpu().d[0] = Screen_SIZEOF;
        r.cpu().d[1] = CUSTOMSCREEN;
        r.cpu().a[1] = screen;
        CHECK_EQ(r.result(Base::Intuition, intuition_lvo::GetScreenData), 1u);
        CHECK_EQ(r.get8(kBuffer + sc_BitMap + bm_Depth), want);

        put_new_window(r, kNewWindow, 0, 0, 64, 32, 0, 0, screen, CUSTOMSCREEN);
        const u32 win = open_win(r, kNewWindow);
        CHECK(win != 0);
        const u32 win_bm = r.get32(r.get32(win + wd_RPort) + rp_BitMap);
        CHECK_EQ(r.get8(win_bm + bm_Depth), want);
        for (u32 plane = 0; plane < 8; ++plane) {
            const u32 ptr = r.get32(win_bm + bm_Planes + plane * 4);
            if (plane < want) {
                CHECK(ptr != 0);
            } else {
                CHECK_EQ(ptr, 0u);
            }
        }
        r.cpu().a[0] = win;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
        r.cpu().a[0] = screen;
        CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
        CHECK_EQ(heap_capacity(r), before);
    }
}

// The words of a display may hand FreeRaster a screen's plane: FreeRaster
// and FreeMem must keep the block, which the screen will free itself, and
// say so once.
void freeing_a_plane_of_a_live_screen_keeps_the_block() {
    GfxRig r;
    const u32 before = heap_capacity(r);

    // AllocRaster reads the low words too: 640 by 400 is 32000 bytes.
    const u32 free_before_raster = r.exec.avail_mem(MEMF_CHIP);
    r.cpu().d[0] = 0x00020000u | 640;
    r.cpu().d[1] = 0x00020000u | 400;
    const u32 raster = r.result(Base::Graphics, graphics_lvo::AllocRaster);
    CHECK(raster != 0);
    CHECK_EQ(free_before_raster - r.exec.avail_mem(MEMF_CHIP), 32000u);
    r.cpu().a[0] = raster;
    r.cpu().d[0] = 640;
    r.cpu().d[1] = 400;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::FreeRaster), ExitReason::Halt);
    CHECK_EQ(r.exec.avail_mem(MEMF_CHIP), free_before_raster);

    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 bitmap = screen + sc_BitMap;
    const u32 first = r.get32(bitmap + bm_Planes);
    const u32 second = r.get32(bitmap + bm_Planes + 4);
    CHECK(first != 0);
    CHECK(second != 0);
    const u32 free_before = r.exec.avail_mem(MEMF_CHIP);

    // MOVE.W loads leave the upper halves of D0 and D1 as they were: only
    // their low words are the width and height.
    r.cpu().a[0] = second;
    r.cpu().d[0] = 0x00010000u | 640;
    r.cpu().d[1] = 0x00010000u | 400;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::FreeRaster), ExitReason::Halt);
    CHECK_EQ(r.exec.avail_mem(MEMF_CHIP), free_before);
    CHECK(gfx_test::logged_containing("the planes of a live bitmap"));

    // FreeMem on a plane pointer keeps it too, as the screen owns both
    // planes in one block.
    r.cpu().a[1] = first;
    r.cpu().d[0] = 80 * 400;
    CHECK_EQ(r.call(Base::Exec, exec_lvo::FreeMem), ExitReason::Halt);
    CHECK_EQ(r.exec.avail_mem(MEMF_CHIP), free_before);

    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
    CHECK_EQ(heap_capacity(r), before);
}

void open_screen_depth8_sets_default_and_chrome_palettes() {
    GfxRig r;
    const u32 before = heap_capacity(r);
    put_new_screen(r, kNewScreen, 128, 64, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    CHECK(map != 0);
    CHECK_EQ(r.get8(map + cm_Type), COLORMAP_TYPE_V39);
    CHECK_EQ(r.get16(map + cm_Count), 256u);
    CHECK(r.get32(map + cm_ColorTable) != 0);
    CHECK(r.get32(map + cm_LowColorBits) != 0);

    CHECK_EQ(colormap_rgb24(r, map, 0), 0xAAAAAAu);
    CHECK_EQ(colormap_rgb24(r, map, 1), 0x000000u);
    CHECK_EQ(colormap_rgb24(r, map, 2), 0xFFFFFFu);
    CHECK_EQ(colormap_rgb24(r, map, 3), 0x6688BBu);
    CHECK_EQ(colormap_rgb24(r, map, 4), 0x7A7E86u);
    CHECK_EQ(colormap_rgb24(r, map, 5), 0xC9CDD4u);
    CHECK_EQ(colormap_rgb24(r, map, 6), 0xAA907Cu);
    CHECK_EQ(colormap_rgb24(r, map, 7), 0xFFA997u);

    CHECK_EQ(colormap_rgb24(r, map, 8), 0x000000u);
    CHECK_EQ(colormap_rgb24(r, map, 8 + 1 * 36 + 2 * 6 + 3), 0x336699u);
    CHECK_EQ(colormap_rgb24(r, map, 8 + 5 * 36 + 3 * 6 + 1), 0xFF9933u);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kScreenBar0 - 1), 0xFFFF33u);

    // The screen bar shades white down to a light grey.
    CHECK_EQ(colormap_rgb24(r, map, chrome::kScreenBar0), 0xFFFFFFu);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kScreenBar3), chrome::screen_bar_rgb(0xFFFFFF, 3));
    CHECK(colormap_rgb24(r, map, chrome::kScreenBar3) < 0xE0E0E0u);

    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(colormap_rgb24(r, map, chrome::kMenuPaperPen + i), chrome::kMenuPalette[i]);
    }

    // The chrome colours are worked out from the default DrawInfo pens: the
    // bars shade FILLPEN (3) and BACKGROUNDPEN (0), the frame takes
    // SHADOWPEN (1) and SHINEPEN (2), and the close stud keeps its red.
    const u32 active[8] = {0x94ACCF, 0x89A1C4, 0x7E96B9, 0x738BAE,
                           0x6880A4, 0x5D7599, 0x526A8E, 0x475F83};
    for (u32 i = 0; i < 8; ++i) {
        CHECK_EQ(colormap_rgb24(r, map, chrome::kActiveBar0 + i), active[i]);
    }
    const u32 inactive[6] = {0xB7B7B7, 0xB1B1B1, 0xABABAB, 0xA5A5A5, 0x9F9F9F, 0x999999};
    for (u32 i = 0; i < 6; ++i) {
        CHECK_EQ(colormap_rgb24(r, map, chrome::kInactiveBar0 + i), inactive[i]);
    }
    CHECK_EQ(colormap_rgb24(r, map, chrome::kFrameDark), 0x000000u);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kFrameLight), 0xFFFFFFu);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kCloseFill), 0xE0605Au);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kCloseRing), 0x9A3330u);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kKnob0), 0xCCCCCCu);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kKnob1), 0xBBBBBBu);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kKnob2), 0xAAAAAAu);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kTrack), 0x808080u);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kTitleActive), 0x000000u);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kTitleInactive), 0x000000u);

    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
    CHECK_EQ(heap_capacity(r), before);

    put_new_screen(r, kNewScreen, 128, 64, 3, 0, 1, 0);
    const u32 depth3 = open_new(r, kNewScreen);
    CHECK(depth3 != 0);
    const u32 map3 = r.get32(depth3 + sc_ViewPort + vp_ColorMap);
    CHECK_EQ(r.get16(map3 + cm_Count), 32u);
    CHECK_EQ(colormap_rgb24(r, map3, 0), 0xAAAAAAu);
    CHECK_EQ(colormap_rgb24(r, map3, 7), 0xFFA997u);
    r.cpu().a[0] = depth3;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
    CHECK_EQ(heap_capacity(r), before);
}

void unimplemented_vector_ends_run() {
    GfxRig r;
    constexpr u32 kSpare = 762;  // one of the vectors 3.2 keeps in reserve
    CHECK_EQ(r.call(Base::Intuition, kSpare), ExitReason::Unimplemented);
    CHECK(logged("intuition: unimplemented LVO -762"));
    CHECK_EQ(r.cpu().pc, r.intuition.intuition_base() - kSpare);
}

void open_window_builds_struct_rastport_and_layer() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get16(window + wd_LeftEdge), 50u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 60u);
    CHECK_EQ(r.get16(window + wd_Width), 200u);
    CHECK_EQ(r.get16(window + wd_Height), 100u);
    CHECK_EQ(r.get32(window + wd_WScreen), screen);
    CHECK_EQ(r.get8(window + wd_BorderLeft), 2u);
    CHECK_EQ(r.get8(window + wd_BorderTop), 15u);
    CHECK_EQ(r.get8(window + wd_BorderRight), 2u);
    CHECK_EQ(r.get8(window + wd_BorderBottom), 2u);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), window);
    CHECK_EQ(r.get32(window + wd_NextWindow), 0u);

    const u32 rp = r.get32(window + wd_RPort);
    const u32 layer = r.get32(window + wd_WLayer);
    CHECK(rp != 0 && layer != 0);
    const u32 win_bm = r.get32(rp + rp_BitMap);
    CHECK(win_bm != 0);
    CHECK(win_bm != screen + sc_BitMap);
    CHECK_EQ(r.get32(layer + ly_SuperBitMap), win_bm);
    CHECK_EQ(r.get32(rp + rp_Layer), layer);
    CHECK_EQ(r.get8(rp + rp_FgPen), 1u);
    CHECK_EQ(r.get8(rp + rp_BgPen), 0u);
    CHECK_EQ(r.get8(rp + rp_DrawMode), JAM2);
    CHECK_EQ(r.get16(rp + rp_cp_x), 0u);
    CHECK_EQ(r.get16(rp + rp_cp_y), 6u);
    CHECK_EQ(r.get32(layer + ly_rp), rp);
    CHECK_EQ(r.get16(layer + ly_MinX), 50u);
    CHECK_EQ(r.get16(layer + ly_MinY), 60u);
    CHECK_EQ(r.get16(layer + ly_MaxX), 249u);
    CHECK_EQ(r.get16(layer + ly_MaxY), 159u);
    CHECK_EQ(r.get32(layer + ly_Window), window);
    CHECK_EQ(window_pixel(r, window, 0, 0), 2u);
    CHECK_EQ(window_pixel(r, window, -1, 0), 0xFFFFFFFFu);
}

void open_window_draws_chrome() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.str(kWinTitle, "H");
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET | WFLG_DEPTHGADGET,
                   kWinTitle, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_Flags),
             static_cast<u32>(WFLG_CLOSEGADGET | WFLG_DEPTHGADGET | WFLG_VISITOR));

    // The raised edge round the window: SHINEPEN (2) top and left, SHADOWPEN
    // (1) bottom and right, the right one owning the top right corner.
    CHECK_EQ(screen_pixel(r, screen, 50, 60), 2u);
    CHECK_EQ(screen_pixel(r, screen, 249, 60), 1u);
    CHECK_EQ(screen_pixel(r, screen, 50, 159), 2u);
    CHECK_EQ(screen_pixel(r, screen, 50, 80), 2u);
    CHECK_EQ(screen_pixel(r, screen, 249, 159), 1u);
    // The inactive bar is BACKGROUNDPEN (0) over the line that tops the
    // sunken edge round the inside.
    CHECK_EQ(screen_pixel(r, screen, 100, 65), 0u);
    CHECK_EQ(screen_pixel(r, screen, 100, 74), 1u);
    CHECK_EQ(screen_pixel(r, screen, 100, 75), 0u);
    CHECK_EQ(screen_pixel(r, screen, 51, 100), 1u);
    CHECK_EQ(screen_pixel(r, screen, 248, 100), 2u);
    CHECK_EQ(screen_pixel(r, screen, 100, 158), 2u);
    // The close image: the groove that ends its raised cell, its body and
    // the square etched in the middle, dark on the left and light on the
    // right.
    CHECK_EQ(screen_pixel(r, screen, 65, 67), 1u);
    CHECK_EQ(screen_pixel(r, screen, 66, 67), 2u);
    CHECK_EQ(screen_pixel(r, screen, 53, 67), 0u);
    CHECK_EQ(screen_pixel(r, screen, 54, 67), 1u);
    CHECK_EQ(screen_pixel(r, screen, 57, 67), 0u);
    CHECK_EQ(screen_pixel(r, screen, 60, 67), 2u);
    // The depth image: the groove that starts its raised cell, the dark
    // sheet behind and the light one in front, the body inside both.
    CHECK_EQ(screen_pixel(r, screen, 234, 67), 1u);
    CHECK_EQ(screen_pixel(r, screen, 235, 67), 2u);
    CHECK_EQ(screen_pixel(r, screen, 239, 64), 1u);
    CHECK_EQ(screen_pixel(r, screen, 240, 65), 0u);
    CHECK_EQ(screen_pixel(r, screen, 241, 66), 2u);
    CHECK_EQ(screen_pixel(r, screen, 242, 67), 0u);
    CHECK_EQ(screen_pixel(r, screen, 69, 63), 1u);

    // Without the close gadget the bar has no button in that corner.
    put_new_window(r, kNewWindow, 300, 60, 200, 100, 0, 0, 0, 0);
    const u32 plain = open_win(r, kNewWindow);
    CHECK(plain != 0);
    CHECK_EQ(screen_pixel(r, screen, 308, 62), 0u);
    CHECK_EQ(screen_pixel(r, screen, 301, 65), 0u);
    CHECK_EQ(screen_pixel(r, screen, 300, 60), 2u);
}

void open_window_default_fills_the_screen_below_the_bar() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 bar = r.get8(screen + sc_BarHeight);
    CHECK(bar > 0);
    put_new_window(r, kNewWindow, 0, 0, 0, 0, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get16(window + wd_LeftEdge), 0u);
    CHECK_EQ(r.get16(window + wd_TopEdge), bar);
    CHECK_EQ(r.get16(window + wd_Width), 640u);
    CHECK_EQ(r.get16(window + wd_Height), 400u - bar);
    const u32 layer = r.get32(window + wd_WLayer);
    CHECK_EQ(r.get16(layer + ly_MinX), 0u);
    CHECK_EQ(r.get16(layer + ly_MinY), bar);
    CHECK_EQ(r.get16(layer + ly_MaxX), 639u);
    CHECK_EQ(r.get16(layer + ly_MaxY), 399u);
    CHECK_EQ(screen_pixel(r, screen, 0, bar), 2u);
}

void windows_open_below_the_screen_bar() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 bar = r.get8(screen + sc_BarHeight);

    // Asked for over the bar, the window opens just below it.
    put_new_window(r, kNewWindow, 20, 3, 200, 100, 0, 0, 0, 0);
    const u32 low = open_win(r, kNewWindow);
    CHECK_EQ(r.get16(low + wd_LeftEdge), 20u);
    CHECK_EQ(r.get16(low + wd_TopEdge), bar);
    CHECK_EQ(r.get16(low + wd_Height), 100u);

    // Below the bar it stays where it asked.
    put_new_window(r, kNewWindow, 20, 50, 200, 100, 0, 0, 0, 0);
    const u32 placed = open_win(r, kNewWindow);
    CHECK_EQ(r.get16(placed + wd_TopEdge), 50u);

    // Too tall for the room below the bar, it moves only as far as it
    // still fits.
    put_new_window(r, kNewWindow, 0, 0, 200, 395, 0, 0, 0, 0);
    const u32 tall = open_win(r, kNewWindow);
    CHECK_EQ(r.get16(tall + wd_TopEdge), 5u);
    CHECK_EQ(r.get16(tall + wd_Height), 395u);

    // A backdrop stays where it asked.
    put_new_window(r, kNewWindow, 0, 0, 200, 100, WFLG_BACKDROP, 0, 0, 0);
    const u32 backdrop = open_win(r, kNewWindow);
    CHECK_EQ(r.get16(backdrop + wd_TopEdge), 0u);
}

u32 view_port_address(GfxRig& r, u32 window) {
    r.cpu().a[0] = window;
    r.cpu().d[0] = 0xDEADBEEF;
    return r.result(Base::Intuition, intuition_lvo::ViewPortAddress);
}

// ViewPortAddress gives the ViewPort of the window's screen, whichever
// screen that is, and 0 for no window.
void view_port_address_gives_the_viewport_of_the_window_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    CHECK(first != 0 && second != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 50, 0, 0, first, CUSTOMSCREEN);
    const u32 on_first = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 10, 20, 100, 50, 0, 0, second, CUSTOMSCREEN);
    const u32 on_second = open_win(r, kNewWindow);
    CHECK(on_first != 0 && on_second != 0);
    CHECK_EQ(view_port_address(r, on_first), first + sc_ViewPort);
    CHECK_EQ(view_port_address(r, on_second), second + sc_ViewPort);
    CHECK_EQ(view_port_address(r, 0), 0u);
}

void open_window_taglist_reads_wa_tags() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    CHECK(first != 0 && second != 0);
    CHECK_EQ(r.display.front_screen, second);

    r.str(kWinTitle, "B");
    put_new_window(r, kNewWindow, 10, 20, 100, 50, 0, 0, second, CUSTOMSCREEN);
    const u32 tags =
        r.tags(kTagList, {{WA_Left, 30}, {WA_Top, 40}, {WA_Width, 200}, {WA_Height, 120},
                          {WA_Flags, WFLG_CLOSEGADGET}, {WA_Title, kWinTitle},
                          {WA_CustomScreen, first}, {TAG_DONE, 0}});
    const u32 window = open_win_tags(r, kNewWindow, tags);
    CHECK(window != 0);
    CHECK_EQ(r.get16(window + wd_LeftEdge), 30u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 40u);
    CHECK_EQ(r.get16(window + wd_Width), 200u);
    CHECK_EQ(r.get16(window + wd_Height), 120u);
    CHECK_EQ(r.get32(window + wd_WScreen), first);
    CHECK((r.get32(window + wd_Flags) & WFLG_CLOSEGADGET) != 0);
    // The window shows the program's own string, as Intuition does.
    CHECK_EQ(r.get32(window + wd_Title), kWinTitle);
    CHECK(r.read_str(kWinTitle) == "B");

    // A null NewWindow takes the tags and the front screen.
    const u32 short_tags = r.tags(kTagList, {{WA_Left, 5}, {WA_Top, 5}, {WA_Width, 64},
                                             {WA_Height, 32}, {TAG_DONE, 0}});
    const u32 plain = open_win_tags(r, 0, short_tags);
    CHECK(plain != 0);
    CHECK_EQ(r.get16(plain + wd_Width), 64u);
    CHECK_EQ(r.get16(plain + wd_Height), 32u);
    CHECK_EQ(r.get32(plain + wd_WScreen), second);
}

void open_window_on_unknown_screen_gives_zero() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 50, 0, 0, 0x123456, CUSTOMSCREEN);
    CHECK_EQ(open_win(r, kNewWindow), 0u);
    CHECK(logged("intuition: window without a screen"));
    CHECK_EQ(r.get32(screen + sc_FirstWindow), 0u);
}

void open_window_null_newwindow_gives_zero_and_faults() {
    GfxRig r;
    r.cpu().a[0] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::OpenWindow), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);

    GfxRig other;
    other.cpu().a[0] = 0;
    other.cpu().a[1] = 0;
    CHECK_EQ(other.call(Base::Intuition, intuition_lvo::OpenWindowTagList),
             ExitReason::BusError);
    CHECK_EQ(other.cpu().fault_addr, kTestGuestBytes);
}

// The TAG_DONE that ends a list needs no data: it may be the last long of
// the memory.
void a_tag_done_is_read_without_its_data() {
    GfxRig r;
    const u32 last = kTestGuestBytes - 4;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    r.put32(last, TAG_DONE);
    const u32 screen = open_tags(r, kNewScreen, last);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 50, 0, 0, screen, CUSTOMSCREEN);
    CHECK(open_win_tags(r, kNewWindow, last) != 0);
}

// OpenScreenTagList and OpenWindowTagList pass over the control tags, end
// at a list that loops as if it ended there, and fail on one they cannot
// read.
void open_tag_lists_are_walked_to_their_end() {
    GfxRig r;
    const u32 more = kTagList + 0x80;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    r.tags(more, {{TAG_SKIP, 0}, {SA_BlockPen, 3}, {TAG_DONE, 0}, {SA_BlockPen, 2}});
    r.tags(kTagList, {{TAG_IGNORE, SA_Depth}, {SA_Depth, 3}, {TAG_SKIP, 1}, {SA_Depth, 4},
                      {SA_Width, 320}, {TAG_SKIP, 0}, {TAG_MORE, more}, {SA_Depth, 1}});
    const u32 screen = open_tags(r, kNewScreen, kTagList);
    CHECK(screen != 0);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 3u);
    CHECK_EQ(r.get16(screen + sc_Width), 320u);
    CHECK_EQ(r.get8(screen + sc_BlockPen), 3u);
    r.tags(kTagList, {{SA_Depth, 1}, {TAG_MORE, kTagList}});
    const u32 looped = open_tags(r, kNewScreen, kTagList);
    CHECK(looped != 0);
    CHECK_EQ(r.get8(looped + sc_BitMap + bm_Depth), 1u);
    // No list is not a list at address 0.
    r.put32(0, TAG_IGNORE);
    r.tags(8, {{SA_Depth, 1}});
    const u32 plain = open_tags(r, kNewScreen, 0);
    CHECK(plain != 0);
    CHECK_EQ(r.get8(plain + sc_BitMap + bm_Depth), 2u);
    r.tags(8, {{0, 0}});
    r.put32(0, 0);

    put_new_window(r, kNewWindow, 10, 20, 100, 50, 0, 0, plain, CUSTOMSCREEN);
    r.tags(more, {{TAG_SKIP, 0}, {WA_Height, 60}, {TAG_DONE, 0}, {WA_Height, 70}});
    r.tags(kTagList, {{TAG_IGNORE, WA_Left}, {WA_Left, 30}, {TAG_SKIP, 1}, {WA_Left, 40},
                      {WA_Width, 120}, {TAG_SKIP, 0}, {TAG_MORE, more}, {WA_Left, 50}});
    const u32 window = open_win_tags(r, kNewWindow, kTagList);
    CHECK(window != 0);
    CHECK_EQ(r.get16(window + wd_LeftEdge), 30u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 20u);
    CHECK_EQ(r.get16(window + wd_Width), 120u);
    CHECK_EQ(r.get16(window + wd_Height), 60u);
    r.tags(kTagList, {{WA_Left, 33}, {TAG_MORE, kTagList}});
    const u32 round = open_win_tags(r, kNewWindow, kTagList);
    CHECK(round != 0);
    CHECK_EQ(r.get16(round + wd_LeftEdge), 33u);
    r.put32(0, TAG_IGNORE);
    r.tags(8, {{WA_Left, 30}});
    const u32 untagged = open_win_tags(r, kNewWindow, 0);
    r.tags(8, {{0, 0}});
    r.put32(0, 0);
    CHECK(untagged != 0);
    CHECK_EQ(r.get16(untagged + wd_LeftEdge), 10u);

    // The last item a walk comes to, and the first it does not.
    const u32 filler = r.exec.raw_alloc((Intuition::kMaxTagItems + 1) * 8, MEMF_PUBLIC);
    CHECK(filler != 0);
    for (u32 i = 0; i <= Intuition::kMaxTagItems; ++i) {
        r.tags(filler + i * 8, {{TAG_IGNORE, 0}});
    }
    r.tags(filler + (Intuition::kMaxTagItems - 1) * 8, {{WA_Left, 44}, {WA_Top, 55}});
    const u32 full = open_win_tags(r, kNewWindow, filler);
    CHECK(full != 0);
    CHECK_EQ(r.get16(full + wd_LeftEdge), 44u);
    CHECK_EQ(r.get16(full + wd_TopEdge), 20u);
    r.tags(filler + (Intuition::kMaxTagItems - 1) * 8, {{SA_Depth, 1}, {SA_Depth, 3}});
    const u32 full_screen = open_tags(r, kNewScreen, filler);
    CHECK(full_screen != 0);
    CHECK_EQ(r.get8(full_screen + sc_BitMap + bm_Depth), 1u);

    // A list that runs off the memory, and an item cut in half there.
    for (u32 lvo : {intuition_lvo::OpenScreenTagList, intuition_lvo::OpenWindowTagList}) {
        for (u32 bytes : {8u, 4u}) {
            const u32 list = kTestGuestBytes - bytes;
            r.put32(kTestGuestBytes - 4, WA_Left);
            r.put32(list, WA_Left);
            r.cpu().a[0] = lvo == intuition_lvo::OpenScreenTagList ? kNewScreen : kNewWindow;
            r.cpu().a[1] = list;
            CHECK_EQ(r.call(Base::Intuition, lvo), ExitReason::BusError);
            CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
        }
    }
}

void open_window_alloc_failure_gives_zero_and_frees() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    std::vector<u32> big;
    for (;;) {
        const u32 at = r.exec.raw_alloc(4096, MEMF_PUBLIC);
        if (at == 0) {
            break;
        }
        big.push_back(at);
    }
    CHECK(!big.empty());
    std::vector<u32> tail;
    for (;;) {
        const u32 at = r.exec.raw_alloc(160, MEMF_PUBLIC);
        if (at == 0) {
            break;
        }
        tail.push_back(at);
    }
    const u32 carved_from = big[0];
    r.exec.raw_free(carved_from, 4096);
    const u32 carved = r.exec.raw_alloc(3936, MEMF_PUBLIC);
    CHECK(carved != 0);

    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    CHECK_EQ(open_win(r, kNewWindow), 0u);
    CHECK(logged("intuition: no memory for a window"));

    // Everything the failed open allocated is free again.
    const u32 restored = r.exec.raw_alloc(160, MEMF_PUBLIC);
    CHECK(restored != 0);
    r.exec.raw_free(restored, 160);
    r.exec.raw_free(carved, 3936);
    for (u32 at : tail) {
        r.exec.raw_free(at, 160);
    }
    for (u32 i = 1; i < big.size(); ++i) {
        r.exec.raw_free(big[i], 4096);
    }
}

// The pen of a pixel of a planar BitMap of two planes, and its setting.
u32 bitmap_pixel(GfxRig& r, u32 bitmap, i32 x, i32 y) {
    const u32 at =
        static_cast<u32>(y) * r.get16(bitmap + bm_BytesPerRow) + (static_cast<u32>(x) >> 3);
    const u32 bit = 0x80u >> (static_cast<u32>(x) & 7);
    u32 pen = 0;
    for (u32 plane = 0; plane < r.get8(bitmap + bm_Depth); ++plane) {
        if ((r.get8(r.get32(bitmap + bm_Planes + plane * 4) + at) & bit) != 0) {
            pen |= 1u << plane;
        }
    }
    return pen;
}

void put_bitmap_pixel(GfxRig& r, u32 bitmap, i32 x, i32 y, u32 pen) {
    const u32 at =
        static_cast<u32>(y) * r.get16(bitmap + bm_BytesPerRow) + (static_cast<u32>(x) >> 3);
    const u32 bit = 0x80u >> (static_cast<u32>(x) & 7);
    for (u32 plane = 0; plane < r.get8(bitmap + bm_Depth); ++plane) {
        const u32 byte = r.get32(bitmap + bm_Planes + plane * 4) + at;
        r.put8(byte, ((pen >> plane) & 1) != 0 ? r.get8(byte) | bit : r.get8(byte) & ~bit);
    }
}

// A cleared planar BitMap of two planes, width by height, in guest memory.
u32 make_super_bitmap(GfxRig& r, u32 at, u32 width, u32 height) {
    const u32 bpr = (width + 15) / 16 * 2;
    const u32 planes = r.exec.raw_alloc(bpr * height * 2, MEMF_CHIP | MEMF_CLEAR);
    CHECK(planes != 0);
    r.put16(at + bm_BytesPerRow, bpr);
    r.put16(at + bm_Rows, height);
    r.put8(at + bm_Flags, 0);
    r.put8(at + bm_Depth, 2);
    for (u32 plane = 0; plane < 8; ++plane) {
        r.put32(at + bm_Planes + plane * 4, plane < 2 ? planes + plane * bpr * height : 0);
    }
    return at;
}

void fill_rastport(GfxRig& r, u32 rp, u32 pen, i32 x0, i32 y0, i32 x1, i32 y1) {
    r.cpu().a[1] = rp;
    r.cpu().d[0] = pen;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = static_cast<u32>(x0);
    r.cpu().d[1] = static_cast<u32>(y0);
    r.cpu().d[2] = static_cast<u32>(x1);
    r.cpu().d[3] = static_cast<u32>(y1);
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);
}

void call_with_layer(GfxRig& r, u32 lvo, u32 layer) {
    r.cpu().a[0] = layer;
    CHECK_EQ(r.call(Base::Graphics, lvo), ExitReason::Halt);
}

// A GimmeZeroZero window draws through a RastPort and layer inside its
// borders, at coordinates from the inner corner, and keeps the borders in a
// RastPort of their own. The inner layer follows the window when it moves.
void gimme_zero_zero_window_draws_inside_its_borders() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 before = heap_capacity(r);
    const u32 tags = r.tags(kTagList, {{WA_Left, 50}, {WA_Top, 60}, {WA_Width, 200},
                                       {WA_Height, 100},
                                       {WA_Flags, WFLG_DRAGBAR | WFLG_CLOSEGADGET},
                                       {WA_GimmeZeroZero, 1}, {TAG_DONE, 0}});
    const u32 window = open_win_tags(r, 0, tags);
    CHECK(window != 0);
    CHECK((r.get32(window + wd_Flags) & WFLG_GIMMEZEROZERO) != 0);
    const i32 bl = static_cast<i32>(r.get8(window + wd_BorderLeft));
    const i32 bt = static_cast<i32>(r.get8(window + wd_BorderTop));
    const i32 br = static_cast<i32>(r.get8(window + wd_BorderRight));
    const i32 bb = static_cast<i32>(r.get8(window + wd_BorderBottom));
    const u32 rp = r.get32(window + wd_RPort);
    const u32 border_rp = r.get32(window + wd_BorderRPort);
    const u32 layer = r.get32(window + wd_WLayer);
    CHECK(rp != 0 && border_rp != 0 && rp != border_rp);
    CHECK_EQ(r.get32(rp + rp_Layer), layer);
    CHECK(r.get32(border_rp + rp_Layer) != layer);
    CHECK_EQ(r.get32(rp + rp_BitMap), r.get32(border_rp + rp_BitMap));
    CHECK_EQ(r.get32(layer + ly_rp), rp);
    CHECK_EQ(r.get32(layer + ly_Window), window);
    CHECK_EQ(r.get16(layer + ly_MinX), static_cast<u32>(50 + bl));
    CHECK_EQ(r.get16(layer + ly_MinY), static_cast<u32>(60 + bt));
    CHECK_EQ(r.get16(layer + ly_MaxX), static_cast<u32>(50 + 200 - br - 1));
    CHECK_EQ(r.get16(layer + ly_MaxY), static_cast<u32>(60 + 100 - bb - 1));
    CHECK_EQ(r.get16(window + wd_GZZWidth), static_cast<u32>(200 - bl - br));
    CHECK_EQ(r.get16(window + wd_GZZHeight), static_cast<u32>(100 - bt - bb));

    // A fill past every edge covers the inside and leaves the borders.
    const u32 border = screen_pixel(r, screen, 50 + bl - 1, 60 + bt);
    fill_rastport(r, rp, 3, -10, -10, 400, 400);
    CHECK_EQ(window_pixel(r, window, 0, 0), 3u);
    CHECK_EQ(screen_pixel(r, screen, 50 + bl, 60 + bt), 3u);
    CHECK_EQ(screen_pixel(r, screen, 50 + 200 - br - 1, 60 + 100 - bb - 1), 3u);
    CHECK_EQ(screen_pixel(r, screen, 50 + bl - 1, 60 + bt), border);
    CHECK(screen_pixel(r, screen, 50 + 200 - br, 60 + bt) != 3u);
    CHECK(screen_pixel(r, screen, 50 + bl, 60 + bt - 1) != 3u);
    CHECK(screen_pixel(r, screen, 50 + bl, 60 + 100 - bb) != 3u);
    CHECK_EQ(screen_pixel(r, screen, 49, 60 + bt), 0u);

    r.intuition.move_window_to(window, 120, 150);
    CHECK_EQ(r.get16(layer + ly_MinX), static_cast<u32>(120 + bl));
    CHECK_EQ(r.get16(layer + ly_MinY), static_cast<u32>(150 + bt));
    fill_rastport(r, rp, 1, 5, 5, 5, 5);
    CHECK_EQ(screen_pixel(r, screen, 120 + bl + 5, 150 + bt + 5), 1u);
    CHECK_EQ(screen_pixel(r, screen, 120 + bl + 4, 150 + bt + 5), 3u);

    r.cpu().a[0] = window;
    r.call(Base::Intuition, intuition_lvo::CloseWindow);
    CHECK_EQ(heap_capacity(r), before);
}

// A super bitmap window shows its BitMap when it opens. Drawing reaches no
// further than the BitMap; SyncSBitMap brings what the window shows into
// it and CopySBitMap shows what the program wrote there itself, behind
// other windows too.
void super_bitmap_window_shows_and_keeps_its_bitmap() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 super = make_super_bitmap(r, kData + 0x3000, 64, 40);
    put_bitmap_pixel(r, super, 0, 0, 1);
    put_bitmap_pixel(r, super, 5, 3, 2);
    const u32 tags = r.tags(kTagList, {{WA_Left, 50}, {WA_Top, 60}, {WA_InnerWidth, 80},
                                       {WA_InnerHeight, 50}, {WA_SuperBitMap, super},
                                       {WA_Flags, WFLG_GIMMEZEROZERO | WFLG_DRAGBAR},
                                       {TAG_DONE, 0}});
    const u32 window = open_win_tags(r, 0, tags);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_REFRESHBITS, WFLG_SUPER_BITMAP);
    const i32 left = 50 + static_cast<i32>(r.get8(window + wd_BorderLeft));
    const i32 top = 60 + static_cast<i32>(r.get8(window + wd_BorderTop));
    const u32 rp = r.get32(window + wd_RPort);
    const u32 layer = r.get32(window + wd_WLayer);
    CHECK_EQ(r.get32(layer + ly_SuperBitMap), super);
    CHECK_EQ(r.get16(layer + ly_Flags), LAYERSUPER | LAYERSMART);
    CHECK_EQ(window_pixel(r, window, 0, 0), 1u);
    CHECK_EQ(window_pixel(r, window, 5, 3), 2u);
    CHECK_EQ(screen_pixel(r, screen, left + 5, top + 3), 2u);

    // Past the BitMap's 64 by 40 pixels there is nothing to draw on.
    fill_rastport(r, rp, 3, 10, 10, 79, 49);
    CHECK_EQ(window_pixel(r, window, 63, 39), 3u);
    CHECK_EQ(window_pixel(r, window, 64, 10), 0xFFFFFFFFu);
    CHECK_EQ(window_pixel(r, window, 10, 40), 0xFFFFFFFFu);
    CHECK(screen_pixel(r, screen, left + 64, top + 10) != 3u);
    CHECK(screen_pixel(r, screen, left + 10, top + 40) != 3u);
    CHECK_EQ(bitmap_pixel(r, super, 10, 10), 0u);
    call_with_layer(r, graphics_lvo::SyncSBitMap, layer);
    CHECK_EQ(bitmap_pixel(r, super, 10, 10), 3u);
    CHECK_EQ(bitmap_pixel(r, super, 63, 39), 3u);
    CHECK_EQ(bitmap_pixel(r, super, 5, 3), 2u);
    CHECK_EQ(bitmap_pixel(r, super, 9, 9), 0u);

    put_bitmap_pixel(r, super, 20, 20, 1);
    CHECK_EQ(window_pixel(r, window, 20, 20), 3u);
    call_with_layer(r, graphics_lvo::CopySBitMap, layer);
    CHECK_EQ(window_pixel(r, window, 20, 20), 1u);
    CHECK_EQ(screen_pixel(r, screen, left + 20, top + 20), 1u);

    // Behind another window the copy changes only what still shows.
    const u32 cover_tags = r.tags(kTagList + 0x80, {{WA_Left, left + 30}, {WA_Top, top},
                                                    {WA_Width, 100}, {WA_Height, 80},
                                                    {WA_Flags, WFLG_BORDERLESS}, {TAG_DONE, 0}});
    const u32 cover = open_win_tags(r, 0, cover_tags);
    CHECK(cover != 0);
    fill_rastport(r, r.get32(cover + wd_RPort), 2, 0, 0, 99, 79);
    put_bitmap_pixel(r, super, 40, 20, 1);
    put_bitmap_pixel(r, super, 25, 20, 2);
    call_with_layer(r, graphics_lvo::CopySBitMap, layer);
    CHECK_EQ(screen_pixel(r, screen, left + 40, top + 20), 2u);
    CHECK_EQ(screen_pixel(r, screen, left + 25, top + 20), 2u);
    CHECK_EQ(screen_pixel(r, screen, left + 20, top + 20), 1u);
    r.cpu().a[0] = cover;
    r.call(Base::Intuition, intuition_lvo::CloseWindow);
    CHECK_EQ(screen_pixel(r, screen, left + 40, top + 20), 1u);

    // A window moved shows the same BitMap at its new place.
    r.intuition.move_window_to(window, 200, 100);
    const i32 moved_x = 200 + static_cast<i32>(r.get8(window + wd_BorderLeft));
    const i32 moved_y = 100 + static_cast<i32>(r.get8(window + wd_BorderTop));
    CHECK_EQ(screen_pixel(r, screen, moved_x + 40, moved_y + 20), 1u);
    CHECK_EQ(screen_pixel(r, screen, moved_x + 5, moved_y + 3), 2u);
    CHECK_EQ(screen_pixel(r, screen, left + 40, top + 20), 0u);
}

// A super bitmap window made larger shows more of its BitMap, as kept from
// what it showed before.
void super_bitmap_window_shows_more_of_it_when_sized() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 super = make_super_bitmap(r, kData + 0x3000, 96, 64);
    put_bitmap_pixel(r, super, 70, 50, 2);
    const u32 tags = r.tags(kTagList, {{WA_Left, 50}, {WA_Top, 60}, {WA_InnerWidth, 40},
                                       {WA_InnerHeight, 30}, {WA_MaxWidth, 300},
                                       {WA_MaxHeight, 200}, {WA_SuperBitMap, super},
                                       {WA_Flags, WFLG_GIMMEZEROZERO | WFLG_SIZEGADGET},
                                       {TAG_DONE, 0}});
    const u32 window = open_win_tags(r, 0, tags);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    fill_rastport(r, rp, 1, 0, 0, 3, 3);
    CHECK_EQ(window_pixel(r, window, 70, 50), 0xFFFFFFFFu);

    r.intuition.size_window_to(window, 150, 120);
    CHECK_EQ(window_pixel(r, window, 70, 50), 2u);
    CHECK_EQ(window_pixel(r, window, 3, 3), 1u);
    CHECK_EQ(bitmap_pixel(r, super, 3, 3), 1u);
    const i32 left = 50 + static_cast<i32>(r.get8(window + wd_BorderLeft));
    const i32 top = 60 + static_cast<i32>(r.get8(window + wd_BorderTop));
    CHECK_EQ(screen_pixel(r, screen, left + 70, top + 50), 2u);
}

// Every window of the front screen follows the pointer, the active one or
// not, in MouseX and MouseY from its corner and in GZZMouseX and GZZMouseY
// from the inner corner of a GimmeZeroZero window; the screen and the
// IntuitionBase have it too.
void windows_follow_the_pointer() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 plain = open_win(r, kNewWindow);
    const u32 tags = r.tags(kTagList, {{WA_Left, 300}, {WA_Top, 40}, {WA_Width, 100},
                                       {WA_Height, 60}, {WA_GimmeZeroZero, 1},
                                       {TAG_DONE, 0}});
    const u32 gzz = open_win_tags(r, 0, tags);
    CHECK(plain != 0 && gzz != 0);
    const auto word = [&](u32 at) { return static_cast<i32>(static_cast<i16>(r.get16(at))); };

    r.intuition.pointer_event(120, 30, 0, 0, 0, true);
    CHECK_EQ(word(plain + wd_MouseX), 70);
    CHECK_EQ(word(plain + wd_MouseY), -30);
    CHECK_EQ(word(plain + wd_GZZMouseX), 70);
    CHECK_EQ(word(gzz + wd_MouseX), -180);
    CHECK_EQ(word(gzz + wd_MouseY), -10);
    CHECK_EQ(word(gzz + wd_GZZMouseX), -180 - static_cast<i32>(r.get8(gzz + wd_BorderLeft)));
    CHECK_EQ(word(gzz + wd_GZZMouseY), -10 - static_cast<i32>(r.get8(gzz + wd_BorderTop)));
    CHECK_EQ(word(screen + sc_MouseX), 120);
    CHECK_EQ(word(screen + sc_MouseY), 30);
    CHECK_EQ(word(r.intuition.intuition_base() + 70), 120);
    CHECK_EQ(word(r.intuition.intuition_base() + 68), 30);

    // A window that moves under the pointer has it somewhere else.
    r.intuition.move_window_to(plain, 100, 10);
    CHECK_EQ(word(plain + wd_MouseX), 20);
    CHECK_EQ(word(plain + wd_MouseY), 20);
}

// ClipBlit to and from a window reads and writes the window's own bitmap at
// window coordinates, wherever the window sits on the screen: a gadget's
// saved background comes back as it was.
// A program may write the screen's bitmap itself, as SysInfo does when it
// unpacks its picture into the planes of a screen a borderless window
// covers. What it writes shows in the window under it, as on a screen
// whose windows draw straight into its bitmap: drawing in the window keeps
// it where the window does not draw, and the window carries it when it
// moves.
void writes_to_the_screen_bitmap_stay_in_the_window_under_them() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 200, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 100, 50, 200, 100, WFLG_BORDERLESS, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 bitmap = screen + sc_BitMap;
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    const auto poke = [&](i32 x, i32 y, u32 pen) {
        for (u32 plane = 0; plane < 2; ++plane) {
            const u32 at = r.get32(bitmap + bm_Planes + plane * 4) + static_cast<u32>(y) * bpr +
                           static_cast<u32>(x) / 8;
            const u32 bit = 0x80u >> (x & 7);
            const u32 old = r.get8(at);
            r.put8(at, (pen >> plane) & 1 ? (old | bit) : (old & ~bit));
        }
    };
    poke(150, 60, 3);
    poke(151, 60, 3);
    poke(20, 20, 2);
    // The window draws over part of what was written and next to the rest.
    const u32 wrp = r.get32(window + wd_RPort);
    r.cpu().a[1] = wrp;
    r.cpu().d[0] = 1;
    r.call(Base::Graphics, graphics_lvo::SetAPen);
    r.cpu().a[1] = wrp;
    r.cpu().d[0] = 51;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = 60;
    r.cpu().d[3] = 20;
    r.call(Base::Graphics, graphics_lvo::RectFill);
    CHECK_EQ(screen_pixel(r, screen, 150, 60), 3u);
    CHECK_EQ(screen_pixel(r, screen, 151, 60), 1u);
    // The window takes it along, and the backdrop keeps its own.
    r.cpu().a[0] = window;
    r.cpu().d[0] = 10;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::MoveWindow), ExitReason::Halt);
    CHECK_EQ(window_pixel(r, window, 50, 10), 3u);
    CHECK_EQ(window_pixel(r, window, 51, 10), 1u);
    CHECK_EQ(screen_pixel(r, screen, 160, 60), 3u);
    CHECK_EQ(screen_pixel(r, screen, 161, 60), 1u);
    CHECK_EQ(screen_pixel(r, screen, 150, 60), 0u);
    CHECK_EQ(screen_pixel(r, screen, 20, 20), 2u);
    // A window that draws over a written pixel keeps what it drew.
    poke(175, 62, 2);
    r.cpu().a[1] = wrp;
    r.cpu().d[0] = 61;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = 70;
    r.cpu().d[3] = 20;
    r.call(Base::Graphics, graphics_lvo::RectFill);
    CHECK_EQ(screen_pixel(r, screen, 175, 62), 1u);
    CHECK_EQ(window_pixel(r, window, 65, 12), 1u);
}

// What a program drew through the screen's RastPort before a window opens
// stays with the window that lay under it, and does not show in the new
// one, as SysInfo's memory window over its main window shows.
void screen_drawing_before_a_window_opens_stays_under_it() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 200, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 0, 0, 640, 200, WFLG_BORDERLESS, 0, screen, CUSTOMSCREEN);
    const u32 under = open_win(r, kNewWindow);
    CHECK(under != 0);
    const u32 srp = screen + sc_RastPort;
    r.cpu().a[1] = srp;
    r.cpu().d[0] = 3;
    r.call(Base::Graphics, graphics_lvo::SetAPen);
    r.cpu().a[1] = srp;
    r.cpu().d[0] = 100;
    r.cpu().d[1] = 50;
    r.cpu().d[2] = 120;
    r.cpu().d[3] = 60;
    r.call(Base::Graphics, graphics_lvo::RectFill);
    CHECK_EQ(screen_pixel(r, screen, 110, 55), 3u);
    put_new_window(r, kNewWindow, 50, 20, 300, 100, WFLG_BORDERLESS, 0, screen, CUSTOMSCREEN);
    const u32 over = open_win(r, kNewWindow);
    CHECK(over != 0);
    CHECK_EQ(window_pixel(r, over, 60, 35), 0u);
    CHECK_EQ(screen_pixel(r, screen, 110, 55), 0u);
    CHECK_EQ(window_pixel(r, under, 110, 55), 3u);
    r.cpu().a[0] = over;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK_EQ(screen_pixel(r, screen, 110, 55), 3u);
}

// A program may change its screen's BitMap: compose keeps to what the
// bitmap has now, and never to what it had when it was last composed.
void a_reshaped_screen_bitmap_is_composed_within_it() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 200, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 0, 0, 640, 200, WFLG_BORDERLESS, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 bitmap = screen + sc_BitMap;
    const u32 wrp = r.get32(window + wd_RPort);
    const auto fill = [&](u32 pen, i32 x0, i32 y0, i32 x1, i32 y1) {
        r.cpu().a[1] = wrp;
        r.cpu().d[0] = pen;
        r.call(Base::Graphics, graphics_lvo::SetAPen);
        r.cpu().a[1] = wrp;
        r.cpu().d[0] = static_cast<u32>(x0);
        r.cpu().d[1] = static_cast<u32>(y0);
        r.cpu().d[2] = static_cast<u32>(x1);
        r.cpu().d[3] = static_cast<u32>(y1);
        r.call(Base::Graphics, graphics_lvo::RectFill);
    };
    fill(1, 0, 0, 639, 199);
    // The same bytes, rows twice as long and half as many.
    r.put16(bitmap + bm_BytesPerRow, 160);
    r.put16(bitmap + bm_Rows, 100);
    fill(2, 0, 150, 639, 199);
    fill(3, 600, 0, 639, 199);
    // Fewer rows and planes, then more planes than there are.
    r.put16(bitmap + bm_BytesPerRow, 80);
    r.put16(bitmap + bm_Rows, 50);
    r.put8(bitmap + bm_Depth, 1);
    fill(1, 0, 0, 639, 199);
    r.put16(bitmap + bm_Rows, 200);
    r.put8(bitmap + bm_Depth, 2);
    fill(2, 0, 0, 639, 199);
    CHECK_EQ(screen_pixel(r, screen, 10, 10), 2u);
}

void clip_blit_uses_window_coordinates() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 100, 60, 200, 100, WFLG_BORDERLESS, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 wrp = r.get32(window + wd_RPort);
    const auto plot = [&](u32 rp, i32 x, i32 y, u32 pen) {
        r.cpu().a[1] = rp;
        r.cpu().d[0] = pen;
        r.call(Base::Graphics, graphics_lvo::SetAPen);
        r.cpu().a[1] = rp;
        r.cpu().d[0] = static_cast<u32>(x);
        r.cpu().d[1] = static_cast<u32>(y);
        r.call(Base::Graphics, graphics_lvo::WritePixel);
    };
    const auto pixel = [&](u32 rp, i32 x, i32 y) {
        r.cpu().a[1] = rp;
        r.cpu().d[0] = static_cast<u32>(x);
        r.cpu().d[1] = static_cast<u32>(y);
        return r.result(Base::Graphics, graphics_lvo::ReadPixel);
    };
    const auto clip_blit = [&](u32 src, i32 sx, i32 sy, u32 dst, i32 dx, i32 dy, u32 w, u32 h) {
        r.cpu().a[0] = src;
        r.cpu().d[0] = static_cast<u32>(sx);
        r.cpu().d[1] = static_cast<u32>(sy);
        r.cpu().a[1] = dst;
        r.cpu().d[2] = static_cast<u32>(dx);
        r.cpu().d[3] = static_cast<u32>(dy);
        r.cpu().d[4] = w;
        r.cpu().d[5] = h;
        r.cpu().d[6] = 0xC0;
        r.call(Base::Graphics, graphics_lvo::ClipBlit);
    };
    plot(wrp, 20, 30, 5);
    plot(wrp, 21, 30, 6);

    // An off-screen RastPort over a bitmap of the screen's depth.
    r.cpu().d[0] = 16;
    r.cpu().d[1] = 8;
    r.cpu().d[2] = 8;
    r.cpu().d[3] = 0;
    r.cpu().a[0] = 0;
    const u32 bitmap = r.result(Base::Graphics, graphics_lvo::AllocBitMap);
    CHECK(bitmap != 0);
    const u32 save = kData + 0x3000;
    r.cpu().a[1] = save;
    r.call(Base::Graphics, graphics_lvo::InitRastPort);
    r.put32(save + rp_BitMap, bitmap);

    clip_blit(wrp, 20, 30, save, 0, 0, 2, 1);
    CHECK_EQ(pixel(save, 0, 0), 5u);
    CHECK_EQ(pixel(save, 1, 0), 6u);

    clip_blit(save, 0, 0, wrp, 50, 40, 2, 1);
    CHECK_EQ(pixel(wrp, 50, 40), 5u);
    CHECK_EQ(pixel(wrp, 51, 40), 6u);
}

void a_window_there_is_no_memory_for_gives_zero() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 0, 0, 32, 32, 0, 0, 0, 0);
    {
        const FailingMemory none(0);
        gfx_test::g_lines.clear();
        CHECK_EQ(open_win(r, kNewWindow), 0u);
        CHECK(logged("intuition: no memory for another window"));
        CHECK_EQ(r.get32(screen + sc_FirstWindow), 0u);
    }
    // Memory is all that bounds the windows.
    constexpr u32 kWindows = 300;
    for (u32 i = 0; i < kWindows; ++i) {
        CHECK(open_win(r, kNewWindow) != 0);
    }
    u32 count = 0;
    u32 window = r.get32(screen + sc_FirstWindow);
    while (window != 0 && count <= kWindows) {
        ++count;
        window = r.get32(window + wd_NextWindow);
    }
    CHECK_EQ(count, kWindows);
}

void more_than_sixteen_windows_open_and_close_in_any_order() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 0, 0, 32, 32, 0, 0, 0, 0);
    std::vector<u32> windows;
    for (u32 i = 0; i < 40; ++i) {
        windows.push_back(open_win(r, kNewWindow));
        CHECK(windows.back() != 0);
    }
    // Each window opens in front of the ones before it.
    u32 behind = r.get32(screen + sc_FirstWindow);
    for (auto window = windows.rbegin(); window != windows.rend(); ++window) {
        CHECK_EQ(behind, *window);
        CHECK(r.intuition.window_open(*window));
        behind = r.get32(behind + wd_NextWindow);
    }
    CHECK_EQ(behind, 0u);

    for (usize i = 0; i < windows.size(); i += 2) {
        r.intuition.close_window(windows[i]);
        CHECK(!r.intuition.window_open(windows[i]));
    }
    for (usize i = 1; i < windows.size(); i += 2) {
        CHECK(r.intuition.window_open(windows[i]));
        r.intuition.close_window(windows[i]);
    }
    CHECK_EQ(r.get32(screen + sc_FirstWindow), 0u);
}

void window_text_goes_into_the_window_only() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);

    const std::vector<u8> before = screen_planes(r, screen);
    r.graphics.set_pens(rp, 3, 0, JAM1);
    r.graphics.move(rp, 2 + static_cast<i32>(r.get8(window + wd_BorderLeft)),
                    7 + static_cast<i32>(r.get8(window + wd_BorderTop)));
    const u8 text[] = {'H', 'H'};
    CHECK_EQ(r.graphics.text(rp, text, 2), 16u);
    const std::vector<u8> after = screen_planes(r, screen);
    CHECK(changed_only_inside(before, after, 80, 400, 52, 75, 247, 157));
    CHECK_EQ(screen_pixel(r, screen, 54, 76), 3u);
    CHECK_EQ(screen_pixel(r, screen, 50, 78), 2u);
    CHECK_EQ(screen_pixel(r, screen, 249, 78), 1u);
    CHECK_EQ(screen_pixel(r, screen, 100, 74), 1u);
}

void text_longer_than_window_is_clipped() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 60, 50, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);

    const std::vector<u8> before = screen_planes(r, screen);
    u8 text[40];
    for (u32 i = 0; i < 40; ++i) {
        text[i] = 'H';
    }
    r.graphics.set_pens(rp, 1, 0, JAM1);
    r.graphics.move(rp, static_cast<i32>(r.get8(window + wd_BorderLeft)),
                    static_cast<i32>(r.get8(window + wd_BorderTop)) + 6);
    CHECK_EQ(r.graphics.text(rp, text, 40), 320u);
    const std::vector<u8> after = screen_planes(r, screen);
    CHECK(changed_only_inside(before, after, 80, 400, 50, 60, 109, 159));
    CHECK_EQ(r.get16(rp + rp_cp_x), 322u);
    CHECK_EQ(screen_pixel(r, screen, 110, 76), 0u);
}

void close_window_repaints_and_unlinks() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 before = heap_capacity(r);
    r.str(kWinTitle, "H");
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET, kWinTitle, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), window);

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), 0u);
    CHECK_EQ(heap_capacity(r), before);
    CHECK_EQ(screen_pixel(r, screen, 50, 60), 0u);
    CHECK_EQ(screen_pixel(r, screen, 100, 65), 0u);
    CHECK_EQ(screen_pixel(r, screen, 249, 159), 0u);
    CHECK_EQ(screen_pixel(r, screen, 5, 5), 2u);
    CHECK_EQ(screen_pixel(r, screen, 5, 14), 1u);
    CHECK(refreshed(r, screen, 50, 60, 249, 159));
}

void close_window_twice_and_null_ignored() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    const usize refreshes = r.refreshes.size();
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK_EQ(r.refreshes.size(), refreshes);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), 0u);
}

// RefreshWindowFrame draws a window's border again over what a program
// drew there, and leaves what is inside the border alone.
void refresh_window_frame_redraws_the_border_only() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    const i32 inside_x = r.get8(window + wd_BorderLeft) + 10;
    const i32 inside_y = r.get8(window + wd_BorderTop) + 10;
    const u32 left_edge = window_pixel(r, window, 0, 50);
    const u32 bottom_edge = window_pixel(r, window, 100, 99);
    const u32 bar = window_pixel(r, window, 100, 5);

    // Paint over the whole window, border and all.
    r.graphics.set_pens(rp, 3, 0, JAM1);
    r.graphics.rect_fill(rp, 0, 0, 199, 99);
    CHECK_EQ(window_pixel(r, window, 0, 50), 3u);
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshWindowFrame), ExitReason::Halt);
    CHECK_EQ(window_pixel(r, window, 0, 50), left_edge);
    CHECK_EQ(window_pixel(r, window, 100, 99), bottom_edge);
    CHECK_EQ(window_pixel(r, window, 100, 5), bar);
    CHECK_EQ(window_pixel(r, window, inside_x, inside_y), 3u);
    CHECK_EQ(screen_pixel(r, screen, 50, 110), left_edge);

    r.cpu().a[0] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshWindowFrame), ExitReason::Halt);
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
}

// A gadget in a border that does not say so comes back with the frame, and
// an upright bar there fills the border.
void border_gadgets_need_no_flag() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_SIZEGADGET | WFLG_SIZEBRIGHT, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const i32 border = r.get8(window + wd_BorderRight);
    const u32 rp = r.get32(window + wd_RPort);

    // A bar six pixels wide, as MultiView makes it.
    const u32 gadget = r.exec.alloc_mem(Gadget_SIZEOF + PropInfo_SIZEOF, MEMF_CLEAR);
    const u32 info = gadget + Gadget_SIZEOF;
    CHECK(gadget != 0);
    r.put16(gadget + gg_LeftEdge, static_cast<u32>(200 - border + 4));
    r.put16(gadget + gg_TopEdge, 30);
    r.put16(gadget + gg_Width, 6);
    r.put16(gadget + gg_Height, 40);
    r.put16(gadget + gg_Activation, GACT_IMMEDIATE | GACT_RELVERIFY);
    r.put16(gadget + gg_GadgetType, GTYP_PROPGADGET);
    r.put32(gadget + gg_SpecialInfo, info);
    r.put16(info + pi_Flags, AUTOKNOB | FREEVERT | PROPNEWLOOK);
    r.put16(info + pi_HorizBody, 0xFFFF);
    r.put16(info + pi_VertBody, 0xFFFF);
    r.intuition.add_glist(window, gadget, -1, 1);
    r.intuition.refresh_glist(gadget, window, 1);
    const i32 left = 200 - border + 2;
    const i32 right = 200 - 3;
    std::vector<u32> drawn;
    for (i32 x = 200 - border; x < 200; ++x) {
        drawn.push_back(window_pixel(r, window, x, 50));
    }
    CHECK(window_pixel(r, window, left, 50) != window_pixel(r, window, left - 1, 50));
    CHECK(window_pixel(r, window, right, 50) != window_pixel(r, window, right + 1, 50));

    r.graphics.set_pens(rp, 3, 0, JAM1);
    r.graphics.rect_fill(rp, 200 - border, 30, 199, 69);
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshWindowFrame), ExitReason::Halt);
    for (i32 x = left; x <= right; ++x) {
        CHECK_EQ(window_pixel(r, window, x, 50), drawn[static_cast<usize>(x - (200 - border))]);
    }

    r.intuition.remove_glist(window, gadget, 1);
    r.exec.free_mem(gadget, Gadget_SIZEOF + PropInfo_SIZEOF);
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
}

// A window whose contents would have filled the screen between the borders of
// AmigaOS 3.1 reaches the screen's edge, and a smaller one keeps its size.
void contents_for_a_full_screen_fill_it() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 flags = WFLG_SIZEGADGET | WFLG_SIZEBRIGHT;
    const auto width = [&](u32 left, u32 inner) {
        const u32 window = open_win_tags(
            r, 0,
            r.tags(kTagList, {{WA_Left, left}, {WA_Top, 20}, {WA_InnerWidth, inner},
                              {WA_InnerHeight, 60}, {WA_Flags, flags}, {TAG_DONE, 0}}));
        CHECK(window != 0);
        const u32 opened = r.get16(window + wd_Width);
        r.cpu().a[0] = window;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
        return opened;
    };
    CHECK_EQ(width(0, 618), 640u);
    CHECK_EQ(width(40, 578), 600u);
    CHECK_EQ(width(0, 640), 640u);
    CHECK_EQ(width(0, 617), 617u + chrome::kBorderLeft + chrome::kSizeBorderRight);
}

// In a theme that paints the whole frame with the title, the gadgets in the
// borders come back over it when the title changes.
void a_new_title_keeps_the_border_gadgets() {
    const chrome::Theme before = chrome::theme();
    chrome::set_theme(chrome::Theme::OS4);
    {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
        CHECK(open_new(r, kNewScreen) != 0);
        put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_SIZEGADGET | WFLG_SIZEBRIGHT, 0, 0,
                       0);
        const u32 window = open_win(r, kNewWindow);
        CHECK(window != 0);
        const i32 left = 200 - r.get8(window + wd_BorderRight) + 2;

        const u32 gadget = r.exec.alloc_mem(Gadget_SIZEOF + PropInfo_SIZEOF, MEMF_CLEAR);
        const u32 info = gadget + Gadget_SIZEOF;
        CHECK(gadget != 0);
        r.put16(gadget + gg_LeftEdge, static_cast<u32>(left));
        r.put16(gadget + gg_TopEdge, 30);
        r.put16(gadget + gg_Width, 10);
        r.put16(gadget + gg_Height, 40);
        r.put16(gadget + gg_GadgetType, GTYP_PROPGADGET);
        r.put32(gadget + gg_SpecialInfo, info);
        r.put16(info + pi_Flags, AUTOKNOB | FREEVERT | PROPNEWLOOK);
        r.put16(info + pi_HorizBody, 0xFFFF);
        r.put16(info + pi_VertBody, 0xFFFF);
        const u32 frame = window_pixel(r, window, left + 4, 40);
        r.intuition.add_glist(window, gadget, -1, 1);
        r.intuition.refresh_glist(gadget, window, 1);
        const u32 knob = window_pixel(r, window, left + 4, 40);
        CHECK(knob != frame);

        r.str(kWinTitle, "B");
        r.cpu().a[0] = window;
        r.cpu().a[1] = kWinTitle;
        r.cpu().a[2] = 0xFFFFFFFF;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetWindowTitles), ExitReason::Halt);
        CHECK_EQ(window_pixel(r, window, left + 4, 40), knob);

        r.intuition.remove_glist(window, gadget, 1);
        r.exec.free_mem(gadget, Gadget_SIZEOF + PropInfo_SIZEOF);
        r.cpu().a[0] = window;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    }
    chrome::set_theme(before);
}

void set_window_titles_redraws_title() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.str(kWinTitle, "A");
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET, kWinTitle, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(screen_pixel(r, screen, 69, 63), 0u);

    r.str(kWinTitle, "B");
    r.cpu().a[0] = window;
    r.cpu().a[1] = kWinTitle;
    r.cpu().a[2] = 0xFFFFFFFF;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetWindowTitles), ExitReason::Halt);
    CHECK_EQ(r.get32(window + wd_Title), kWinTitle);
    CHECK_EQ(screen_pixel(r, screen, 69, 63), 1u);

    r.cpu().a[0] = window;
    r.cpu().a[1] = 0;
    r.cpu().a[2] = 0xFFFFFFFF;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetWindowTitles), ExitReason::Halt);
    CHECK_EQ(r.get32(window + wd_Title), 0u);
    CHECK_EQ(screen_pixel(r, screen, 69, 63), 0u);

    r.cpu().a[0] = window;
    r.cpu().a[1] = 0xFFFFFFFF;
    r.cpu().a[2] = 0xFFFFFFFF;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetWindowTitles), ExitReason::Halt);
    CHECK_EQ(r.get32(window + wd_Title), 0u);

    r.str(kWinTitle, "S");
    r.cpu().a[0] = window;
    r.cpu().a[1] = 0xFFFFFFFF;
    r.cpu().a[2] = kWinTitle;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetWindowTitles), ExitReason::Halt);
    CHECK_EQ(r.get32(screen + sc_Title), kWinTitle);
    CHECK(r.read_str(kWinTitle) == "S");
}

// A program may change its window's title while a clip region of its own is
// installed in the window's layer, as AWeb does while it draws a page: the
// region bounds what the program draws, not the title bar, which shows each
// new title. The region stays installed and still clips the program.
void set_window_titles_draws_past_a_program_clip_region() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.str(kWinTitle, "A");
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET | WFLG_SIMPLE_REFRESH,
                   kWinTitle, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(screen_pixel(r, screen, 69, 63), 0u);

    const u32 layer = r.get32(window + wd_WLayer);
    const u32 region = r.result(Base::Graphics, graphics_lvo::NewRegion);
    CHECK(region != 0);
    r.put16(kBuffer, r.get8(window + wd_BorderLeft));
    r.put16(kBuffer + 2, r.get8(window + wd_BorderTop));
    r.put16(kBuffer + 4, 199 - r.get8(window + wd_BorderRight));
    r.put16(kBuffer + 6, 99 - r.get8(window + wd_BorderBottom));
    r.cpu().a[0] = region;
    r.cpu().a[1] = kBuffer;
    CHECK(r.result(Base::Graphics, graphics_lvo::OrRectRegion) != 0);
    r.put32(layer + ly_ClipRegion, region);

    const auto set_title = [&](const char* title) {
        r.str(kWinTitle, title);
        r.cpu().a[0] = window;
        r.cpu().a[1] = kWinTitle;
        r.cpu().a[2] = 0xFFFFFFFF;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetWindowTitles), ExitReason::Halt);
    };
    set_title("B");
    CHECK_EQ(screen_pixel(r, screen, 69, 63), 1u);
    set_title("A");
    CHECK_EQ(screen_pixel(r, screen, 69, 63), 0u);
    CHECK_EQ(r.get32(layer + ly_ClipRegion), region);

    const u32 rp = r.get32(window + wd_RPort);
    const u32 bar = window_pixel(r, window, 100, 5);
    r.graphics.set_pens(rp, 3, 0, JAM1);
    r.graphics.rect_fill(rp, 0, 0, 199, 99);
    CHECK_EQ(window_pixel(r, window, 100, 5), bar);
    CHECK_EQ(window_pixel(r, window, 100, 50), 3u);

    r.put32(layer + ly_ClipRegion, 0);
    r.cpu().a[0] = region;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::DisposeRegion), ExitReason::Halt);
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
}

// A program may keep the title it read from wd_Title, show another and put
// the first back, as HDToolBox does around its partitioning page: the first
// string must still be there.
void a_saved_window_title_can_be_put_back() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.str(kWinTitle, "Main");
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET, kWinTitle, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 saved = r.get32(window + wd_Title);

    const u32 other = kWinTitle + 0x40;
    r.str(other, "Partitioning");
    r.cpu().a[0] = window;
    r.cpu().a[1] = other;
    r.cpu().a[2] = 0xFFFFFFFF;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetWindowTitles), ExitReason::Halt);

    r.cpu().a[0] = window;
    r.cpu().a[1] = saved;
    r.cpu().a[2] = 0xFFFFFFFF;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetWindowTitles), ExitReason::Halt);
    CHECK_EQ(r.get32(window + wd_Title), saved);
    CHECK(r.read_str(saved) == "Main");

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    // The program's strings are its own and stay untouched.
    CHECK(r.read_str(kWinTitle) == "Main");
}

void window_refresh_reaches_the_sink() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.refreshes.clear();
    r.refreshed_screens.clear();
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK(refreshed(r, screen, 50, 60, 249, 159));
    u32 whole = 0;
    for (usize i = 0; i < r.refreshes.size(); ++i) {
        const Rect& d = r.refreshes[i];
        if (r.refreshed_screens[i] == screen && d.x0 == 50 && d.y0 == 60 && d.x1 == 249 &&
            d.y1 == 159) {
            ++whole;
        }
    }
    CHECK_EQ(whole, 1u);
}

void open_window_reads_32_bit_flags() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    const u32 flags = 0x0000100E;
    put_new_window(r, kNewWindow, 50, 60, 200, 100, flags, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    // WFLG_ACTIVATE made it the active window, which Intuition marks.
    CHECK_EQ(r.get32(window + wd_Flags), flags | WFLG_WINDOWACTIVE | WFLG_VISITOR);
    // The close gadget's groove and glyph, and the depth gadget's.
    CHECK_EQ(screen_pixel(r, screen, 66, 67), 2u);
    CHECK_EQ(screen_pixel(r, screen, 60, 67), 2u);
    CHECK_EQ(screen_pixel(r, screen, 235, 67), 2u);
    CHECK_EQ(screen_pixel(r, screen, 241, 66), 2u);

    put_new_window(r, kNewWindow, 300, 60, 100, 50, WFLG_BORDERLESS, 0, 0, 0);
    const u32 borderless = open_win(r, kNewWindow);
    CHECK(borderless != 0);
    CHECK_EQ(r.get32(borderless + wd_Flags), WFLG_BORDERLESS | WFLG_VISITOR);
    CHECK_EQ(r.get8(borderless + wd_BorderTop), 1u);

    const u32 tags = r.tags(kTagList, {{WA_Left, 10}, {WA_Top, 20}, {WA_Width, 100},
                                       {WA_Height, 60}, {WA_Flags, flags}, {TAG_DONE, 0}});
    const u32 tagged = open_win_tags(r, 0, tags);
    CHECK(tagged != 0);
    CHECK_EQ(r.get32(tagged + wd_Flags), flags | WFLG_WINDOWACTIVE | WFLG_VISITOR);
    CHECK_EQ(screen_pixel(r, screen, 20, 27), 2u);
    CHECK_EQ(screen_pixel(r, screen, 11, 21), 3u);
}

void window_open_is_true_until_closed() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK(r.intuition.window_open(window));
    CHECK(!r.intuition.window_open(0));
    CHECK(!r.intuition.window_open(0x123456));

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK(!r.intuition.window_open(window));
}

void close_screen_with_open_windows_returns_false_and_keeps_both() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 0u);
    CHECK_EQ(r.intuition.front_screen(), screen);
    CHECK(r.intuition.window_open(window));
    CHECK_EQ(r.get32(screen + sc_FirstWindow), window);
}

void close_screen_after_windows_returns_true() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
    CHECK_EQ(r.intuition.front_screen(), 0u);
    CHECK_EQ(r.display.front_screen, 0u);
}

void close_screen_zero_and_unknown_return_false() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 0u);
    r.cpu().a[0] = 0x123456;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 0u);
    CHECK(!r.intuition.close_screen(0));
    CHECK(!r.intuition.close_screen(0x123456));
    CHECK_EQ(r.intuition.front_screen(), screen);
}

void guest_cannot_redirect_frees_on_close_screen() {
    GfxRig r;
    const u32 before = heap_capacity(r);
    r.str(kTitle, "ABCDEFG");
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, kTitle);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    const u32 victim = r.exec.raw_alloc(256, MEMF_PUBLIC);
    CHECK(victim != 0);
    for (u32 i = 0; i < 256; ++i) {
        r.put8(victim + i, 0xA5);
    }
    r.put32(screen + sc_BitMap + bm_Planes, victim);
    r.put32(screen + sc_ViewPort + vp_ColorMap, victim);
    const u32 title = r.get32(screen + sc_Title);
    CHECK(title != 0);
    u32 length = 0;
    while (r.get8(title + length) != 0) {
        ++length;
    }
    CHECK_EQ(length, 7u);
    r.put8(title + length, 'X');

    CHECK(r.intuition.close_screen(screen));
    for (u32 i = 0; i < 256; ++i) {
        CHECK_EQ(r.get8(victim + i), 0xA5u);
    }
    for (u32 i = 0; i < 50; ++i) {
        const u32 at = r.exec.raw_alloc(256, MEMF_PUBLIC);
        CHECK(at != 0);
        CHECK(!(at >= victim && at < victim + 256));
        r.exec.raw_free(at, 256);
    }
    r.exec.raw_free(victim, 256);
    CHECK_EQ(heap_capacity(r), before);
}

void guest_cannot_redirect_frees_on_close_window() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 before = heap_capacity(r);

    r.str(kWinTitle, "ABCDEFG");
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, kWinTitle, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 victim = r.exec.raw_alloc(256, MEMF_PUBLIC);
    CHECK(victim != 0);
    for (u32 i = 0; i < 256; ++i) {
        r.put8(victim + i, 0xA5);
    }
    r.put32(window + wd_RPort, victim);
    r.put32(window + wd_WLayer, victim);
    const u32 title = r.get32(window + wd_Title);
    CHECK(title != 0);
    u32 length = 0;
    while (r.get8(title + length) != 0) {
        ++length;
    }
    CHECK_EQ(length, 7u);
    r.put8(title + length, 'X');

    r.intuition.close_window(window);
    for (u32 i = 0; i < 256; ++i) {
        CHECK_EQ(r.get8(victim + i), 0xA5u);
    }
    for (u32 i = 0; i < 50; ++i) {
        const u32 at = r.exec.raw_alloc(256, MEMF_PUBLIC);
        CHECK(at != 0);
        CHECK(!(at >= victim && at < victim + 256));
        r.exec.raw_free(at, 256);
    }
    r.exec.raw_free(victim, 256);
    CHECK_EQ(heap_capacity(r), before);
}

void window_layer_is_the_outer_rectangle() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 layer = r.get32(window + wd_WLayer);
    CHECK_EQ(r.get16(layer + ly_MinX), 10u);
    CHECK_EQ(r.get16(layer + ly_MinY), 20u);
    CHECK_EQ(r.get16(layer + ly_MaxX), 109u);
    CHECK_EQ(r.get16(layer + ly_MaxY), 79u);

    const u32 rp = r.get32(window + wd_RPort);
    CHECK_EQ(r.get8(rp + rp_FgPen), 1u);
    CHECK_EQ(r.get8(rp + rp_BgPen), 0u);
    CHECK_EQ(r.get8(rp + rp_DrawMode), JAM2);
    CHECK_EQ(r.get16(rp + rp_cp_x), 0u);
    CHECK_EQ(r.get16(rp + rp_cp_y), 6u);
}

void window_rastport_origin_is_the_window_corner() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);

    r.cpu().a[1] = rp;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = 0;
    r.cpu().d[3] = 0;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);
    CHECK_EQ(screen_pixel(r, screen, 10, 20), 3u);
    CHECK_EQ(screen_pixel(r, screen, 11, 20), 2u);
}

void window_text_below_the_border() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    const i32 border_left = static_cast<i32>(r.get8(window + wd_BorderLeft));
    const i32 border_top = static_cast<i32>(r.get8(window + wd_BorderTop));

    r.str(kWinTitle, "A");
    r.cpu().a[1] = rp;
    r.cpu().d[0] = static_cast<u32>(border_left);
    r.cpu().d[1] = static_cast<u32>(border_top + 6);
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::Move), ExitReason::Halt);
    r.cpu().a[1] = rp;
    r.cpu().a[0] = kWinTitle;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::Text), ExitReason::Halt);

    CHECK_EQ(screen_pixel(r, screen, 10 + border_left + 2, 20 + border_top), 1u);
    CHECK_EQ(screen_pixel(r, screen, 10 + border_left, 20 + border_top), 0u);
}

void window_drawing_is_clipped_to_the_window() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);

    const std::vector<u8> before = screen_planes(r, screen);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = static_cast<u32>(-50);
    r.cpu().d[1] = static_cast<u32>(-50);
    r.cpu().d[2] = 500;
    r.cpu().d[3] = 500;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);

    const std::vector<u8> after = screen_planes(r, screen);
    CHECK(changed_only_inside(before, after, 80, 400, 10, 20, 109, 79));
    CHECK_EQ(screen_pixel(r, screen, 10, 20), 3u);
    CHECK_EQ(screen_pixel(r, screen, 9, 20), 0u);
    CHECK_EQ(screen_pixel(r, screen, 110, 20), 0u);
}

using i16 = __INT16_TYPE__;

u32 avail_mem(GfxRig& r) {
    r.cpu().d[1] = 0;
    return r.result(Base::Exec, exec_lvo::AvailMem);
}

void window_without_idcmp_has_no_userport() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_IDCMPFlags), 0u);
    CHECK_EQ(r.get32(window + wd_UserPort), 0u);
}

void window_with_idcmp_gets_a_userport_and_flags() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 flags = IDCMP_CLOSEWINDOW | IDCMP_MOUSEBUTTONS | IDCMP_ACTIVEWINDOW;
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, flags);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_IDCMPFlags), flags);
    const u32 port = r.get32(window + wd_UserPort);
    CHECK(port != 0);
    CHECK_EQ(r.get8(port + LN_TYPE), static_cast<u32>(NT_MSGPORT));
    CHECK_EQ(r.get8(port + mp_Flags), static_cast<u32>(PA_SIGNAL));
    CHECK_EQ(r.exec.get_message(port), 0u);
}

void wa_idcmp_tag_overrides_newwindow_flags() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_CLOSEWINDOW);
    const u32 override_flags = IDCMP_MOUSEBUTTONS | IDCMP_ACTIVEWINDOW;
    const u32 tags = r.tags(kTagList, {{WA_IDCMP, override_flags}, {TAG_DONE, 0}});
    const u32 window = open_win_tags(r, kNewWindow, tags);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_IDCMPFlags), override_flags);
    CHECK(r.get32(window + wd_UserPort) != 0);

    const u32 zero_tags = r.tags(kTagList, {{WA_IDCMP, 0}, {TAG_DONE, 0}});
    const u32 plain = open_win_tags(r, kNewWindow, zero_tags);
    CHECK(plain != 0);
    CHECK_EQ(r.get32(plain + wd_IDCMPFlags), 0u);
    CHECK_EQ(r.get32(plain + wd_UserPort), 0u);
}

void modify_idcmp_creates_and_deletes_the_port() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_UserPort), 0u);

    r.cpu().a[0] = window;
    r.cpu().d[0] = IDCMP_CLOSEWINDOW;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);
    CHECK_EQ(r.get32(window + wd_IDCMPFlags), IDCMP_CLOSEWINDOW);
    const u32 port = r.get32(window + wd_UserPort);
    CHECK(port != 0);

    r.cpu().a[0] = window;
    r.cpu().d[0] = IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);
    CHECK_EQ(r.get32(window + wd_IDCMPFlags), IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE);
    CHECK_EQ(r.get32(window + wd_UserPort), port);

    r.cpu().a[0] = window;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);
    CHECK_EQ(r.get32(window + wd_IDCMPFlags), 0u);
    CHECK_EQ(r.get32(window + wd_UserPort), 0u);
}

void modify_idcmp_zero_flushes_queued_messages() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 before = avail_mem(r);

    r.cpu().a[0] = window;
    r.cpu().d[0] = IDCMP_MOUSEBUTTONS;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);
    const u32 port = r.get32(window + wd_UserPort);
    CHECK(port != 0);

    r.intuition.pointer_event(80, 90, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(80, 90, 0, 0, kMouseLeft, false);
    const u32 head = r.get32(port + mp_MsgList + LH_HEAD);
    CHECK(r.get32(head + LN_SUCC) != 0);
    CHECK(avail_mem(r) < before);

    r.cpu().a[0] = window;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);
    CHECK_EQ(r.get32(window + wd_UserPort), 0u);
    CHECK_EQ(avail_mem(r), before);
}

void close_window_frees_queued_messages_and_the_port_and_balances_memory() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 before = avail_mem(r);

    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS | IDCMP_ACTIVEWINDOW);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    r.intuition.pointer_event(80, 90, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(80, 90, 0, 0, kMouseLeft, false);
    r.intuition.pointer_event(80, 90, kMouseRight, kMouseRight, 0, false);
    CHECK(avail_mem(r) < before);

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK_EQ(avail_mem(r), before);
}

void reply_msg_frees_the_intuimessage_and_ignores_forged_addresses() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);
    const u32 before = avail_mem(r);

    r.intuition.pointer_event(60, 70, kMouseLeft, kMouseLeft, 0, false);
    CHECK(avail_mem(r) < before);
    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    const u32 reply_port = r.get32(msg + mn_ReplyPort);
    CHECK(reply_port != 0);
    CHECK_EQ(r.get16(msg + mn_Length), IntuiMessage_SIZEOF);
    reply_msg(r, msg);
    CHECK_EQ(avail_mem(r), before);

    const u32 forged = r.exec.raw_alloc(IntuiMessage_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(forged != 0);
    r.put32(forged + mn_ReplyPort, reply_port);
    r.put32(forged + im_Class, 0xDEADBEEF);
    const u32 with_forged = avail_mem(r);
    reply_msg(r, forged);
    CHECK_EQ(avail_mem(r), with_forged);
    CHECK_EQ(r.get32(forged + im_Class), 0xDEADBEEFu);
    r.exec.raw_free(forged, IntuiMessage_SIZEOF);
    CHECK_EQ(avail_mem(r), before);
}

void mouse_button_goes_to_the_window_under_the_pointer_with_relative_coordinates() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 back = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 100, 80, 100, 60, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 front = open_win(r, kNewWindow);
    CHECK(back != 0 && front != 0);
    const u32 back_port = r.get32(back + wd_UserPort);
    const u32 front_port = r.get32(front + wd_UserPort);

    r.intuition.pointer_event(125, 115, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(125, 115, 0, 0, kMouseLeft, false);
    r.intuition.pointer_event(125, 115, kMouseRight, kMouseRight, 0, false);
    r.intuition.pointer_event(125, 115, 0, 0, kMouseRight, false);
    r.intuition.pointer_event(125, 115, kMouseMiddle, kMouseMiddle, 0, false);
    r.intuition.pointer_event(125, 115, 0, 0, kMouseMiddle, false);
    CHECK_EQ(get_msg(r, back_port), 0u);

    const u32 codes[6] = {SELECTDOWN, SELECTUP, MENUDOWN, MENUUP, MIDDLEDOWN, MIDDLEUP};
    for (u32 expected : codes) {
        const u32 msg = get_msg(r, front_port);
        CHECK(msg != 0);
        CHECK_EQ(r.get32(msg + im_Class), IDCMP_MOUSEBUTTONS);
        CHECK_EQ(r.get16(msg + im_Code), expected);
        CHECK_EQ(r.get16(msg + im_Qualifier), 0u);
        CHECK_EQ(r.get32(msg + im_IAddress), 0u);
        CHECK_EQ(r.get16(msg + im_MouseX), 25u);
        CHECK_EQ(r.get16(msg + im_MouseY), 35u);
        CHECK_EQ(r.get32(msg + im_IDCMPWindow), front);
        reply_msg(r, msg);
    }
    CHECK_EQ(get_msg(r, front_port), 0u);
}

void mouse_button_ignored_without_idcmp_flag() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_CLOSEWINDOW);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    r.intuition.pointer_event(80, 90, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(80, 90, 0, 0, kMouseLeft, false);
    r.intuition.pointer_event(80, 90, kMouseRight, kMouseRight, 0, false);
    CHECK_EQ(get_msg(r, port), 0u);
}

void left_press_activates_the_window_and_posts_active_and_inactive() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 20, 30, 100, 80, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW);
    const u32 w1 = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 200, 30, 100, 80, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW);
    const u32 w2 = open_win(r, kNewWindow);
    CHECK(w1 != 0 && w2 != 0);
    CHECK_EQ(r.intuition.active_window(), 0u);

    r.intuition.pointer_event(40, 50, kMouseLeft, kMouseLeft, 0, false);
    CHECK_EQ(r.intuition.active_window(), w1);
    const u32 m1 = get_msg(r, r.get32(w1 + wd_UserPort));
    CHECK(m1 != 0);
    CHECK_EQ(r.get32(m1 + im_Class), IDCMP_ACTIVEWINDOW);
    CHECK_EQ(r.get32(m1 + im_IDCMPWindow), w1);
    reply_msg(r, m1);
    CHECK_EQ(get_msg(r, r.get32(w2 + wd_UserPort)), 0u);

    r.intuition.pointer_event(45, 55, kMouseLeft, kMouseLeft, 0, false);
    CHECK_EQ(get_msg(r, r.get32(w1 + wd_UserPort)), 0u);

    r.intuition.pointer_event(220, 50, kMouseLeft, kMouseLeft, 0, false);
    CHECK_EQ(r.intuition.active_window(), w2);
    const u32 inactive = get_msg(r, r.get32(w1 + wd_UserPort));
    CHECK(inactive != 0);
    CHECK_EQ(r.get32(inactive + im_Class), IDCMP_INACTIVEWINDOW);
    CHECK_EQ(r.get32(inactive + im_IDCMPWindow), w1);
    reply_msg(r, inactive);
    const u32 active = get_msg(r, r.get32(w2 + wd_UserPort));
    CHECK(active != 0);
    CHECK_EQ(r.get32(active + im_Class), IDCMP_ACTIVEWINDOW);
    CHECK_EQ(r.get32(active + im_IDCMPWindow), w2);
    reply_msg(r, active);

    r.intuition.close_window(w2);
    CHECK_EQ(r.intuition.active_window(), 0u);
}

void move_goes_to_the_active_window_only_with_reportmouse() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 100, 80, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEMOVE);
    const u32 quiet = open_win(r, kNewWindow);
    CHECK(quiet != 0);
    r.intuition.pointer_event(70, 80, 0, 0, 0, true);
    CHECK_EQ(get_msg(r, r.get32(quiet + wd_UserPort)), 0u);

    put_new_window(r, kNewWindow, 50, 60, 100, 80, WFLG_ACTIVATE | WFLG_REPORTMOUSE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEMOVE);
    const u32 reporting = open_win(r, kNewWindow);
    CHECK(reporting != 0);
    r.intuition.pointer_event(40, 55, 0, 0, 0, true);
    const u32 msg = get_msg(r, r.get32(reporting + wd_UserPort));
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MOUSEMOVE);
    CHECK_EQ(r.get16(msg + im_Code), 0u);
    CHECK_EQ(static_cast<i16>(r.get16(msg + im_MouseX)), -10);
    CHECK_EQ(static_cast<i16>(r.get16(msg + im_MouseY)), -5);
    CHECK_EQ(r.get32(msg + im_IDCMPWindow), reporting);
    reply_msg(r, msg);
}

i32 set_mouse_queue(GfxRig& r, u32 window, u32 length) {
    r.cpu().a[0] = window;
    r.cpu().d[0] = length;
    return static_cast<i32>(r.result(Base::Intuition, intuition_lvo::SetMouseQueue));
}

// At most the queue's worth of mouse moves wait for their reply; the rest
// are dropped until one is replied to.
void mouse_moves_wait_for_replies() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 60, 100, 80, WFLG_ACTIVATE | WFLG_REPORTMOUSE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEMOVE);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    for (u32 i = 0; i < 7; ++i) {
        r.intuition.pointer_event(60 + i, 70, 0, 0, 0, true);
    }
    std::vector<u32> held;
    for (u32 i = 0; i < 5; ++i) {
        const u32 msg = get_msg(r, port);
        CHECK(msg != 0);
        held.push_back(msg);
    }
    CHECK_EQ(get_msg(r, port), 0u);

    // One replied to makes room for one more.
    reply_msg(r, held.back());
    held.pop_back();
    r.intuition.pointer_event(80, 70, 0, 0, 0, true);
    const u32 more = get_msg(r, port);
    CHECK(more != 0);
    CHECK_EQ(get_msg(r, port), 0u);
    held.push_back(more);
    for (const u32 msg : held) {
        reply_msg(r, msg);
    }

    CHECK_EQ(set_mouse_queue(r, window, 2), 5);
    for (u32 i = 0; i < 4; ++i) {
        r.intuition.pointer_event(90 + i, 70, 0, 0, 0, true);
    }
    held.clear();
    for (u32 i = 0; i < 2; ++i) {
        const u32 msg = get_msg(r, port);
        CHECK(msg != 0);
        held.push_back(msg);
    }
    CHECK_EQ(get_msg(r, port), 0u);
    for (const u32 msg : held) {
        reply_msg(r, msg);
    }

    // The length is a signed word: 0x10005 stores 5, 0xFFFF stores -1.
    CHECK_EQ(set_mouse_queue(r, window, 0x10005), 2);
    CHECK_EQ(set_mouse_queue(r, window, 0xFFFF), 5);
    CHECK_EQ(set_mouse_queue(r, window, 5), static_cast<i32>(0xFFFFFFFF));
    CHECK_EQ(set_mouse_queue(r, 0x1234, 5), static_cast<i32>(0xFFFFFFFF));

    // WA_MouseQueue gives a new window its own length.
    const u32 tags = r.tags(kTagList, {{WA_MouseQueue, 1}, {TAG_DONE, 0}});
    const u32 tagged = open_win_tags(r, kNewWindow, tags);
    CHECK(tagged != 0);
    CHECK_EQ(set_mouse_queue(r, tagged, 5), 1);
    r.intuition.close_window(tagged);
    r.intuition.close_window(window);
}

void report_mouse_turns_move_reports_on_and_off() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 60, 100, 80, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEMOVE);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    r.intuition.report_mouse(window, true);
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_REPORTMOUSE, WFLG_REPORTMOUSE);
    r.intuition.pointer_event(70, 80, 0, 0, 0, true);
    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MOUSEMOVE);
    reply_msg(r, msg);

    r.intuition.report_mouse(window, false);
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_REPORTMOUSE, 0u);
    r.intuition.pointer_event(72, 82, 0, 0, 0, true);
    CHECK_EQ(get_msg(r, port), 0u);
}

void drag_images_are_drawn_above_the_windows_until_cleared() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 100, 80, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const std::vector<u8> before = screen_planes(r, screen);
    const u32 inside = screen_pixel(r, screen, 80, 100);
    const u32 own = window_pixel(r, window, 71 - 50, 92 - 60);
    const u32 outside = screen_pixel(r, screen, 300, 300);
    const u32 solid = put_image(r, kData + 0x1080, 1, 2, 6, 4, 0, 0, 0, 3);
    const u32 other = put_image(r, kData + 0x10C0, 0, 0, 6, 4, 0, 0, 0, 1);

    // Over the window, its corner at x, y plus the image's own offsets.
    r.intuition.set_drag_images(screen, {{solid, 70, 90}});
    CHECK_EQ(screen_pixel(r, screen, 71, 92), 3u);
    CHECK_EQ(screen_pixel(r, screen, 76, 95), 3u);
    CHECK_EQ(screen_pixel(r, screen, 77, 95), inside);
    CHECK_EQ(screen_pixel(r, screen, 70, 92), inside);
    // The window's own bitmap is not drawn into.
    CHECK_EQ(window_pixel(r, window, 71 - 50, 92 - 60), own);

    // Moving it puts back what was under the old place.
    r.intuition.set_drag_images(screen, {{solid, 299, 298}});
    CHECK_EQ(screen_pixel(r, screen, 71, 92), inside);
    CHECK_EQ(screen_pixel(r, screen, 300, 300), 3u);

    // Several at once, a later one over an earlier one.
    r.intuition.set_drag_images(screen, {{solid, 299, 298}, {other, 303, 301}, {solid, 69, 88}});
    CHECK_EQ(screen_pixel(r, screen, 300, 300), 3u);
    CHECK_EQ(screen_pixel(r, screen, 304, 302), 1u);
    CHECK_EQ(screen_pixel(r, screen, 308, 304), 1u);
    CHECK_EQ(screen_pixel(r, screen, 71, 92), 3u);
    CHECK_EQ(window_pixel(r, window, 71 - 50, 92 - 60), own);

    // Each call replaces the whole set.
    r.intuition.set_drag_images(screen, {{other, 303, 301}});
    CHECK_EQ(screen_pixel(r, screen, 300, 300), outside);
    CHECK_EQ(screen_pixel(r, screen, 304, 302), 1u);
    CHECK_EQ(screen_pixel(r, screen, 71, 92), inside);

    // An empty set takes the images away, as clear_drag_images does.
    r.intuition.set_drag_images(screen, {});
    CHECK(screen_planes(r, screen) == before);
    r.intuition.set_drag_images(screen, {{solid, 70, 90}, {other, 303, 301}});
    CHECK(screen_planes(r, screen) != before);
    r.intuition.clear_drag_images();
    CHECK(screen_planes(r, screen) == before);

    // An image chained to a dragged one goes and comes with it.
    const u32 far = put_image(r, kData + 0x1100, 20, 10, 2, 1, 0, 0, 0, 2);
    const u32 near = put_image(r, kData + 0x1140, 0, 0, 2, 1, 0, 0, 0, 1, far);
    r.intuition.set_drag_images(screen, {{near, 500, 300}});
    CHECK_EQ(screen_pixel(r, screen, 500, 300), 1u);
    CHECK_EQ(screen_pixel(r, screen, 521, 310), 2u);
    r.intuition.set_drag_images(screen, {{near, 400, 200}});
    CHECK_EQ(screen_pixel(r, screen, 421, 210), 2u);
    r.intuition.clear_drag_images();
    CHECK(screen_planes(r, screen) == before);
}

// True when a refresh since the list was cleared took in the pixel.
bool refresh_holds(GfxRig& r, i32 x, i32 y) {
    for (const Rect& d : r.refreshes) {
        if (x >= d.x0 && x <= d.x1 && y >= d.y0 && y <= d.y1) {
            return true;
        }
    }
    return false;
}

void drag_images_compose_only_the_places_they_leave_and_take() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 one = put_image(r, kData + 0x1080, 0, 0, 6, 4, 0, 0, 0, 3);
    const u32 two = put_image(r, kData + 0x10C0, 0, 0, 6, 4, 0, 0, 0, 1);

    r.refreshes.clear();
    r.intuition.set_drag_images(screen, {{one, 100, 100}, {two, 400, 300}});
    CHECK_EQ(r.refreshes.size(), 2u);
    CHECK(refreshed(r, screen, 100, 100, 105, 103));
    CHECK(refreshed(r, screen, 400, 300, 405, 303));

    // An image moved a little is composed with the place it left in one
    // go; one moved far, where it was and where it is.
    r.refreshes.clear();
    r.intuition.set_drag_images(screen, {{one, 102, 101}, {two, 200, 50}});
    CHECK_EQ(r.refreshes.size(), 3u);
    CHECK(refreshed(r, screen, 100, 100, 107, 104));
    CHECK(refreshed(r, screen, 400, 300, 405, 303));
    CHECK(refreshed(r, screen, 200, 50, 205, 53));
    CHECK(!refresh_holds(r, 300, 200));

    r.refreshes.clear();
    r.intuition.clear_drag_images();
    CHECK_EQ(r.refreshes.size(), 2u);
    CHECK(refreshed(r, screen, 102, 101, 107, 104));
    CHECK(refreshed(r, screen, 200, 50, 205, 53));

    // Nothing is left to compose.
    r.refreshes.clear();
    r.intuition.clear_drag_images();
    CHECK_EQ(r.refreshes.size(), 0u);
}

// The pen at x, y of a screen 640 pixels wide in what screen_planes read of
// its two planes.
u32 planes_pen(const std::vector<u8>& planes, i32 x, i32 y) {
    const usize bytes = planes.size() / 2;
    const usize at = static_cast<usize>(y) * 80 + (static_cast<usize>(x) >> 3);
    const u8 bit = static_cast<u8>(0x80u >> (x & 7));
    return ((planes[at] & bit) != 0 ? 1u : 0u) | ((planes[bytes + at] & bit) != 0 ? 2u : 0u);
}

// The outline of a drag box: two rings of dashes four pixels long in
// SHADOWPEN (1) and SHINEPEN (2), which a row takes from the screen's
// columns and a column from its rows, the inner ring light where the outer
// one is dark.
void a_drag_box_is_two_rings_of_dashes_above_the_windows() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 100, 80, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const std::vector<u8> before = screen_planes(r, screen);
    const u32 own = window_pixel(r, window, 80 - 50, 100 - 60);

    const Rect box{80, 100, 300, 250};
    r.intuition.set_drag_box(screen, box);
    const std::vector<u8> shown = screen_planes(r, screen);
    CHECK_EQ(planes_pen(shown, 80, 100), 1u);
    CHECK_EQ(planes_pen(shown, 83, 100), 1u);
    CHECK_EQ(planes_pen(shown, 84, 100), 2u);
    CHECK_EQ(planes_pen(shown, 87, 100), 2u);
    CHECK_EQ(planes_pen(shown, 88, 100), 1u);
    CHECK_EQ(planes_pen(shown, 300, 250), 2u);
    CHECK_EQ(planes_pen(shown, 80, 104), 1u);
    CHECK_EQ(planes_pen(shown, 80, 108), 2u);
    CHECK_EQ(planes_pen(shown, 300, 104), 1u);
    CHECK_EQ(planes_pen(shown, 81, 104), 2u);
    CHECK_EQ(planes_pen(shown, 88, 101), 2u);
    u32 unpaired = 0;
    for (i32 x = box.x0 + 1; x < box.x1; ++x) {
        unpaired += planes_pen(shown, x, box.y0) + planes_pen(shown, x, box.y0 + 1) != 3 ? 1 : 0;
        unpaired += planes_pen(shown, x, box.y1) + planes_pen(shown, x, box.y1 - 1) != 3 ? 1 : 0;
    }
    for (i32 y = box.y0 + 2; y < box.y1 - 1; ++y) {
        unpaired += planes_pen(shown, box.x0, y) + planes_pen(shown, box.x0 + 1, y) != 3 ? 1 : 0;
        unpaired += planes_pen(shown, box.x1, y) + planes_pen(shown, box.x1 - 1, y) != 3 ? 1 : 0;
    }
    CHECK_EQ(unpaired, 0u);

    // What the box holds and what lies outside it are as they were.
    u32 changed = 0;
    for (i32 y = 0; y < 400; ++y) {
        for (i32 x = 0; x < 640; ++x) {
            const bool in_box = x >= box.x0 && x <= box.x1 && y >= box.y0 && y <= box.y1;
            const bool held =
                x >= box.x0 + 2 && x <= box.x1 - 2 && y >= box.y0 + 2 && y <= box.y1 - 2;
            if ((!in_box || held) && planes_pen(shown, x, y) != planes_pen(before, x, y)) {
                ++changed;
            }
        }
    }
    CHECK_EQ(changed, 0u);
    // The window under its corner keeps its own bitmap.
    CHECK_EQ(window_pixel(r, window, 80 - 50, 100 - 60), own);

    r.intuition.clear_drag_box();
    CHECK(screen_planes(r, screen) == before);
}

void a_drag_box_composes_only_the_edges_that_change() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    // Each edge with its two rings, never what the box holds.
    r.refreshes.clear();
    r.intuition.set_drag_box(screen, Rect{100, 100, 200, 180});
    CHECK_EQ(r.refreshes.size(), 4u);
    CHECK(refreshed(r, screen, 100, 100, 200, 101));
    CHECK(refreshed(r, screen, 100, 179, 200, 180));
    CHECK(refreshed(r, screen, 100, 101, 101, 179));
    CHECK(refreshed(r, screen, 199, 101, 200, 179));
    CHECK(!refresh_holds(r, 150, 140));

    // Dragged out from its top-left corner: the top and left edges only
    // grow, the bottom and right ones go and come.
    r.refreshes.clear();
    r.intuition.set_drag_box(screen, Rect{100, 100, 230, 200});
    CHECK_EQ(r.refreshes.size(), 6u);
    CHECK(refreshed(r, screen, 200, 100, 230, 101));
    CHECK(refreshed(r, screen, 100, 179, 101, 199));
    CHECK(refreshed(r, screen, 100, 179, 200, 180));
    CHECK(refreshed(r, screen, 100, 199, 230, 200));
    CHECK(refreshed(r, screen, 199, 101, 200, 179));
    CHECK(refreshed(r, screen, 229, 101, 230, 199));
    CHECK(!refresh_holds(r, 150, 140));
    CHECK(!refresh_holds(r, 150, 100));

    // The same box again composes nothing.
    r.refreshes.clear();
    r.intuition.set_drag_box(screen, Rect{100, 100, 230, 200});
    CHECK_EQ(r.refreshes.size(), 0u);

    r.intuition.clear_drag_box();
    CHECK_EQ(r.refreshes.size(), 4u);
    CHECK(!refresh_holds(r, 150, 140));
    r.refreshes.clear();
    r.intuition.clear_drag_box();
    CHECK_EQ(r.refreshes.size(), 0u);
}

// However a box got to its place, it looks as one set there afresh, and
// taking it away leaves the screen as it was: boxes that grow, shrink and
// move, are one, two and three pixels thin, and lie along the screen's
// edges.
void a_moved_drag_box_looks_as_one_set_afresh() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 100, 80, WFLG_ACTIVATE, 0, 0, 0);
    CHECK(open_win(r, kNewWindow) != 0);
    const std::vector<u8> before = screen_planes(r, screen);
    const Rect boxes[] = {
        {100, 100, 200, 180}, {100, 100, 230, 200}, {100, 100, 150, 120}, {100, 100, 100, 120},
        {100, 100, 100, 100}, {100, 100, 160, 100}, {100, 100, 101, 160}, {100, 100, 160, 102},
        {100, 100, 103, 103}, {60, 40, 100, 100},   {61, 40, 100, 101},   {0, 0, 639, 399},
        {0, 0, 0, 399},       {0, 0, 639, 0},       {639, 0, 639, 399},   {0, 399, 639, 399},
        {638, 398, 639, 399}, {300, 200, 340, 230}, {296, 196, 344, 234}, {300, 200, 340, 230},
    };
    for (const Rect& box : boxes) {
        r.intuition.set_drag_box(screen, box);
        const std::vector<u8> moved = screen_planes(r, screen);
        CHECK(moved != before);
        r.intuition.clear_drag_box();
        CHECK(screen_planes(r, screen) == before);
        r.intuition.set_drag_box(screen, box);
        CHECK(screen_planes(r, screen) == moved);
    }
    r.intuition.clear_drag_box();
    CHECK(screen_planes(r, screen) == before);
}

void a_thin_drag_box_and_one_along_the_screen_edges_show() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const std::vector<u8> before = screen_planes(r, screen);

    // Round the whole screen.
    r.intuition.set_drag_box(screen, Rect{0, 0, 639, 399});
    std::vector<u8> shown = screen_planes(r, screen);
    CHECK_EQ(planes_pen(shown, 0, 0), 1u);
    CHECK_EQ(planes_pen(shown, 639, 0), 2u);
    CHECK_EQ(planes_pen(shown, 0, 399), 1u);
    CHECK_EQ(planes_pen(shown, 639, 399), 2u);
    CHECK_EQ(planes_pen(shown, 1, 1), 2u);
    CHECK_EQ(planes_pen(shown, 639, 200), 1u);
    CHECK_EQ(planes_pen(shown, 638, 200), 2u);
    CHECK_EQ(planes_pen(shown, 320, 399), 1u);
    CHECK_EQ(planes_pen(shown, 320, 398), 2u);
    CHECK_EQ(planes_pen(shown, 320, 200), planes_pen(before, 320, 200));

    // One pixel wide: the outer ring alone, dashed down the column.
    r.intuition.set_drag_box(screen, Rect{10, 200, 10, 260});
    shown = screen_planes(r, screen);
    CHECK_EQ(planes_pen(shown, 10, 200), 1u);
    CHECK_EQ(planes_pen(shown, 10, 204), 2u);
    CHECK_EQ(planes_pen(shown, 10, 208), 1u);
    CHECK_EQ(planes_pen(shown, 10, 260), 1u);
    CHECK_EQ(planes_pen(shown, 9, 230), planes_pen(before, 9, 230));
    CHECK_EQ(planes_pen(shown, 11, 230), planes_pen(before, 11, 230));
    CHECK_EQ(planes_pen(shown, 0, 0), planes_pen(before, 0, 0));

    // One pixel high: dashed along the row.
    r.intuition.set_drag_box(screen, Rect{10, 300, 90, 300});
    shown = screen_planes(r, screen);
    CHECK_EQ(planes_pen(shown, 16, 300), 1u);
    CHECK_EQ(planes_pen(shown, 20, 300), 2u);
    CHECK_EQ(planes_pen(shown, 90, 300), 1u);
    CHECK_EQ(planes_pen(shown, 16, 299), planes_pen(before, 16, 299));
    CHECK_EQ(planes_pen(shown, 16, 301), planes_pen(before, 16, 301));
    CHECK_EQ(planes_pen(shown, 10, 230), planes_pen(before, 10, 230));

    r.intuition.clear_drag_box();
    CHECK(screen_planes(r, screen) == before);
}

void window_redraws_stay_under_the_drag_box_and_images() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 100, 80, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 solid = put_image(r, kData + 0x1080, 0, 0, 6, 4, 0, 0, 0, 2);

    r.intuition.set_drag_box(screen, Rect{64, 70, 140, 130});
    r.intuition.set_drag_images(screen, {{solid, 70, 90}});
    // The window draws under both.
    fill_rastport(r, r.get32(window + wd_RPort), 3, 5, 5, 95, 75);
    CHECK_EQ(window_pixel(r, window, 64 - 50, 70 - 60), 3u);
    CHECK_EQ(window_pixel(r, window, 72 - 50, 92 - 60), 3u);
    CHECK_EQ(screen_pixel(r, screen, 64, 70), 1u);
    CHECK_EQ(screen_pixel(r, screen, 68, 70), 2u);
    CHECK_EQ(screen_pixel(r, screen, 68, 71), 1u);
    CHECK_EQ(screen_pixel(r, screen, 72, 92), 2u);
    CHECK_EQ(screen_pixel(r, screen, 100, 100), 3u);

    // The images lie over the box.
    r.intuition.set_drag_images(screen, {{solid, 62, 69}});
    CHECK_EQ(screen_pixel(r, screen, 64, 70), 2u);
    CHECK_EQ(screen_pixel(r, screen, 72, 92), 3u);
    r.intuition.clear_drag_images();
    CHECK_EQ(screen_pixel(r, screen, 64, 70), 1u);

    r.intuition.clear_drag_box();
    CHECK_EQ(screen_pixel(r, screen, 64, 70), 3u);
    CHECK_EQ(screen_pixel(r, screen, 68, 71), 3u);
}

// On a screen of the modern look the dashes are in the pens of the window
// frames' dark and light edges, where physical_pen has them at its depth.
void a_drag_box_on_a_modern_screen_takes_the_frame_pens() {
    for (const u32 depth : {5u, 8u}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        put_new_window(r, kNewWindow, 50, 60, 100, 80, WFLG_ACTIVATE, 0, 0, 0);
        const u32 window = open_win(r, kNewWindow);
        CHECK(window != 0);
        const u32 dark = chrome::physical_pen(chrome::kFrameDark, depth);
        const u32 light = chrome::physical_pen(chrome::kFrameLight, depth);
        CHECK(dark != light);
        const i32 probes[][2] = {{80, 100}, {84, 100}, {84, 101}, {88, 101}, {80, 104},
                                 {300, 250}, {296, 249}, {200, 180}, {150, 100}, {153, 141}};
        u32 under[10]{};
        for (u32 i = 0; i < 10; ++i) {
            under[i] = screen_pixel(r, screen, probes[i][0], probes[i][1]);
        }
        const u32 own = window_pixel(r, window, 80 - 50, 100 - 60);

        r.intuition.set_drag_box(screen, Rect{80, 100, 300, 250});
        CHECK_EQ(screen_pixel(r, screen, 80, 100), dark);
        CHECK_EQ(screen_pixel(r, screen, 84, 100), light);
        CHECK_EQ(screen_pixel(r, screen, 84, 101), dark);
        CHECK_EQ(screen_pixel(r, screen, 88, 101), light);
        CHECK_EQ(screen_pixel(r, screen, 80, 104), dark);
        CHECK_EQ(screen_pixel(r, screen, 300, 250), light);
        CHECK_EQ(screen_pixel(r, screen, 296, 249), light);
        // Its dashes cross the window's shadow too.
        CHECK_EQ(screen_pixel(r, screen, 150, 100), light);
        CHECK_EQ(screen_pixel(r, screen, 200, 180), under[7]);
        CHECK_EQ(screen_pixel(r, screen, 153, 141), under[9]);
        CHECK_EQ(window_pixel(r, window, 80 - 50, 100 - 60), own);

        r.intuition.clear_drag_box();
        for (u32 i = 0; i < 10; ++i) {
            CHECK_EQ(screen_pixel(r, screen, probes[i][0], probes[i][1]), under[i]);
        }
    }
}

void close_gadget_posts_closewindow_on_release_over_the_box() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_CLOSEWINDOW);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);
    const Rect box = Intuition::close_box_rect(50, 60);

    r.intuition.pointer_event(box.x0 + 2, box.y0 + 2, kMouseLeft, kMouseLeft, 0, false);
    CHECK_EQ(get_msg(r, port), 0u);
    r.intuition.pointer_event(box.x1 - 1, box.y1 - 1, 0, 0, kMouseLeft, false);
    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_CLOSEWINDOW);
    CHECK_EQ(r.get16(msg + im_Code), 0u);
    CHECK_EQ(r.get32(msg + im_IDCMPWindow), window);
    reply_msg(r, msg);
}

void close_gadget_release_elsewhere_does_nothing() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_CLOSEWINDOW | IDCMP_MOUSEBUTTONS);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);
    const Rect box = Intuition::close_box_rect(50, 60);

    r.intuition.pointer_event(box.x0 + 1, box.y0 + 1, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(100, 100, 0, 0, kMouseLeft, false);
    CHECK_EQ(get_msg(r, port), 0u);
}

void close_gadget_without_idcmp_does_nothing() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);
    const Rect box = Intuition::close_box_rect(50, 60);

    r.intuition.pointer_event(box.x0 + 1, box.y0 + 1, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(box.x0 + 1, box.y0 + 1, 0, 0, kMouseLeft, false);
    CHECK_EQ(get_msg(r, port), 0u);
    CHECK(r.intuition.window_open(window));
}

void depth_gadget_toggles_front_and_back() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 20, 40, 120, 80, WFLG_DEPTHGADGET, 0, 0, 0);
    const u32 w1 = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 200, 40, 120, 80, WFLG_DEPTHGADGET, 0, 0, 0);
    const u32 w2 = open_win(r, kNewWindow);
    CHECK(w1 != 0 && w2 != 0);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), w2);
    CHECK_EQ(r.get32(w2 + wd_NextWindow), w1);

    const Rect d2 = Intuition::depth_box_rect(200, 40, 120);
    r.intuition.pointer_event(d2.x0 + 2, d2.y0 + 2, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(d2.x0 + 2, d2.y0 + 2, 0, 0, kMouseLeft, false);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), w1);
    CHECK_EQ(r.get32(w1 + wd_NextWindow), w2);
    CHECK_EQ(r.get32(w2 + wd_NextWindow), 0u);

    r.intuition.pointer_event(d2.x0 + 2, d2.y0 + 2, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(d2.x0 + 2, d2.y0 + 2, 0, 0, kMouseLeft, false);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), w2);
    CHECK_EQ(r.get32(w2 + wd_NextWindow), w1);
    CHECK_EQ(r.get32(w1 + wd_NextWindow), 0u);
}

// MoveWindowInFrontOf puts the window directly in front of another of its
// screen, a backdrop like any other, and leaves two screens alone.
void a_window_is_moved_in_front_of_another() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    u32 w[4] = {0, 0, 0, 0};
    for (u32 i = 0; i < 3; ++i) {
        put_new_window(r, kNewWindow, 20 + i * 10, 40, 120, 80, 0, 0, 0, 0);
        w[i] = open_win(r, kNewWindow);
        CHECK(w[i] != 0);
    }
    put_new_window(r, kNewWindow, 0, 0, 640, 400, WFLG_BACKDROP | WFLG_BORDERLESS, 0, 0, 0);
    w[3] = open_win(r, kNewWindow);
    CHECK(w[3] != 0);

    const auto order = [&r, screen]() {
        std::vector<u32> list;
        for (u32 at = r.get32(screen + sc_FirstWindow); at != 0;) {
            list.push_back(at);
            at = r.get32(at + wd_NextWindow);
        }
        return list;
    };
    const auto move = [&r](u32 window, u32 behind) {
        r.cpu().a[0] = window;
        r.cpu().a[1] = behind;
        r.call(Base::Intuition, intuition_lvo::MoveWindowInFrontOf);
    };
    const auto check = [&order](std::initializer_list<u32> want) {
        const std::vector<u32> expected(want);
        CHECK(order() == expected);
    };

    // The backdrop opened last stays at the back.
    check({w[2], w[1], w[0], w[3]});
    move(w[0], w[1]);
    check({w[2], w[0], w[1], w[3]});
    move(w[0], w[2]);
    check({w[0], w[2], w[1], w[3]});
    move(w[2], w[0]);
    check({w[2], w[0], w[1], w[3]});
    move(w[0], w[3]);
    check({w[2], w[1], w[0], w[3]});
    move(w[3], w[2]);
    check({w[3], w[2], w[1], w[0]});
    move(w[2], w[3]);
    check({w[2], w[3], w[1], w[0]});

    // The same window twice leaves the order as it was.
    move(w[1], w[1]);
    check({w[2], w[3], w[1], w[0]});

    // A window of another screen is not moved in front of one of this one.
    put_new_screen(r, kNewScreen + 0x400, 320, 200, 2, 0, 1, 0);
    const u32 other = open_new(r, kNewScreen + 0x400);
    CHECK(other != 0);
    put_new_window(r, kNewWindow + 0x200, 10, 10, 100, 60, 0, 0, 0, 0);
    const u32 elsewhere = open_win(r, kNewWindow + 0x200);
    CHECK(elsewhere != 0);
    move(w[0], elsewhere);
    check({w[2], w[3], w[1], w[0]});
    move(elsewhere, w[0]);
    check({w[2], w[3], w[1], w[0]});
}

void gadget_press_is_consumed_without_a_mousebuttons_message() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET | WFLG_DEPTHGADGET, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS | IDCMP_CLOSEWINDOW);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    const Rect close_box = Intuition::close_box_rect(50, 60);
    r.intuition.pointer_event(close_box.x0, close_box.y0, kMouseLeft, kMouseLeft, 0, false);
    CHECK_EQ(get_msg(r, port), 0u);
    r.intuition.pointer_event(close_box.x0, close_box.y0, 0, 0, kMouseLeft, false);
    const u32 close_msg = get_msg(r, port);
    CHECK(close_msg != 0);
    CHECK_EQ(r.get32(close_msg + im_Class), IDCMP_CLOSEWINDOW);
    reply_msg(r, close_msg);
    CHECK_EQ(get_msg(r, port), 0u);

    const Rect depth_box = Intuition::depth_box_rect(50, 60, 200);
    r.intuition.pointer_event(depth_box.x0, depth_box.y0, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(depth_box.x0, depth_box.y0, 0, 0, kMouseLeft, false);
    CHECK_EQ(get_msg(r, port), 0u);
}

// On a four colour screen the bar gadgets are cells as high as the bar that
// reach the window's edges, each parted from the title by a groove: a
// SHADOWPEN (1) line, then a SHINEPEN (2) one. The glyphs are etched on the
// bar's face, here the BACKGROUNDPEN (0) of an inactive window, and lie
// inside the hit rectangles.
void hit_rectangles_hold_the_drawn_glyphs() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET | WFLG_DEPTHGADGET, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    const Rect close_box = Intuition::close_box_rect(50, 60);
    const Rect depth_box = Intuition::depth_box_rect(50, 60, 200);
    const i32 left = 50;
    const i32 right = 249;
    const i32 top = 60;
    const i32 under = top + chrome::Metrics{}.bar_height();
    const i32 cy = (top + under) / 2;
    CHECK_EQ(cy, (close_box.y0 + close_box.y1) / 2);

    // The close cell: the window's light left and top edges, the dark line
    // under the bar, and the groove where the hit rectangle ends.
    CHECK_EQ(screen_pixel(r, screen, left, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, left + 5, top), 2u);
    CHECK_EQ(screen_pixel(r, screen, left + 5, under), 1u);
    CHECK_EQ(screen_pixel(r, screen, close_box.x1, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, close_box.x1 + 1, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, close_box.x1 + 2, cy), 0u);
    // Its glyph, 7 by 5 in the middle of the cell: dark along the top and
    // left, light along the bottom and right, the face inside.
    const i32 close_cx = (left + 1 + close_box.x1 - 1) / 2;
    CHECK(close_cx - 3 >= close_box.x0 && close_cx + 3 <= close_box.x1);
    CHECK_EQ(screen_pixel(r, screen, close_cx, cy - 2), 1u);
    CHECK_EQ(screen_pixel(r, screen, close_cx - 3, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, close_cx, cy + 2), 2u);
    CHECK_EQ(screen_pixel(r, screen, close_cx + 3, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, close_cx, cy), 0u);
    CHECK_EQ(screen_pixel(r, screen, close_cx - 4, cy), 0u);
    CHECK_EQ(screen_pixel(r, screen, close_cx + 4, cy), 0u);

    // The depth cell: the groove where the hit rectangle starts, and the
    // window's dark right edge.
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0 - 1, cy), 0u);
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0 + 1, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0, top), 2u);
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0 + 5, top), 2u);
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0 + 5, under), 1u);
    CHECK_EQ(screen_pixel(r, screen, right, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, right - 1, cy), 0u);
    // Its glyph: a dark sheet at the back and a light one in front, lower
    // and to the right, with the face inside both.
    const i32 depth_cx = (depth_box.x0 + 2 + right - 1) / 2;
    CHECK(depth_cx - 3 >= depth_box.x0 && depth_cx + 3 <= depth_box.x1);
    CHECK_EQ(screen_pixel(r, screen, depth_cx - 3, cy - 3), 1u);
    CHECK_EQ(screen_pixel(r, screen, depth_cx + 1, cy - 3), 1u);
    CHECK_EQ(screen_pixel(r, screen, depth_cx - 3, cy + 1), 1u);
    CHECK_EQ(screen_pixel(r, screen, depth_cx - 2, cy - 2), 0u);
    CHECK_EQ(screen_pixel(r, screen, depth_cx - 1, cy - 1), 2u);
    CHECK_EQ(screen_pixel(r, screen, depth_cx + 3, cy + 3), 2u);
    CHECK_EQ(screen_pixel(r, screen, depth_cx + 1, cy + 1), 0u);
    CHECK_EQ(screen_pixel(r, screen, depth_cx, cy), 0u);
}

// The screen's depth gadget is the window depth button on screens of the
// modern look and the SDEPTHIMAGE cell on the others, and shows pressed while
// the left button holds it.
void screen_depth_gadget_is_drawn_in_both_looks() {
    constexpr i32 kW = 640;
    const chrome::Metrics metrics{};
    const Rect cell = Intuition::screen_depth_box_rect(kW, metrics);
    const Rect box = chrome::depth_button_box(kW, metrics);
    CHECK_EQ(cell.x0, box.x0);

    {
        GfxRig r;
        put_new_screen(r, kNewScreen, kW, 40, 2, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        const i32 cx = (cell.x0 + 1 + kW - 1) / 2;
        const i32 cy = metrics.bar_height() / 2 - 1;

        // The cell's left line, the block pen around the glyph and the trim
        // line it carries along the bar's bottom.
        CHECK_EQ(screen_pixel(r, screen, cell.x0, cy), 1u);
        CHECK_EQ(screen_pixel(r, screen, cell.x0 + 1, cy), 2u);
        CHECK_EQ(screen_pixel(r, screen, kW - 1, metrics.bar_height() - 1), 2u);
        CHECK_EQ(screen_pixel(r, screen, kW - 1, metrics.bar_height()), 1u);
        // The dark sheet at the back and the light one in front.
        CHECK_EQ(screen_pixel(r, screen, cx - 3, cy - 3), 1u);
        CHECK_EQ(screen_pixel(r, screen, cx - 2, cy - 2), 0u);
        CHECK_EQ(screen_pixel(r, screen, cx - 1, cy - 1), 1u);
        CHECK_EQ(screen_pixel(r, screen, cx + 1, cy), 2u);

        // Held down, the bar's two pens swap.
        r.intuition.pointer_event(cx, cy, kMouseLeft, kMouseLeft, 0, false);
        CHECK_EQ(screen_pixel(r, screen, cx - 3, cy - 3), 2u);
        CHECK_EQ(screen_pixel(r, screen, cx + 1, cy), 1u);
        r.intuition.pointer_event(10, 30, 0, 0, kMouseLeft, false);
        CHECK_EQ(screen_pixel(r, screen, cx - 3, cy - 3), 1u);
        CHECK_EQ(screen_pixel(r, screen, cx + 1, cy), 2u);
    }

    {
        GfxRig r;
        put_new_screen(r, kNewScreen, kW, 40, 8, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        const i32 cx = (box.x0 + box.x1) / 2;
        const i32 cy = (box.y0 + box.y1) / 2;

        // The shaded body, its outline, and the two sheets of the glyph.
        CHECK_EQ(screen_pixel(r, screen, box.x0, cy), static_cast<u32>(chrome::kFrameDark));
        CHECK_EQ(screen_pixel(r, screen, box.x0 + 1, cy), static_cast<u32>(chrome::kKnob1));
        CHECK_EQ(screen_pixel(r, screen, cx - 3, cy - 3), static_cast<u32>(chrome::kFrameDark));
        CHECK_EQ(screen_pixel(r, screen, cx - 2, cy - 2), static_cast<u32>(chrome::kKnob2));
        CHECK_EQ(screen_pixel(r, screen, cx + 1, cy - 1), static_cast<u32>(chrome::kFrameDark));
        CHECK_EQ(screen_pixel(r, screen, cx, cy), static_cast<u32>(chrome::kFrameLight));
        CHECK_EQ(screen_pixel(r, screen, kW - 1, metrics.bar_height() - 1),
                 static_cast<u32>(chrome::kScreenBar3));
        CHECK_EQ(screen_pixel(r, screen, kW - 1, metrics.bar_height()),
                 static_cast<u32>(chrome::kMenuLabelPen));

        // Held down, the body takes a held knob's shading and the sheet
        // behind lets it show.
        r.intuition.pointer_event(cx, cy, kMouseLeft, kMouseLeft, 0, false);
        CHECK_EQ(screen_pixel(r, screen, box.x0 + 1, cy), static_cast<u32>(chrome::kActiveBar3));
        CHECK_EQ(screen_pixel(r, screen, cx - 3, cy - 3),
                 static_cast<u32>(chrome::kFrameLight));
        CHECK_EQ(screen_pixel(r, screen, cx - 2, cy - 2),
                 static_cast<u32>(chrome::kActiveBar2));
        CHECK_EQ(screen_pixel(r, screen, cx + 1, cy - 1),
                 static_cast<u32>(chrome::kFrameLight));
        r.intuition.pointer_event(10, 30, 0, 0, kMouseLeft, false);
        CHECK_EQ(screen_pixel(r, screen, box.x0 + 1, cy), static_cast<u32>(chrome::kKnob1));
    }
}

// The title ends before the depth gadget in both looks: the gap between them
// keeps the bar's pens.
void screen_title_stops_short_of_the_depth_gadget() {
    constexpr i32 kW = 160;
    const chrome::Metrics metrics{};
    const Rect cell = Intuition::screen_depth_box_rect(kW, metrics);
    const i32 title_right = cell.x0 - chrome::kTitleGapRight;
    for (const u32 depth : {8u, 2u}) {
        GfxRig r;
        r.str(kTitle, "MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM");
        put_new_screen(r, kNewScreen, kW, 40, depth, 0, 1, kTitle);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        const u32 title_pen = depth == 8 ? chrome::kMenuLabelPen : 1;
        bool drawn = false;
        for (i32 y = 3; y <= 10; ++y) {
            for (i32 x = 1; x <= title_right; ++x) {
                drawn = drawn || screen_pixel(r, screen, x, y) == title_pen;
            }
            const u32 bar = depth == 8
                                ? chrome::kScreenBar0 +
                                      (static_cast<u32>(y) * chrome::kScreenBarSteps) /
                                          static_cast<u32>(metrics.bar_height())
                                : 2;
            for (i32 x = title_right + 1; x < cell.x0; ++x) {
                CHECK_EQ(screen_pixel(r, screen, x, y), bar);
            }
        }
        CHECK(drawn);
    }
}

// Letting the left button go over the screen's depth gadget sends the front
// screen to the back.
void screen_depth_gadget_click_sends_the_front_screen_to_back() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    CHECK(first != 0 && second != 0);
    CHECK_EQ(r.intuition.front_screen(), second);
    CHECK_EQ(r.display.front_screen, second);

    const Rect cell = Intuition::screen_depth_box_rect(640);
    const i32 x = cell.x0 + 2;
    const i32 y = 3;
    r.intuition.pointer_event(x, y, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(x, y, 0, 0, kMouseLeft, false);
    CHECK_EQ(r.intuition.front_screen(), first);
    CHECK_EQ(r.display.front_screen, first);
    CHECK_EQ(r.get32(first), second);
    CHECK_EQ(r.get32(second), 0u);
}

void screen_depth_gadget_release_outside_does_nothing() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 second = open_new(r, kNewScreen);
    CHECK(first != 0 && second != 0);
    CHECK_EQ(r.intuition.front_screen(), second);

    const Rect cell = Intuition::screen_depth_box_rect(640);
    r.intuition.pointer_event(cell.x0 + 2, 3, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(10, chrome::Metrics{}.bar_height() + 20, 0, 0, kMouseLeft, false);
    CHECK_EQ(r.intuition.front_screen(), second);
    CHECK_EQ(r.display.front_screen, second);
}

void quiet_screen_has_no_depth_gadget() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    r.put16(kNewScreen + ns_Type, CUSTOMSCREEN | SCREENQUIET);
    const u32 quiet = open_new(r, kNewScreen);
    CHECK(first != 0 && quiet != 0);
    CHECK_EQ(r.intuition.front_screen(), quiet);

    const Rect cell = Intuition::screen_depth_box_rect(640);
    for (i32 y = 0; y <= cell.y1; ++y) {
        CHECK_EQ(screen_pixel(r, quiet, cell.x0, y), 0u);
        CHECK_EQ(screen_pixel(r, quiet, cell.x0 + 5, y), 0u);
    }
    r.intuition.pointer_event(cell.x0 + 2, 3, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(cell.x0 + 2, 3, 0, 0, kMouseLeft, false);
    CHECK_EQ(r.intuition.front_screen(), quiet);
}

void messages_carry_the_clock_time() {
    GfxRig r;
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 42000123ULL;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    r.intuition.pointer_event(80, 90, kMouseLeft, kMouseLeft, 0, false);
    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Seconds), 42u);
    CHECK_EQ(r.get32(msg + im_Micros), 123u);
    reply_msg(r, msg);
}

void full_message_table_drops_events_without_leaking() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 before = avail_mem(r);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    for (u32 i = 0; i < Intuition::kMaxMessages; ++i) {
        r.intuition.pointer_event(80, 90, kMouseLeft, kMouseLeft, 0, false);
    }
    CHECK_EQ(r.intuition.dropped_messages(), 0u);
    const u32 full_avail = avail_mem(r);

    for (u32 i = 0; i < 10; ++i) {
        r.intuition.pointer_event(80, 90, kMouseLeft, kMouseLeft, 0, false);
    }
    CHECK_EQ(r.intuition.dropped_messages(), 10u);
    CHECK_EQ(avail_mem(r), full_avail);

    r.intuition.close_window(window);
    CHECK_EQ(avail_mem(r), before);
}

void events_for_windows_of_other_screens_are_ignored() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    CHECK(first != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100,
                   WFLG_ACTIVATE | WFLG_REPORTMOUSE | WFLG_CLOSEGADGET, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags,
            IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_CLOSEWINDOW);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    const u32 second = open_new(r, kNewScreen);
    CHECK(second != 0);
    CHECK_EQ(r.intuition.front_screen(), second);

    const Rect close_box = Intuition::close_box_rect(50, 60);
    r.intuition.pointer_event(close_box.x0 + 1, close_box.y0 + 1, kMouseLeft, kMouseLeft, 0,
                              true);
    r.intuition.pointer_event(close_box.x0 + 1, close_box.y0 + 1, 0, 0, kMouseLeft, true);
    r.intuition.pointer_event(100, 100, kMouseLeft, kMouseLeft, 0, true);
    r.intuition.pointer_event(100, 100, 0, 0, kMouseLeft, true);
    CHECK_EQ(get_msg(r, port), 0u);
}

void openwindow_with_activate_flag_activates() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, 0, 0, 0, 0);
    const u32 plain = open_win(r, kNewWindow);
    CHECK(plain != 0);
    CHECK_EQ(r.intuition.active_window(), 0u);

    put_new_window(r, kNewWindow, 40, 50, 100, 60, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW);
    const u32 first_active = open_win(r, kNewWindow);
    CHECK(first_active != 0);
    CHECK_EQ(r.intuition.active_window(), first_active);
    const u32 m1 = get_msg(r, r.get32(first_active + wd_UserPort));
    CHECK(m1 != 0);
    CHECK_EQ(r.get32(m1 + im_Class), IDCMP_ACTIVEWINDOW);
    reply_msg(r, m1);

    put_new_window(r, kNewWindow, 80, 90, 100, 60, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_ACTIVEWINDOW);
    const u32 second_active = open_win(r, kNewWindow);
    CHECK(second_active != 0);
    CHECK_EQ(r.intuition.active_window(), second_active);
    const u32 m_inactive = get_msg(r, r.get32(first_active + wd_UserPort));
    CHECK(m_inactive != 0);
    CHECK_EQ(r.get32(m_inactive + im_Class), IDCMP_INACTIVEWINDOW);
    reply_msg(r, m_inactive);
    const u32 m2 = get_msg(r, r.get32(second_active + wd_UserPort));
    CHECK(m2 != 0);
    CHECK_EQ(r.get32(m2 + im_Class), IDCMP_ACTIVEWINDOW);
    reply_msg(r, m2);
}

// WFLG_WINDOWACTIVE in wd_Flags follows the active window, as programs
// read it there: it moves with a click, with a window opened active and
// with ActivateWindow, and goes with the window that closes.
void the_active_window_carries_windowactive_in_its_flags() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, 0, 0, 0, 0);
    const u32 plain = open_win(r, kNewWindow);
    CHECK(plain != 0);
    CHECK_EQ(r.get32(plain + wd_Flags) & WFLG_WINDOWACTIVE, 0u);

    put_new_window(r, kNewWindow, 200, 50, 100, 60, WFLG_ACTIVATE, 0, 0, 0);
    const u32 active = open_win(r, kNewWindow);
    CHECK(active != 0);
    CHECK_EQ(r.get32(active + wd_Flags) & WFLG_WINDOWACTIVE, WFLG_WINDOWACTIVE);
    CHECK_EQ(r.get32(plain + wd_Flags) & WFLG_WINDOWACTIVE, 0u);

    r.intuition.pointer_event(30, 40, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(30, 40, 0, 0, kMouseLeft, false);
    CHECK_EQ(r.intuition.active_window(), plain);
    CHECK_EQ(r.get32(plain + wd_Flags) & WFLG_WINDOWACTIVE, WFLG_WINDOWACTIVE);
    CHECK_EQ(r.get32(active + wd_Flags) & WFLG_WINDOWACTIVE, 0u);

    r.cpu().a[0] = active;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ActivateWindow), ExitReason::Halt);
    CHECK_EQ(r.intuition.active_window(), active);
    CHECK_EQ(r.get32(active + wd_Flags) & WFLG_WINDOWACTIVE, WFLG_WINDOWACTIVE);
    CHECK_EQ(r.get32(plain + wd_Flags) & WFLG_WINDOWACTIVE, 0u);

    r.intuition.close_window(active);
    CHECK_EQ(r.intuition.active_window(), 0u);
    CHECK_EQ(r.get32(plain + wd_Flags) & WFLG_WINDOWACTIVE, 0u);
}

void shared_userport_is_adopted_and_not_deleted() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 before = avail_mem(r);

    const u32 shared = r.exec.create_port();
    CHECK(shared != 0);
    const u32 with_port = avail_mem(r);

    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_UserPort), 0u);
    const u32 with_window = avail_mem(r);

    r.put32(window + wd_UserPort, shared);
    r.cpu().a[0] = window;
    r.cpu().d[0] = IDCMP_CLOSEWINDOW | IDCMP_MOUSEBUTTONS;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);
    CHECK_EQ(r.get32(window + wd_UserPort), shared);
    CHECK_EQ(r.get32(window + wd_IDCMPFlags),
             static_cast<u32>(IDCMP_CLOSEWINDOW | IDCMP_MOUSEBUTTONS));
    CHECK_EQ(avail_mem(r), with_window);

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK_EQ(r.get32(window + wd_UserPort), shared);
    CHECK_EQ(avail_mem(r), with_port);

    r.exec.delete_port(shared);
    CHECK_EQ(avail_mem(r), before);
}

void shared_userport_gets_messages_for_the_window() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 before = avail_mem(r);

    const u32 shared = r.exec.create_port();
    CHECK(shared != 0);

    put_new_window(r, kNewWindow, 20, 30, 100, 80, 0, 0, 0, 0);
    const u32 w1 = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 200, 40, 100, 80, 0, 0, 0, 0);
    const u32 w2 = open_win(r, kNewWindow);
    CHECK(w1 != 0 && w2 != 0);

    r.put32(w1 + wd_UserPort, shared);
    r.cpu().a[0] = w1;
    r.cpu().d[0] = IDCMP_MOUSEBUTTONS | IDCMP_ACTIVEWINDOW;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);

    r.put32(w2 + wd_UserPort, shared);
    r.cpu().a[0] = w2;
    r.cpu().d[0] = IDCMP_MOUSEBUTTONS | IDCMP_ACTIVEWINDOW;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);

    r.intuition.pointer_event(50, 60, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(250, 70, kMouseLeft, kMouseLeft, 0, false);

    const u32 m1 = get_msg(r, shared);
    CHECK(m1 != 0);
    CHECK_EQ(r.get32(m1 + im_Class), IDCMP_ACTIVEWINDOW);
    CHECK_EQ(r.get32(m1 + im_IDCMPWindow), w1);
    reply_msg(r, m1);

    const u32 m2 = get_msg(r, shared);
    CHECK(m2 != 0);
    CHECK_EQ(r.get32(m2 + im_Class), IDCMP_MOUSEBUTTONS);
    CHECK_EQ(r.get16(m2 + im_Code), SELECTDOWN);
    CHECK_EQ(r.get16(m2 + im_MouseX), 30u);
    CHECK_EQ(r.get16(m2 + im_MouseY), 30u);
    CHECK_EQ(r.get32(m2 + im_IDCMPWindow), w1);
    reply_msg(r, m2);

    const u32 m3 = get_msg(r, shared);
    CHECK(m3 != 0);
    CHECK_EQ(r.get32(m3 + im_Class), IDCMP_ACTIVEWINDOW);
    CHECK_EQ(r.get32(m3 + im_IDCMPWindow), w2);
    reply_msg(r, m3);

    const u32 m4 = get_msg(r, shared);
    CHECK(m4 != 0);
    CHECK_EQ(r.get32(m4 + im_Class), IDCMP_MOUSEBUTTONS);
    CHECK_EQ(r.get16(m4 + im_Code), SELECTDOWN);
    CHECK_EQ(r.get16(m4 + im_MouseX), 50u);
    CHECK_EQ(r.get16(m4 + im_MouseY), 30u);
    CHECK_EQ(r.get32(m4 + im_IDCMPWindow), w2);
    reply_msg(r, m4);

    CHECK_EQ(get_msg(r, shared), 0u);
    r.intuition.close_window(w2);
    r.intuition.close_window(w1);
    r.exec.delete_port(shared);
    CHECK_EQ(avail_mem(r), before);
}

void shared_userport_close_removes_only_that_windows_messages() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 before = avail_mem(r);

    const u32 shared = r.exec.create_port();
    CHECK(shared != 0);

    put_new_window(r, kNewWindow, 20, 30, 100, 80, 0, 0, 0, 0);
    const u32 w1 = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 200, 40, 100, 80, 0, 0, 0, 0);
    const u32 w2 = open_win(r, kNewWindow);
    CHECK(w1 != 0 && w2 != 0);

    r.put32(w1 + wd_UserPort, shared);
    r.cpu().a[0] = w1;
    r.cpu().d[0] = IDCMP_MOUSEBUTTONS;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);

    r.put32(w2 + wd_UserPort, shared);
    r.cpu().a[0] = w2;
    r.cpu().d[0] = IDCMP_MOUSEBUTTONS;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);

    r.intuition.pointer_event(40, 50, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(40, 50, 0, 0, kMouseLeft, false);
    r.intuition.pointer_event(220, 60, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(45, 55, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(225, 65, kMouseLeft, kMouseLeft, 0, false);

    r.intuition.close_window(w1);

    const u32 m1 = get_msg(r, shared);
    CHECK(m1 != 0);
    CHECK_EQ(r.get32(m1 + im_IDCMPWindow), w2);
    CHECK_EQ(r.get16(m1 + im_Code), SELECTDOWN);
    CHECK_EQ(r.get16(m1 + im_MouseX), 20u);
    CHECK_EQ(r.get16(m1 + im_MouseY), 20u);
    reply_msg(r, m1);

    const u32 m2 = get_msg(r, shared);
    CHECK(m2 != 0);
    CHECK_EQ(r.get32(m2 + im_IDCMPWindow), w2);
    CHECK_EQ(r.get16(m2 + im_Code), SELECTDOWN);
    CHECK_EQ(r.get16(m2 + im_MouseX), 25u);
    CHECK_EQ(r.get16(m2 + im_MouseY), 25u);
    reply_msg(r, m2);

    CHECK_EQ(get_msg(r, shared), 0u);
    r.intuition.close_window(w2);
    r.exec.delete_port(shared);
    CHECK_EQ(avail_mem(r), before);
}

void shared_userport_modify_idcmp_zero_leaves_the_program_port() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 before = avail_mem(r);

    const u32 shared = r.exec.create_port();
    CHECK(shared != 0);

    put_new_window(r, kNewWindow, 20, 30, 100, 80, 0, 0, 0, 0);
    const u32 w1 = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 200, 40, 100, 80, 0, 0, 0, 0);
    const u32 w2 = open_win(r, kNewWindow);
    CHECK(w1 != 0 && w2 != 0);

    r.put32(w1 + wd_UserPort, shared);
    r.cpu().a[0] = w1;
    r.cpu().d[0] = IDCMP_MOUSEBUTTONS;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);

    r.put32(w2 + wd_UserPort, shared);
    r.cpu().a[0] = w2;
    r.cpu().d[0] = IDCMP_MOUSEBUTTONS;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);

    r.intuition.pointer_event(40, 50, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(220, 60, kMouseLeft, kMouseLeft, 0, false);

    r.cpu().a[0] = w1;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);
    CHECK_EQ(r.get32(w1 + wd_IDCMPFlags), 0u);
    CHECK_EQ(r.get32(w1 + wd_UserPort), shared);

    const u32 remaining = get_msg(r, shared);
    CHECK(remaining != 0);
    CHECK_EQ(r.get32(remaining + im_IDCMPWindow), w2);
    reply_msg(r, remaining);
    CHECK_EQ(get_msg(r, shared), 0u);

    r.cpu().a[0] = w1;
    r.cpu().d[0] = IDCMP_MOUSEBUTTONS;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ModifyIDCMP), 1u);
    CHECK_EQ(r.get32(w1 + wd_UserPort), shared);
    r.intuition.pointer_event(50, 70, kMouseLeft, kMouseLeft, 0, false);
    const u32 again = get_msg(r, shared);
    CHECK(again != 0);
    CHECK_EQ(r.get32(again + im_IDCMPWindow), w1);
    reply_msg(r, again);

    r.intuition.close_window(w2);
    r.intuition.close_window(w1);
    r.exec.delete_port(shared);
    CHECK_EQ(avail_mem(r), before);
}

void buttons_go_to_the_active_window_not_the_one_under_the_pointer() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    put_new_window(r, kNewWindow, 20, 30, 100, 80, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 active = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 200, 50, 100, 80, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 under = open_win(r, kNewWindow);
    CHECK(active != 0 && under != 0);
    CHECK_EQ(r.intuition.active_window(), active);

    const u32 active_port = r.get32(active + wd_UserPort);
    const u32 under_port = r.get32(under + wd_UserPort);

    r.intuition.pointer_event(230, 90, 0, 0, kMouseLeft, false);
    r.intuition.pointer_event(230, 90, kMouseRight, kMouseRight, 0, false);
    r.intuition.pointer_event(230, 90, 0, 0, kMouseRight, false);
    r.intuition.pointer_event(230, 90, kMouseMiddle, kMouseMiddle, 0, false);
    r.intuition.pointer_event(230, 90, 0, 0, kMouseMiddle, false);

    CHECK_EQ(get_msg(r, under_port), 0u);
    const u32 codes[5] = {SELECTUP, MENUDOWN, MENUUP, MIDDLEDOWN, MIDDLEUP};
    for (u32 expected : codes) {
        const u32 msg = get_msg(r, active_port);
        CHECK(msg != 0);
        CHECK_EQ(r.get32(msg + im_Class), IDCMP_MOUSEBUTTONS);
        CHECK_EQ(r.get16(msg + im_Code), expected);
        CHECK_EQ(static_cast<i16>(r.get16(msg + im_MouseX)), 210);
        CHECK_EQ(static_cast<i16>(r.get16(msg + im_MouseY)), 60);
        CHECK_EQ(r.get32(msg + im_IDCMPWindow), active);
        reply_msg(r, msg);
    }
    CHECK_EQ(get_msg(r, active_port), 0u);
}

void drag_release_outside_still_reaches_the_active_window() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    put_new_window(r, kNewWindow, 100, 120, 100, 80, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    r.intuition.pointer_event(130, 150, kMouseLeft, kMouseLeft, 0, false);
    const u32 down = get_msg(r, port);
    CHECK(down != 0);
    CHECK_EQ(r.get16(down + im_Code), SELECTDOWN);
    CHECK_EQ(static_cast<i16>(r.get16(down + im_MouseX)), 30);
    CHECK_EQ(static_cast<i16>(r.get16(down + im_MouseY)), 30);
    reply_msg(r, down);

    r.intuition.pointer_event(40, 50, 0, 0, kMouseLeft, true);
    const u32 up_neg = get_msg(r, port);
    CHECK(up_neg != 0);
    CHECK_EQ(r.get32(up_neg + im_Class), IDCMP_MOUSEBUTTONS);
    CHECK_EQ(r.get16(up_neg + im_Code), SELECTUP);
    CHECK_EQ(static_cast<i16>(r.get16(up_neg + im_MouseX)), -60);
    CHECK_EQ(static_cast<i16>(r.get16(up_neg + im_MouseY)), -70);
    CHECK_EQ(r.get32(up_neg + im_IDCMPWindow), window);
    reply_msg(r, up_neg);

    r.intuition.pointer_event(110, 130, kMouseLeft, kMouseLeft, 0, false);
    const u32 down2 = get_msg(r, port);
    CHECK(down2 != 0);
    reply_msg(r, down2);

    r.intuition.pointer_event(350, 300, 0, 0, kMouseLeft, true);
    const u32 up_far = get_msg(r, port);
    CHECK(up_far != 0);
    CHECK_EQ(r.get16(up_far + im_Code), SELECTUP);
    CHECK_EQ(static_cast<i16>(r.get16(up_far + im_MouseX)), 250);
    CHECK_EQ(static_cast<i16>(r.get16(up_far + im_MouseY)), 180);
    CHECK_EQ(r.get32(up_far + im_IDCMPWindow), window);
    reply_msg(r, up_far);
}

void press_in_inactive_window_activates_then_delivers_selectdown() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    put_new_window(r, kNewWindow, 20, 30, 100, 80, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_INACTIVEWINDOW | IDCMP_MOUSEBUTTONS);
    const u32 w1 = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 200, 40, 100, 80, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_ACTIVEWINDOW | IDCMP_MOUSEBUTTONS);
    const u32 w2 = open_win(r, kNewWindow);
    CHECK(w1 != 0 && w2 != 0);
    CHECK_EQ(r.intuition.active_window(), w1);

    r.intuition.pointer_event(225, 55, kMouseLeft, kMouseLeft, 0, false);
    CHECK_EQ(r.intuition.active_window(), w2);

    const u32 p1 = r.get32(w1 + wd_UserPort);
    const u32 inactive = get_msg(r, p1);
    CHECK(inactive != 0);
    CHECK_EQ(r.get32(inactive + im_Class), IDCMP_INACTIVEWINDOW);
    CHECK_EQ(r.get32(inactive + im_IDCMPWindow), w1);
    reply_msg(r, inactive);
    CHECK_EQ(get_msg(r, p1), 0u);

    const u32 p2 = r.get32(w2 + wd_UserPort);
    const u32 active = get_msg(r, p2);
    CHECK(active != 0);
    CHECK_EQ(r.get32(active + im_Class), IDCMP_ACTIVEWINDOW);
    CHECK_EQ(r.get32(active + im_IDCMPWindow), w2);
    reply_msg(r, active);

    const u32 down = get_msg(r, p2);
    CHECK(down != 0);
    CHECK_EQ(r.get32(down + im_Class), IDCMP_MOUSEBUTTONS);
    CHECK_EQ(r.get16(down + im_Code), SELECTDOWN);
    CHECK_EQ(static_cast<i16>(r.get16(down + im_MouseX)), 25);
    CHECK_EQ(static_cast<i16>(r.get16(down + im_MouseY)), 15);
    CHECK_EQ(r.get32(down + im_IDCMPWindow), w2);
    reply_msg(r, down);
    CHECK_EQ(get_msg(r, p2), 0u);
}

void menu_and_middle_buttons_go_to_the_active_window() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    put_new_window(r, kNewWindow, 100, 100, 120, 80, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 w1 = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 20, 20, 60, 60, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 w2 = open_win(r, kNewWindow);
    CHECK(w1 != 0 && w2 != 0);

    r.intuition.pointer_event(30, 40, kMouseRight, kMouseRight, 0, false);
    r.intuition.pointer_event(30, 40, 0, 0, kMouseRight, false);
    r.intuition.pointer_event(10, 15, kMouseMiddle, kMouseMiddle, 0, false);
    r.intuition.pointer_event(10, 15, 0, 0, kMouseMiddle, false);

    CHECK_EQ(r.intuition.active_window(), w1);
    CHECK_EQ(get_msg(r, r.get32(w2 + wd_UserPort)), 0u);

    const u32 p1 = r.get32(w1 + wd_UserPort);
    const u32 codes[4] = {MENUDOWN, MENUUP, MIDDLEDOWN, MIDDLEUP};
    const i16 xs[4] = {-70, -70, -90, -90};
    const i16 ys[4] = {-60, -60, -85, -85};
    for (u32 i = 0; i < 4; ++i) {
        const u32 msg = get_msg(r, p1);
        CHECK(msg != 0);
        CHECK_EQ(r.get32(msg + im_Class), IDCMP_MOUSEBUTTONS);
        CHECK_EQ(r.get16(msg + im_Code), codes[i]);
        CHECK_EQ(static_cast<i16>(r.get16(msg + im_MouseX)), xs[i]);
        CHECK_EQ(static_cast<i16>(r.get16(msg + im_MouseY)), ys[i]);
        CHECK_EQ(r.get32(msg + im_IDCMPWindow), w1);
        reply_msg(r, msg);
    }
    CHECK_EQ(get_msg(r, p1), 0u);
}

void reclaim_closes_windows_and_screens_but_keeps_the_given_ones() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 keep_scr = open_new(r, kNewScreen);
    CHECK(keep_scr != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, 0, 0, 0, 0);
    const u32 keep_win = open_win(r, kNewWindow);
    CHECK(keep_win != 0);
    const u32 baseline = avail_mem(r);

    r.str(kWinTitle, "Extra");
    put_new_window(r, kNewWindow, 150, 40, 120, 80, 0, kWinTitle, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 extra_win1 = open_win(r, kNewWindow);
    CHECK(extra_win1 != 0);
    r.intuition.pointer_event(170, 60, kMouseLeft, kMouseLeft, 0, false);

    r.str(kTitle, "ProgramScreen");
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, kTitle);
    const u32 prog_scr = open_new(r, kNewScreen);
    CHECK(prog_scr != 0);
    put_new_window(r, kNewWindow, 20, 20, 80, 50, 0, kWinTitle, prog_scr, CUSTOMSCREEN);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 extra_win2 = open_win(r, kNewWindow);
    CHECK(extra_win2 != 0);
    r.intuition.pointer_event(40, 40, kMouseLeft, kMouseLeft, 0, false);

    r.intuition.reclaim_owned_by(r.exec.this_task(), keep_win, keep_scr);
    CHECK(r.intuition.window_open(keep_win));
    CHECK(!r.intuition.window_open(extra_win1));
    CHECK(!r.intuition.window_open(extra_win2));
    CHECK_EQ(r.intuition.front_screen(), keep_scr);
    CHECK_EQ(r.display.front_screen, keep_scr);
    CHECK_EQ(r.get32(keep_scr + sc_FirstWindow), keep_win);
    CHECK_EQ(r.get32(keep_win + wd_NextWindow), 0u);
    CHECK_EQ(r.get32(keep_scr), 0u);
    CHECK_EQ(avail_mem(r), baseline);

    r.intuition.reclaim_owned_by(r.exec.this_task(), 0, 0);
    CHECK(!r.intuition.window_open(keep_win));
    CHECK_EQ(r.intuition.front_screen(), 0u);
    CHECK_EQ(r.display.front_screen, 0u);
}

void reclaim_frees_delivered_unreplied_messages_and_balances_memory() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 keep_scr = open_new(r, kNewScreen);
    CHECK(keep_scr != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, 0, 0, 0, 0);
    const u32 keep_win = open_win(r, kNewWindow);
    CHECK(keep_win != 0);
    const u32 baseline = avail_mem(r);

    put_new_window(r, kNewWindow, 120, 50, 160, 90, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS | IDCMP_ACTIVEWINDOW);
    const u32 prog_win = open_win(r, kNewWindow);
    CHECK(prog_win != 0);
    const u32 port = r.get32(prog_win + wd_UserPort);

    r.intuition.pointer_event(140, 70, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(140, 70, 0, 0, kMouseLeft, false);
    r.intuition.pointer_event(140, 70, kMouseRight, kMouseRight, 0, false);
    r.intuition.pointer_event(140, 70, 0, 0, kMouseRight, false);

    // Dequeue two messages without replying, and leave the rest queued.
    CHECK(get_msg(r, port) != 0);
    CHECK(get_msg(r, port) != 0);

    r.intuition.reclaim_owned_by(r.exec.this_task(), keep_win, keep_scr);
    CHECK_EQ(avail_mem(r), baseline);

    // All message slots are free again.
    put_new_window(r, kNewWindow, 120, 50, 160, 90, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 check_win = open_win(r, kNewWindow);
    CHECK(check_win != 0);
    for (u32 i = 0; i < Intuition::kMaxMessages; ++i) {
        r.intuition.pointer_event(140, 70, kMouseLeft, kMouseLeft, 0, false);
    }
    CHECK_EQ(r.intuition.dropped_messages(), 0u);
    r.intuition.reclaim_owned_by(r.exec.this_task(), keep_win, keep_scr);
    CHECK_EQ(avail_mem(r), baseline);
}

// Closing the active window makes the one active when it opened active
// again, past those closed in between. One that was not active changes
// nothing.
void closing_the_active_window_activates_its_parent() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    u32 windows[4]{};
    for (u32 i = 0; i < 4; ++i) {
        put_new_window(r, kNewWindow, 10 + 20 * i, 20 + 10 * i, 100, 60,
                       i == 3 ? 0 : WFLG_ACTIVATE, 0, 0, 0);
        windows[i] = open_win(r, kNewWindow);
        CHECK(windows[i] != 0);
    }
    const auto close = [&r](u32 window) {
        r.cpu().a[0] = window;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    };
    CHECK_EQ(r.intuition.active_window(), windows[2]);
    CHECK_EQ(r.get32(windows[2] + wd_Parent), windows[1]);
    CHECK_EQ(r.get32(windows[1] + wd_Descendant), windows[2]);
    close(windows[1]);
    CHECK_EQ(r.intuition.active_window(), windows[2]);
    CHECK_EQ(r.get32(windows[2] + wd_Parent), windows[0]);
    close(windows[2]);
    CHECK_EQ(r.intuition.active_window(), windows[0]);
    CHECK_EQ(r.get32(windows[0] + wd_Flags) & WFLG_WINDOWACTIVE, WFLG_WINDOWACTIVE);
    close(windows[0]);
    CHECK_EQ(r.intuition.active_window(), 0u);
    close(windows[3]);
}

void reclaim_clears_a_closed_active_window() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 keep_scr = open_new(r, kNewScreen);
    CHECK(keep_scr != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, WFLG_ACTIVATE, 0, 0, 0);
    const u32 keep_win = open_win(r, kNewWindow);
    CHECK(keep_win != 0);
    CHECK_EQ(r.intuition.active_window(), keep_win);

    put_new_window(r, kNewWindow, 150, 40, 120, 80, WFLG_ACTIVATE | WFLG_CLOSEGADGET, 0, 0, 0);
    const u32 prog_win = open_win(r, kNewWindow);
    CHECK(prog_win != 0);
    CHECK_EQ(r.intuition.active_window(), prog_win);

    const Rect box = Intuition::close_box_rect(150, 40);
    r.intuition.pointer_event(box.x0 + 1, box.y0 + 1, kMouseLeft, kMouseLeft, 0, false);

    // The window active before is active again.
    r.intuition.reclaim_owned_by(r.exec.this_task(), keep_win, keep_scr);
    CHECK_EQ(r.intuition.active_window(), keep_win);
    CHECK(r.intuition.window_open(keep_win));

    // When keep_win is the active window, reclaim leaves it active.
    r.intuition.pointer_event(30, 40, kMouseLeft, kMouseLeft, 0, false);
    CHECK_EQ(r.intuition.active_window(), keep_win);
    put_new_window(r, kNewWindow, 150, 40, 120, 80, 0, 0, 0, 0);
    const u32 inactive_win = open_win(r, kNewWindow);
    CHECK(inactive_win != 0);
    r.intuition.reclaim_owned_by(r.exec.this_task(), keep_win, keep_scr);
    CHECK_EQ(r.intuition.active_window(), keep_win);
}

void screen_larger_than_its_mode_is_shown_whole() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    const u32 tags = r.tags(kTagList, {{SA_DisplayID, 0x8004u}, {SA_Width, 800},
                                       {SA_Height, 600}, {SA_Depth, 2}, {TAG_DONE, 0}});
    const u32 large = open_tags(r, 0, tags);
    CHECK(first != 0 && large != 0);
    CHECK_EQ(r.display.mode_width, 800u);
    CHECK_EQ(r.display.mode_height, 600u);
    CHECK_EQ(r.display.mode_ticks_x, 22u);
    CHECK_EQ(r.display.mode_ticks_y, 22u);

    r.cpu().a[0] = first;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ScreenToFront), ExitReason::Halt);
    CHECK_EQ(r.display.mode_width, 640u);
    CHECK_EQ(r.display.mode_height, 400u);
    r.cpu().a[0] = large;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ScreenToFront), ExitReason::Halt);
    CHECK_EQ(r.display.mode_height, 600u);
}

void reclaim_by_a_task_without_screens_leaves_the_front_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 keep_scr = open_new(r, kNewScreen);
    const u32 front = open_new(r, kNewScreen);
    CHECK(keep_scr != 0 && front != 0);

    r.intuition.reclaim_owned_by(kData + 0x900, 0, keep_scr);
    CHECK_EQ(r.intuition.front_screen(), front);
    CHECK_EQ(r.display.front_screen, front);
}

void reclaim_restores_the_front_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 keep_scr = open_new(r, kNewScreen);
    CHECK(keep_scr != 0);

    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    const u32 s2 = open_new(r, kNewScreen);
    const u32 s3 = open_new(r, kNewScreen);
    CHECK(s2 != 0 && s3 != 0);
    CHECK_EQ(r.intuition.front_screen(), s3);

    r.cpu().a[0] = keep_scr;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ScreenToBack), ExitReason::Halt);
    CHECK_EQ(r.intuition.front_screen(), s3);

    r.intuition.reclaim_owned_by(r.exec.this_task(), 0, keep_scr);
    CHECK_EQ(r.intuition.front_screen(), keep_scr);
    CHECK_EQ(r.display.front_screen, keep_scr);
    CHECK_EQ(r.get32(keep_scr), 0u);
}

void reclaim_owned_by_closes_only_that_owners_windows_screens_and_messages() {
    GfxRig r;
    constexpr u32 task_a = kData + 0x900;
    constexpr u32 task_b = kData + 0x980;

    r.exec.set_this_task(task_a);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 keep_scr = open_new(r, kNewScreen);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, 0, 0, 0, 0);
    const u32 keep_win = open_win(r, kNewWindow);
    CHECK(keep_scr != 0 && keep_win != 0);

    r.exec.set_this_task(task_b);
    put_new_screen(r, kNewScreen, 400, 300, 2, 0, 1, 0);
    const u32 other_scr = open_new(r, kNewScreen);
    put_new_window(r, kNewWindow, 30, 30, 90, 70, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 other_win = open_win(r, kNewWindow);
    const u32 other_port = r.get32(other_win + wd_UserPort);
    r.intuition.pointer_event(60, 60, kMouseLeft, kMouseLeft, 0, false);
    CHECK(other_scr != 0 && other_win != 0 && other_port != 0);
    const u32 baseline = avail_mem(r);

    r.exec.set_this_task(task_a);
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    const u32 gone_scr = open_new(r, kNewScreen);
    put_new_window(r, kNewWindow, 20, 20, 80, 50, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 gone_win = open_win(r, kNewWindow);
    r.intuition.pointer_event(40, 40, kMouseLeft, kMouseLeft, 0, false);
    CHECK(gone_scr != 0 && gone_win != 0);
    CHECK_EQ(r.intuition.window_owner(gone_win), task_a);
    CHECK_EQ(r.intuition.window_owner(other_win), task_b);

    r.intuition.reclaim_owned_by(task_a, keep_win, keep_scr);

    CHECK(r.intuition.window_open(keep_win));
    CHECK(!r.intuition.window_open(gone_win));
    CHECK(r.intuition.window_open(other_win));
    CHECK_EQ(r.intuition.front_screen(), keep_scr);
    CHECK_EQ(r.display.front_screen, keep_scr);
    CHECK_EQ(r.get32(keep_scr + sc_FirstWindow), keep_win);
    CHECK_EQ(r.get32(other_scr + sc_FirstWindow), other_win);
    CHECK_EQ(avail_mem(r), baseline);

    // The other task's message is still queued.
    const u32 other_msg = get_msg(r, other_port);
    CHECK(other_msg != 0);
    CHECK_EQ(r.get32(other_msg + im_Class), IDCMP_MOUSEBUTTONS);
    reply_msg(r, other_msg);

    // The closed screen is unknown, so a window cannot be opened on it.
    put_new_window(r, kNewWindow, 0, 0, 40, 40, 0, 0, gone_scr, CUSTOMSCREEN);
    CHECK_EQ(open_win(r, kNewWindow), 0u);
}

void window_draws_into_private_bitmap() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    const u32 rp = r.get32(window + wd_RPort);
    const u32 layer = r.get32(window + wd_WLayer);
    CHECK(rp != 0 && layer != 0);
    const u32 win_bm = r.get32(rp + rp_BitMap);
    CHECK(win_bm != 0);
    CHECK(win_bm != screen + sc_BitMap);
    CHECK_EQ(r.get32(layer + ly_SuperBitMap), win_bm);
    CHECK_EQ(r.get16(layer + ly_MinX), 50u);
    CHECK_EQ(r.get16(layer + ly_MinY), 60u);
    CHECK_EQ(r.get16(layer + ly_MaxX), 249u);
    CHECK_EQ(r.get16(layer + ly_MaxY), 159u);
}

// The planes of a screen and of its windows come from the top of chip
// memory, so the system's displays leave the low chip memory free, where
// programs written for a 512K machine write to fixed addresses.
void screen_and_window_planes_come_from_the_top_of_chip_memory() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 256, 3, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 win_bm = r.get32(r.get32(window + wd_RPort) + rp_BitMap);
    const u32 low = r.exec.alloc_mem(0x1000, MEMF_CHIP);
    CHECK(low != 0);
    for (u32 plane = 0; plane < 3; ++plane) {
        const u32 shown = r.get32(screen + sc_BitMap + bm_Planes + plane * 4);
        const u32 own = r.get32(win_bm + bm_Planes + plane * 4);
        CHECK(shown >= kTestChipEnd / 2 && shown < kTestChipEnd);
        CHECK(own >= kTestChipEnd / 2 && own < kTestChipEnd);
        CHECK(low < shown && low < own);
    }
}

void rectfill_in_window_shows_on_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 100, 50, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);

    r.cpu().a[1] = rp;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 5;
    r.cpu().d[1] = 15;
    r.cpu().d[2] = 9;
    r.cpu().d[3] = 19;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);

    for (i32 y = 65; y <= 69; ++y) {
        for (i32 x = 105; x <= 109; ++x) {
            CHECK_EQ(screen_pixel(r, screen, x, y), 3u);
        }
    }
    CHECK_EQ(screen_pixel(r, screen, 104, 65), 0u);
    CHECK_EQ(screen_pixel(r, screen, 110, 65), 0u);
    CHECK_EQ(screen_pixel(r, screen, 105, 64), 1u);
    CHECK_EQ(screen_pixel(r, screen, 105, 70), 0u);
}

void upper_window_covers_lower_after_draw() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, 0, 0, 0, 0);
    const u32 win_a = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 100, 80, 200, 100, 0, 0, 0, 0);
    const u32 win_b = open_win(r, kNewWindow);
    CHECK(win_a != 0 && win_b != 0);

    const u32 rp_a = r.get32(win_a + wd_RPort);
    r.cpu().a[1] = rp_a;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp_a;
    r.cpu().d[0] = 1;
    r.cpu().d[1] = 11;
    r.cpu().d[2] = 198;
    r.cpu().d[3] = 98;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);

    CHECK_EQ(screen_pixel(r, screen, 60, 70), 3u);
    CHECK_EQ(screen_pixel(r, screen, 150, 120), 0u);
}

void close_reveals_lower_window() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, 0, 0, 0, 0);
    const u32 win_a = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 100, 80, 200, 100, 0, 0, 0, 0);
    const u32 win_b = open_win(r, kNewWindow);
    CHECK(win_a != 0 && win_b != 0);

    const u32 rp_a = r.get32(win_a + wd_RPort);
    r.cpu().a[1] = rp_a;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp_a;
    r.cpu().d[0] = 1;
    r.cpu().d[1] = 11;
    r.cpu().d[2] = 198;
    r.cpu().d[3] = 98;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);
    CHECK_EQ(screen_pixel(r, screen, 150, 120), 0u);

    r.cpu().a[0] = win_b;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK_EQ(screen_pixel(r, screen, 150, 120), 3u);
}

void depth_gadget_repaints() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_DEPTHGADGET, 0, 0, 0);
    const u32 win_a = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 100, 80, 200, 100, WFLG_DEPTHGADGET, 0, 0, 0);
    const u32 win_b = open_win(r, kNewWindow);
    CHECK(win_a != 0 && win_b != 0);

    const u32 rp_a = r.get32(win_a + wd_RPort);
    r.cpu().a[1] = rp_a;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp_a;
    r.cpu().d[0] = 1;
    r.cpu().d[1] = 11;
    r.cpu().d[2] = 198;
    r.cpu().d[3] = 98;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);
    CHECK_EQ(screen_pixel(r, screen, 150, 120), 0u);

    r.intuition.window_to_front(win_a);
    CHECK_EQ(screen_pixel(r, screen, 150, 120), 3u);

    r.intuition.window_to_back(win_a);
    CHECK_EQ(screen_pixel(r, screen, 150, 120), 0u);
}

// The screen's Layer_Info lists its windows' layers front to back, as
// WhichLayer and programs walking ly_back read them, and follows the
// windows as they change depth, open and close.
void screen_layer_info_follows_window_depth() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 info = screen + sc_LayerInfo;
    CHECK_EQ(r.get32(info + li_top_layer), 0u);

    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_DEPTHGADGET, 0, 0, 0);
    const u32 win_a = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 100, 80, 200, 100, WFLG_DEPTHGADGET, 0, 0, 0);
    const u32 win_b = open_win(r, kNewWindow);
    CHECK(win_a != 0 && win_b != 0);
    const u32 layer_a = r.get32(win_a + wd_WLayer);
    const u32 layer_b = r.get32(win_b + wd_WLayer);
    CHECK_EQ(r.get32(info + li_top_layer), layer_b);
    CHECK_EQ(r.get32(layer_b + ly_front), 0u);
    CHECK_EQ(r.get32(layer_b + ly_back), layer_a);
    CHECK_EQ(r.get32(layer_a + ly_front), layer_b);
    CHECK_EQ(r.get32(layer_a + ly_back), 0u);

    r.cpu().a[0] = win_a;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::WindowToFront), ExitReason::Halt);
    CHECK_EQ(r.get32(info + li_top_layer), layer_a);
    CHECK_EQ(r.get32(layer_a + ly_front), 0u);
    CHECK_EQ(r.get32(layer_a + ly_back), layer_b);
    CHECK_EQ(r.get32(layer_b + ly_front), layer_a);
    CHECK_EQ(r.get32(layer_b + ly_back), 0u);

    // A GimmeZeroZero window's inner layer lies in front of its border
    // layer.
    put_new_window(r, kNewWindow, 20, 30, 120, 80, WFLG_GIMMEZEROZERO, 0, 0, 0);
    const u32 win_g = open_win(r, kNewWindow);
    CHECK(win_g != 0);
    const u32 inner_g = r.get32(win_g + wd_WLayer);
    const u32 rp_g = r.get32(win_g + wd_BorderRPort);
    CHECK(rp_g != 0);
    const u32 outer_g = r.get32(rp_g + rp_Layer);
    CHECK(outer_g != inner_g);
    CHECK_EQ(r.get32(info + li_top_layer), inner_g);
    CHECK_EQ(r.get32(inner_g + ly_back), outer_g);
    CHECK_EQ(r.get32(outer_g + ly_front), inner_g);
    CHECK_EQ(r.get32(outer_g + ly_back), layer_a);
    CHECK_EQ(r.get32(layer_a + ly_front), outer_g);

    r.cpu().a[0] = win_g;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    r.cpu().a[0] = win_a;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK_EQ(r.get32(info + li_top_layer), layer_b);
    CHECK_EQ(r.get32(layer_b + ly_front), 0u);
    CHECK_EQ(r.get32(layer_b + ly_back), 0u);
    r.cpu().a[0] = win_b;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK_EQ(r.get32(info + li_top_layer), 0u);
}

void screen_bar_survives_window_close() {
    GfxRig r;
    r.str(kTitle, "Workbench");
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, kTitle);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const std::vector<u8> before = screen_planes(r, screen);

    put_new_window(r, kNewWindow, 0, 0, 200, 60, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK(screen_planes(r, screen) != before);

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK(screen_planes(r, screen) == before);
}

void batch_composes_once() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);

    r.refreshes.clear();
    r.refreshed_screens.clear();
    r.intuition.begin_batch();
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    for (u32 i = 0; i < 10; ++i) {
        r.cpu().a[1] = rp;
        r.cpu().d[0] = 5 + i * 4;
        r.cpu().d[1] = 15 + i * 2;
        r.cpu().d[2] = 8 + i * 4;
        r.cpu().d[3] = 18 + i * 2;
        CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);
    }
    CHECK_EQ(r.refreshes.size(), 0u);
    r.intuition.end_batch();
    CHECK_EQ(r.refreshes.size(), 1u);
    CHECK_EQ(r.refreshed_screens[0], screen);
    CHECK_EQ(r.refreshes[0].x0, 55);
    CHECK_EQ(r.refreshes[0].y0, 75);
    CHECK_EQ(r.refreshes[0].x1, 94);
    CHECK_EQ(r.refreshes[0].y1, 96);
}

void size_gadget_sets_right_border() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_SIZEGADGET, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get8(window + wd_BorderRight), 14u);
    CHECK_EQ(r.get8(window + wd_BorderBottom), 2u);
    // The size image fills the corner of the two borders: its raised edge,
    // the dark corner and the light box inside it.
    CHECK_EQ(window_pixel(r, window, 186, 86), 2u);
    CHECK_EQ(window_pixel(r, window, 199, 99), 1u);
    CHECK_EQ(window_pixel(r, window, 196, 96), 0u);
    CHECK_EQ(window_pixel(r, window, 195, 90), 1u);
    CHECK_EQ(window_pixel(r, window, 190, 95), 1u);
    CHECK_EQ(window_pixel(r, window, 194, 94), 2u);
    // The sunken edge round the inside runs along the right border.
    CHECK_EQ(window_pixel(r, window, 186, 50), 2u);
    CHECK_EQ(window_pixel(r, window, 185, 50), 0u);
    CHECK_EQ(screen_pixel(r, screen, 245, 155), 1u);
    CHECK_EQ(screen_pixel(r, screen, 244, 154), 2u);
}

void size_bbottom_sets_bottom_border() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_SIZEGADGET | WFLG_SIZEBBOTTOM, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get8(window + wd_BorderBottom), 14u);
    CHECK_EQ(r.get8(window + wd_BorderRight), 2u);
    CHECK_EQ(window_pixel(r, window, 100, 86), 2u);
    CHECK_EQ(window_pixel(r, window, 100, 85), 0u);
}

void limits_zero_mean_initial() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get16(window + wd_MinWidth), 200u);
    CHECK_EQ(r.get16(window + wd_MaxWidth), 200u);
    CHECK_EQ(r.get16(window + wd_MinHeight), 100u);
    CHECK_EQ(r.get16(window + wd_MaxHeight), 100u);
}

void limits_ffff_mean_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put16(kNewWindow + nw_MaxWidth, 0xFFFF);
    r.put16(kNewWindow + nw_MaxHeight, 0xFFFF);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get16(window + wd_MaxWidth), 640u);
    CHECK_EQ(r.get16(window + wd_MaxHeight), 400u);
    const u32 rp = r.get32(window + wd_RPort);
    const u32 win_bm = r.get32(rp + rp_BitMap);
    CHECK_EQ(r.get16(win_bm + bm_BytesPerRow), 80u);
}

void limits_clamp_to_floor() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put16(kNewWindow + nw_MinWidth, 5);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get16(window + wd_MinWidth), 40u);
}

void tags_set_gadgets_and_limits() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 tags = r.tags(
        kTagList, {{WA_Left, 50}, {WA_Top, 60}, {WA_Width, 200}, {WA_Height, 100},
                   {WA_SizeGadget, 1}, {WA_DragBar, 1}, {WA_MinWidth, 100},
                   {WA_MaxWidth, ~0u}, {TAG_DONE, 0}});
    const u32 window = open_win_tags(r, 0, tags);
    CHECK(window != 0);
    const u32 flags = r.get32(window + wd_Flags);
    CHECK((flags & WFLG_SIZEGADGET) != 0);
    CHECK((flags & WFLG_DRAGBAR) != 0);
    CHECK_EQ(r.get16(window + wd_MinWidth), 100u);
    CHECK_EQ(r.get16(window + wd_MaxWidth), 640u);
}

// A window at (200,100) 240x160 on a fresh 640x400 screen with the given
// flags, IDCMP and limits; returns the window.
u32 open_drag_window(GfxRig& r, u32 flags, u32 idcmp, u32 min_w, u32 min_h, u32 max_w,
                     u32 max_h) {
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 200, 100, 240, 160, flags, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, idcmp);
    r.put16(kNewWindow + nw_MinWidth, min_w);
    r.put16(kNewWindow + nw_MinHeight, min_h);
    r.put16(kNewWindow + nw_MaxWidth, max_w);
    r.put16(kNewWindow + nw_MaxHeight, max_h);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    return window;
}

void press(GfxRig& r, i32 x, i32 y) {
    r.intuition.pointer_event(x, y, kMouseLeft, kMouseLeft, 0, false);
}

void move_to(GfxRig& r, i32 x, i32 y) {
    r.intuition.pointer_event(x, y, kMouseLeft, 0, 0, true);
}

void release(GfxRig& r, i32 x, i32 y) {
    r.intuition.pointer_event(x, y, 0, 0, kMouseLeft, false);
}

// The IDCMP classes queued on the window's port, in order, replying to none.
std::vector<u32> queued_classes(GfxRig& r, u32 window, std::vector<u32>* messages = nullptr) {
    std::vector<u32> classes;
    const u32 port = r.get32(window + wd_UserPort);
    for (u32 i = 0; i < 64; ++i) {
        const u32 msg = get_msg(r, port);
        if (msg == 0) {
            break;
        }
        classes.push_back(r.get32(msg + im_Class));
        if (messages != nullptr) {
            messages->push_back(msg);
        }
    }
    return classes;
}

void drag_moves_window() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_DRAGBAR, 0, 0, 0, 0, 0);
    const u32 screen = r.get32(window + wd_WScreen);
    press(r, 220, 105);
    move_to(r, 270, 125);
    release(r, 270, 125);
    CHECK_EQ(r.get16(window + wd_LeftEdge), 250u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 120u);
    const u32 layer = r.get32(window + wd_WLayer);
    CHECK_EQ(r.get16(layer + ly_MinX), 250u);
    CHECK_EQ(r.get16(layer + ly_MaxY), 279u);
    // The active title bar (FILLPEN, 3, inside the frame) is now at y 121..133.
    CHECK_EQ(screen_pixel(r, screen, 300, 125), 3u);
    CHECK_EQ(screen_pixel(r, screen, 300, 120), 2u);
    for (i32 y = 100; y < 120; ++y) {
        for (i32 x = 200; x < 250; ++x) {
            CHECK_EQ(screen_pixel(r, screen, x, y), 0u);
        }
    }
}

void drag_clamps_to_screen() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_DRAGBAR, 0, 0, 0, 0, 0);
    press(r, 220, 105);
    move_to(r, -50, -50);
    CHECK_EQ(r.get16(window + wd_LeftEdge), 0u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 0u);
    move_to(r, 2000, 2000);
    release(r, 2000, 2000);
    CHECK_EQ(r.get16(window + wd_LeftEdge), 400u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 240u);
}

void drag_under_other_window_keeps_order() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    put_new_window(r, kNewWindow, 20, 20, 100, 60, WFLG_DRAGBAR, 0, 0, 0);
    const u32 back = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 300, 200, 200, 100, 0, 0, 0, 0);
    const u32 front = open_win(r, kNewWindow);
    CHECK(back != 0 && front != 0);
    const u32 rp = r.get32(back + wd_RPort);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 1;
    r.cpu().d[1] = 11;
    r.cpu().d[2] = 98;
    r.cpu().d[3] = 58;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);
    // Drag the back window so that its interior overlaps the front one.
    press(r, 50, 25);
    move_to(r, 320, 215);
    release(r, 320, 215);
    CHECK_EQ(r.get16(back + wd_LeftEdge), 290u);
    // Overlap: the front window's interior, pen 0.
    CHECK_EQ(screen_pixel(r, screen, 330, 240), 0u);
    // Outside the front window: the back window's pen 3.
    CHECK_EQ(screen_pixel(r, screen, 295, 240), 3u);
}

void resize_grows_and_clears() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_SIZEGADGET, 0, 0, 0, 0xFFFF, 0xFFFF);
    const u32 screen = r.get32(window + wd_WScreen);
    // Mark the interior next to the old right border.
    const u32 rp = r.get32(window + wd_RPort);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 1;
    r.cpu().d[1] = 11;
    r.cpu().d[2] = 228;
    r.cpu().d[3] = 148;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);
    press(r, 435, 255);
    move_to(r, 475, 285);
    release(r, 475, 285);
    CHECK_EQ(r.get16(window + wd_Width), 280u);
    CHECK_EQ(r.get16(window + wd_Height), 190u);
    // The kept interior keeps its pixels, the new area and the old border
    // strips are cleared.
    CHECK_EQ(window_pixel(r, window, 100, 100), 3u);
    CHECK_EQ(window_pixel(r, window, 232, 100), 0u);
    CHECK_EQ(window_pixel(r, window, 250, 170), 0u);
    CHECK_EQ(window_pixel(r, window, 100, 155), 0u);
    // The size image at the new corner, in the window and on screen: the
    // fill pen of the active window round the dark corner and light box.
    CHECK_EQ(window_pixel(r, window, 276, 186), 3u);
    CHECK_EQ(window_pixel(r, window, 275, 185), 1u);
    CHECK_EQ(window_pixel(r, window, 274, 184), 2u);
    CHECK_EQ(screen_pixel(r, screen, 476, 286), 3u);
    // The old gadget position is interior now.
    CHECK_EQ(screen_pixel(r, screen, 435, 255), 0u);
}

void resize_clamps_to_limits() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_SIZEGADGET, 0, 100, 50, 0xFFFF, 0xFFFF);
    press(r, 435, 255);
    move_to(r, 200, 100);
    CHECK_EQ(r.get16(window + wd_Width), 100u);
    CHECK_EQ(r.get16(window + wd_Height), 50u);
    move_to(r, 900, 900);
    release(r, 900, 900);
    CHECK_EQ(r.get16(window + wd_Width), 440u);
    CHECK_EQ(r.get16(window + wd_Height), 300u);
}

void window_limits_set_and_report_limits() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_SIZEGADGET, 0, 0, 0, 0xFFFF, 0xFFFF);
    r.cpu().a[0] = window;
    r.cpu().d[0] = 100;
    r.cpu().d[1] = 50;
    r.cpu().d[2] = 300;
    r.cpu().d[3] = 200;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::WindowLimits), 1u);
    CHECK_EQ(r.get16(window + wd_MinWidth), 100u);
    CHECK_EQ(r.get16(window + wd_MinHeight), 50u);
    CHECK_EQ(r.get16(window + wd_MaxWidth), 300u);
    CHECK_EQ(r.get16(window + wd_MaxHeight), 200u);

    // Zero leaves that limit as it was.
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = 0;
    r.cpu().d[3] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::WindowLimits), 1u);
    CHECK_EQ(r.get16(window + wd_MinWidth), 100u);
    CHECK_EQ(r.get16(window + wd_MinHeight), 50u);
    CHECK_EQ(r.get16(window + wd_MaxWidth), 300u);
    CHECK_EQ(r.get16(window + wd_MaxHeight), 200u);

    // A minimum over the window's width and a maximum under its height are
    // left out; the minimum height asked for with them is still set.
    r.cpu().d[0] = 400;
    r.cpu().d[1] = 60;
    r.cpu().d[2] = 0;
    r.cpu().d[3] = 100;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::WindowLimits), 0u);
    CHECK_EQ(r.get16(window + wd_MinWidth), 100u);
    CHECK_EQ(r.get16(window + wd_MinHeight), 60u);
    CHECK_EQ(r.get16(window + wd_MaxWidth), 300u);
    CHECK_EQ(r.get16(window + wd_MaxHeight), 200u);

    // A resize drag afterwards stops at the new limits.
    press(r, 435, 255);
    move_to(r, 200, 100);
    CHECK_EQ(r.get16(window + wd_Width), 100u);
    CHECK_EQ(r.get16(window + wd_Height), 60u);
    move_to(r, 900, 900);
    release(r, 900, 900);
    CHECK_EQ(r.get16(window + wd_Width), 300u);
    CHECK_EQ(r.get16(window + wd_Height), 200u);
}

void newsize_coalesced_and_final_on_release() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_SIZEGADGET, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW,
                                        0, 0, 0xFFFF, 0xFFFF);
    press(r, 435, 255);
    for (i32 i = 1; i <= 5; ++i) {
        move_to(r, 435 + i * 4, 255 + i * 2);
    }
    std::vector<u32> messages;
    std::vector<u32> classes = queued_classes(r, window, &messages);
    CHECK_EQ(classes.size(), 1u);
    CHECK_EQ(classes.size() > 0 ? classes[0] : 0u, IDCMP_NEWSIZE);
    // Replying frees the slot; a further step posts again.
    for (u32 msg : messages) {
        reply_msg(r, msg);
    }
    move_to(r, 460, 270);
    classes = queued_classes(r, window, &messages);
    CHECK_EQ(classes.size(), 1u);
    // Not replied: steps and the release post no NEWSIZE, only CHANGEWINDOW.
    const u32 pending = messages.back();
    move_to(r, 470, 275);
    move_to(r, 480, 280);
    CHECK_EQ(queued_classes(r, window).size(), 0u);
    release(r, 480, 280);
    classes = queued_classes(r, window);
    CHECK_EQ(classes.size(), 1u);
    CHECK_EQ(classes.size() > 0 ? classes[0] : 0u, IDCMP_CHANGEWINDOW);
    CHECK_EQ(r.get16(window + wd_Width), 285u);
    CHECK_EQ(r.get16(window + wd_Height), 185u);
    // The reply to the stale NEWSIZE brings the final size.
    reply_msg(r, pending);
    classes = queued_classes(r, window);
    CHECK_EQ(classes.size(), 1u);
    CHECK_EQ(classes.size() > 0 ? classes[0] : 0u, IDCMP_NEWSIZE);
}

// A guest that never replies keeps one NEWSIZE and one CHANGEWINDOW per
// gesture at most: 100 gestures do not use up the message pool.
void unreplied_resizes_do_not_exhaust_messages() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_SIZEGADGET, IDCMP_NEWSIZE, 0, 0, 0xFFFF,
                                        0xFFFF);
    for (i32 i = 0; i < 100; ++i) {
        const i32 grow = (i % 2 == 0) ? 10 : -10;
        const i32 right = 200 + static_cast<i32>(r.get16(window + wd_Width)) - 1;
        const i32 bottom = 100 + static_cast<i32>(r.get16(window + wd_Height)) - 1;
        press(r, right - 4, bottom - 4);
        move_to(r, right - 4 + grow, bottom - 4 + grow);
        release(r, right - 4 + grow, bottom - 4 + grow);
    }
    CHECK_EQ(r.intuition.dropped_messages(), 0u);
    CHECK_EQ(queued_classes(r, window).size(), 1u);
}

void move_posts_changewindow_only() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_DRAGBAR, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW, 0,
                                        0, 0, 0);
    press(r, 220, 105);
    move_to(r, 230, 115);
    release(r, 230, 115);
    const std::vector<u32> classes = queued_classes(r, window);
    CHECK_EQ(classes.size(), 1u);
    CHECK_EQ(classes.size() > 0 ? classes[0] : 0u, IDCMP_CHANGEWINDOW);
}

void drag_press_is_not_selectdown() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_DRAGBAR | WFLG_REPORTMOUSE,
                                        IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE, 0, 0, 0, 0);
    press(r, 220, 105);
    move_to(r, 240, 110);
    release(r, 240, 110);
    CHECK_EQ(queued_classes(r, window).size(), 0u);
    // A press in the interior is still a SELECTDOWN.
    press(r, 300, 200);
    const std::vector<u32> classes = queued_classes(r, window);
    CHECK_EQ(classes.size(), 1u);
    CHECK_EQ(classes.size() > 0 ? classes[0] : 0u, IDCMP_MOUSEBUTTONS);
}

u32 g_hook_calls = 0;
u32 g_hook_window = 0;

void count_hook(void* ctx, u32 window) {
    CHECK(ctx == &g_hook_calls);
    g_hook_window = window;
    ++g_hook_calls;
}

void size_hook_called_per_step() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_SIZEGADGET, 0, 0, 0, 0xFFFF, 0xFFFF);
    g_hook_calls = 0;
    r.intuition.set_size_hook(window, &count_hook, &g_hook_calls);
    r.intuition.size_window_to(window, 300, 200);
    r.intuition.size_window_to(window, 300, 200);
    r.intuition.size_window_to(window, 250, 180);
    CHECK_EQ(g_hook_calls, 2u);
    CHECK_EQ(g_hook_window, window);
}

// A window that asks for no messages, as the shell's, hears its close
// gadget through the close hook, and only a release over the box counts.
void close_hook_hears_the_close_gadget() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_CLOSEGADGET, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    g_hook_calls = 0;
    g_hook_window = 0;
    r.intuition.set_close_hook(window, &count_hook, &g_hook_calls);
    const Rect box = Intuition::close_box_rect(50, 60);
    r.intuition.pointer_event(box.x0 + 2, box.y0 + 2, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(box.x1 + 30, box.y1 + 30, 0, 0, kMouseLeft, false);
    CHECK_EQ(g_hook_calls, 0u);
    r.intuition.pointer_event(box.x0 + 2, box.y0 + 2, kMouseLeft, kMouseLeft, 0, false);
    CHECK_EQ(g_hook_calls, 0u);
    r.intuition.pointer_event(box.x1 - 1, box.y1 - 1, 0, 0, kMouseLeft, false);
    CHECK_EQ(g_hook_calls, 1u);
    CHECK_EQ(g_hook_window, window);
}

void close_during_drag_ends_drag() {
    GfxRig r;
    const u32 window = open_drag_window(r, WFLG_DRAGBAR, 0, 0, 0, 0, 0);
    press(r, 220, 105);
    move_to(r, 230, 110);
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    move_to(r, 260, 130);
    release(r, 260, 130);
    // A new window where the old one was: a move without a press drags
    // nothing.
    put_new_window(r, kNewWindow, 200, 100, 240, 160, WFLG_DRAGBAR, 0, 0, 0);
    const u32 again = open_win(r, kNewWindow);
    CHECK(again != 0);
    move_to(r, 300, 300);
    CHECK_EQ(r.get16(again + wd_LeftEdge), 200u);
}

// A gadget in the left border makes the border wide enough for it, and the
// frame and the inner area follow the wider border. A gadget placed from
// the right edge, or no gadget at all, leaves the default border.
void a_left_border_gadget_widens_the_window_border() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(gad != 0);
    put_gadget(r, gad, 0, 4, 17, 8, 50, GFLG_GADGIMAGE | GFLG_GADGHNONE, GACT_LEFTBORDER,
               GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get8(window + wd_BorderLeft), 14u);
    // The inner line of the frame is at the new border and the interior
    // starts past it.
    CHECK_EQ(window_pixel(r, window, 12, 40), 3u);
    CHECK_EQ(window_pixel(r, window, 13, 40), 1u);
    CHECK_EQ(window_pixel(r, window, 14, 40), 0u);

    put_gadget(r, gad, 0, 4, 17, 8, 50, GFLG_GADGIMAGE | GFLG_GADGHNONE | GFLG_RELRIGHT,
               GACT_LEFTBORDER, GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 300, 60, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 right = open_win(r, kNewWindow);
    CHECK_EQ(r.get8(right + wd_BorderLeft), 2u);

    put_new_window(r, kNewWindow, 50, 200, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    const u32 plain = open_win(r, kNewWindow);
    CHECK_EQ(r.get8(plain + wd_BorderLeft), 2u);
    CHECK_EQ(window_pixel(r, plain, 1, 40), 1u);
    CHECK_EQ(window_pixel(r, plain, 2, 40), 0u);

    for (const u32 close : {window, right, plain}) {
        r.cpu().a[0] = close;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    }
    r.exec.raw_free(gad, Gadget_SIZEOF);
}

// A gadget in the top border makes the border tall enough for it, and the
// frame and the inner area follow the taller border. A gadget inside the
// bar, or placed from the bottom edge, leaves the default border.
void a_top_border_gadget_deepens_the_window_border() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 bar = r.get8(screen + sc_BarHeight);
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(gad != 0);
    put_gadget(r, gad, 0, 4, bar + 3, 20, 20, GFLG_GADGIMAGE | GFLG_GADGHNONE,
               GACT_TOPBORDER, GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get8(window + wd_BorderTop), bar + 25);
    // The strip is in the fill pen while the window is active, the inner
    // line below it in the shadow pen, and the interior past them.
    CHECK_EQ(window_pixel(r, window, 40, bar + 5), 3u);
    CHECK_EQ(window_pixel(r, window, 40, bar + 24), 1u);
    CHECK_EQ(window_pixel(r, window, 40, bar + 25), 0u);

    put_gadget(r, gad, 0, 4, 2, 20, 10, GFLG_GADGIMAGE | GFLG_GADGHNONE, GACT_TOPBORDER,
               GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 300, 60, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 inside = open_win(r, kNewWindow);
    CHECK_EQ(r.get8(inside + wd_BorderTop), bar + 1);

    put_gadget(r, gad, 0, 4, bar + 3, 20, 20,
               GFLG_GADGIMAGE | GFLG_GADGHNONE | GFLG_RELBOTTOM, GACT_TOPBORDER,
               GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 200, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 bottom = open_win(r, kNewWindow);
    CHECK_EQ(r.get8(bottom + wd_BorderTop), bar + 1);

    for (const u32 close : {window, inside, bottom}) {
        r.cpu().a[0] = close;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    }
    r.exec.raw_free(gad, Gadget_SIZEOF);
}

constexpr u32 kProp1 = kData + 0x700;
constexpr u32 kGad1 = kData + 0x740;
constexpr u32 kProp2 = kData + 0x780;
constexpr u32 kGad2 = kData + 0x7C0;
constexpr u32 kProp3 = kData + 0x800;
constexpr u32 kGad3 = kData + 0x840;
constexpr u32 kProp4 = kData + 0x880;
constexpr u32 kGad4 = kData + 0x8C0;

GfxRig* g_rig_for_render = nullptr;
u32 g_renders = 0;
u32 g_rendered_flags = 0;

bool count_render(void*, u32, u32, u32 gadget) {
    ++g_renders;
    g_rendered_flags = g_rig_for_render->get16(gadget + gg_Flags);
    return true;
}

void a_boolean_gadget_reports_its_release() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(gad != 0);
    put_gadget(r, gad, 0, 20, 20, 40, 14, GFLG_GADGHCOMP, GACT_RELVERIFY | GACT_IMMEDIATE,
               GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP | IDCMP_GADGETDOWN);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);
    const u32 rp = r.get32(window + wd_RPort);
    r.put8(rp + rp_FgPen, 2);
    r.put8(rp + rp_DrawMode, JAM2);
    const u32 plain = window_pixel(r, window, 25, 25);

    // Pressed: selected, its box complemented, GADGETDOWN for IMMEDIATE.
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETDOWN);
    CHECK_EQ(r.get32(msg + im_IAddress), gad);
    reply_msg(r, msg);
    CHECK_EQ(r.get16(gad + gg_Flags) & GFLG_SELECTED, GFLG_SELECTED);
    CHECK_EQ(window_pixel(r, window, 25, 25), ~plain & 3u);
    CHECK_EQ(r.get8(rp + rp_FgPen), 2u);
    CHECK_EQ(r.get8(rp + rp_DrawMode), JAM2);

    // Let go over it: GADGETUP, and the box as it was.
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETUP);
    CHECK_EQ(r.get32(msg + im_IAddress), gad);
    reply_msg(r, msg);
    CHECK_EQ(r.get16(gad + gg_Flags) & GFLG_SELECTED, 0u);
    CHECK_EQ(window_pixel(r, window, 25, 25), plain);

    // Let go away from it: no GADGETUP.
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    reply_msg(r, get_msg(r, port));
    r.intuition.pointer_event(200, 120, 1, 0, 0, true);
    r.intuition.pointer_event(200, 120, 0, 0, 1, false);
    CHECK_EQ(get_msg(r, port), 0u);
    CHECK_EQ(r.get16(gad + gg_Flags) & GFLG_SELECTED, 0u);
    CHECK_EQ(window_pixel(r, window, 25, 25), plain);

    // A disabled gadget takes no clicks.
    r.put16(gad + gg_Flags, GFLG_GADGHCOMP | GFLG_DISABLED);
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    CHECK_EQ(get_msg(r, port), 0u);

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    r.exec.raw_free(gad, Gadget_SIZEOF);
}

// A program's boolean gadget with GACT_TOGGLESELECT turns over at each press,
// before its GADGETDOWN, and stays so when let go over itself. Let go
// elsewhere with GACT_RELVERIFY it is as it was before, and reports nothing.
void a_toggle_gadget_keeps_its_state() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(gad != 0);
    put_gadget(r, gad, 0, 20, 20, 40, 14, GFLG_GADGHCOMP,
               GACT_RELVERIFY | GACT_IMMEDIATE | GACT_TOGGLESELECT, GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP | IDCMP_GADGETDOWN);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);
    const u32 plain = window_pixel(r, window, 25, 25);
    const auto selected = [&] { return (r.get16(gad + gg_Flags) & GFLG_SELECTED) != 0; };
    const auto stands = [&](bool on) {
        CHECK_EQ(selected(), on);
        CHECK_EQ(window_pixel(r, window, 25, 25), on ? ~plain & 3u : plain);
    };
    const auto reports = [&](u32 idcmp) {
        const u32 msg = get_msg(r, port);
        CHECK(msg != 0);
        CHECK_EQ(r.get32(msg + im_Class), idcmp);
        CHECK_EQ(r.get32(msg + im_IAddress), gad);
        reply_msg(r, msg);
    };
    for (const bool on : {true, false, true}) {
        r.intuition.pointer_event(75, 75, 1, 1, 0, true);
        stands(on);
        reports(IDCMP_GADGETDOWN);
        r.intuition.pointer_event(75, 75, 0, 0, 1, false);
        stands(on);
        reports(IDCMP_GADGETUP);
    }
    for (const bool before : {true, false}) {
        stands(before);
        r.intuition.pointer_event(75, 75, 1, 1, 0, true);
        stands(!before);
        reports(IDCMP_GADGETDOWN);
        r.intuition.pointer_event(200, 120, 1, 0, 0, true);
        r.intuition.pointer_event(200, 120, 0, 0, 1, false);
        stands(before);
        CHECK_EQ(get_msg(r, port), 0u);
        if (before) {
            r.intuition.pointer_event(75, 75, 1, 1, 0, true);
            r.intuition.pointer_event(75, 75, 0, 0, 1, false);
            reports(IDCMP_GADGETDOWN);
            reports(IDCMP_GADGETUP);
        }
    }

    // Without GACT_RELVERIFY or GACT_IMMEDIATE it only turns over.
    r.put16(gad + gg_Activation, GACT_TOGGLESELECT);
    for (const bool on : {true, false}) {
        r.intuition.pointer_event(75, 75, 1, 1, 0, true);
        r.intuition.pointer_event(75, 75, 0, 0, 1, false);
        stands(on);
        CHECK_EQ(get_msg(r, port), 0u);
    }

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    r.exec.raw_free(gad, Gadget_SIZEOF);
}

void a_gadtools_gadget_is_drawn_by_its_renderer() {
    GfxRig r;
    g_rig_for_render = &r;
    g_renders = 0;
    r.intuition.set_gadget_renderer(&count_render, nullptr);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gad, 0, 20, 20, 40, 14, GFLG_GADGHNONE, GACT_RELVERIFY,
               GTYP_GADTOOLS | GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    CHECK_EQ(g_renders, 1u);  // drawn as the window opened

    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    CHECK_EQ(g_renders, 2u);
    CHECK_EQ(g_rendered_flags & GFLG_SELECTED, GFLG_SELECTED);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    CHECK_EQ(g_renders, 3u);
    CHECK_EQ(g_rendered_flags & GFLG_SELECTED, 0u);
    const u32 msg = get_msg(r, r.get32(window + wd_UserPort));
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETUP);
    reply_msg(r, msg);
    CHECK(!logged("intuition: gadget type"));

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    r.exec.raw_free(gad, Gadget_SIZEOF);
    r.intuition.set_gadget_renderer(nullptr, nullptr);
    g_rig_for_render = nullptr;
}

void inner_size_tags_size_the_window_around_its_inside() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 tags = r.tags(kTagList, {{WA_Left, 10}, {WA_Top, 20}, {WA_InnerWidth, 150},
                                       {WA_InnerHeight, 60}, {WA_DragBar, 1},
                                       {WA_CloseGadget, 1}, {TAG_DONE, 0}});
    const u32 window = open_win_tags(r, 0, tags);
    CHECK(window != 0);
    const u32 left = r.get8(window + wd_BorderLeft);
    const u32 right = r.get8(window + wd_BorderRight);
    const u32 top = r.get8(window + wd_BorderTop);
    const u32 bottom = r.get8(window + wd_BorderBottom);
    CHECK_EQ(r.get16(window + wd_Width), 150 + left + right);
    CHECK_EQ(r.get16(window + wd_Height), 60 + top + bottom);
}

void open_window_links_and_draws_prop_gadget() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 prop = r.exec.raw_alloc(PropInfo_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(gad != 0 && prop != 0);
    put_prop_info(r, prop, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_gadget(r, gad, 0, 20, 20, 16, 60, 0, 0, GTYP_PROPGADGET, prop);
    const u32 before_open = avail_mem(r);

    put_new_window(r, kNewWindow, 50, 50, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_FirstGadget), gad);

    // Container frame at (20,20)..(35,79), sunken: SHADOWPEN (1) above and left,
    // SHINEPEN (2) below and right.
    CHECK_EQ(window_pixel(r, window, 20, 20), 1u);
    CHECK_EQ(window_pixel(r, window, 35, 20), 2u);
    CHECK_EQ(window_pixel(r, window, 20, 79), 1u);
    CHECK_EQ(window_pixel(r, window, 35, 79), 2u);
    // Knob at top (inner 21..34 x 21..78, height = 58 * 0x4000 / 0xFFFF = 14 -> y 21..34):
    // raised, SHINEPEN above and left and SHADOWPEN below and right, round BACKGROUNDPEN (0).
    CHECK_EQ(window_pixel(r, window, 21, 21), 2u);
    CHECK_EQ(window_pixel(r, window, 25, 21), 2u);
    CHECK_EQ(window_pixel(r, window, 34, 25), 1u);
    CHECK_EQ(window_pixel(r, window, 25, 34), 1u);
    CHECK_EQ(window_pixel(r, window, 23, 23), 0u);
    CHECK_EQ(window_pixel(r, window, 32, 32), 0u);
    CHECK_EQ(screen_pixel(r, screen, 71, 71), 2u);
    // Container interior below knob is pen 0.
    CHECK_EQ(window_pixel(r, window, 25, 40), 0u);
    CHECK_EQ(window_pixel(r, window, 25, 78), 0u);

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK_EQ(r.get32(window + wd_FirstGadget), 0u);
    CHECK_EQ(avail_mem(r), before_open);
    CHECK_EQ(r.get16(gad + gg_GadgetType), GTYP_PROPGADGET);
    CHECK_EQ(r.get16(prop + pi_VertBody), MAXBODY / 4);
    r.exec.raw_free(prop, PropInfo_SIZEOF);
    r.exec.raw_free(gad, Gadget_SIZEOF);
}

void wa_gadgets_tag_links_list() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 2);
    put_prop_info(r, kProp2, AUTOKNOB | FREEHORIZ, 0, 0, MAXBODY / 2, MAXBODY);
    put_gadget(r, kGad1, kGad2, 10, 15, 12, 40, 0, 0, GTYP_PROPGADGET, kProp1);
    put_gadget(r, kGad2, 0, 40, 15, 60, 12, 0, 0, GTYP_PROPGADGET, kProp2);

    const u32 tags = r.tags(kTagList, {{WA_Left, 20}, {WA_Top, 30}, {WA_Width, 160},
                                       {WA_Height, 80}, {WA_Gadgets, kGad1}, {TAG_DONE, 0}});
    const u32 window = open_win_tags(r, 0, tags);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_FirstGadget), kGad1);
    CHECK_EQ(r.get32(kGad1 + gg_NextGadget), kGad2);
    CHECK_EQ(r.get32(kGad2 + gg_NextGadget), 0u);
    CHECK_EQ(window_pixel(r, window, 11, 16), 2u);
    CHECK_EQ(window_pixel(r, window, 41, 16), 2u);
}

void add_and_remove_glist_positions() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 20, 20, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 2);
    put_prop_info(r, kProp2, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 2);
    put_prop_info(r, kProp3, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 2);
    put_prop_info(r, kProp4, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 2);
    put_gadget(r, kGad1, kGad2, 10, 15, 10, 30, 0, 0, GTYP_PROPGADGET, kProp1);
    put_gadget(r, kGad2, 0, 30, 15, 10, 30, 0, 0, GTYP_PROPGADGET, kProp2);
    put_gadget(r, kGad3, 0, 50, 15, 10, 30, 0, 0, GTYP_PROPGADGET, kProp3);
    put_gadget(r, kGad4, 0, 70, 15, 10, 30, 0, 0, GTYP_PROPGADGET, kProp4);

    // Add only 1 gadget from kGad1 (ignoring kGad2 link).
    CHECK_EQ(r.intuition.add_glist(window, kGad1, -1, 1), 0u);
    CHECK_EQ(r.get32(kGad1 + gg_NextGadget), 0u);
    CHECK_EQ(r.intuition.add_glist(window, kGad2, -1, 1), 1u);
    CHECK_EQ(r.intuition.add_glist(window, kGad3, 0, 1), 0u);
    CHECK_EQ(r.intuition.add_glist(window, kGad4, 1, 1), 1u);

    CHECK_EQ(r.get32(window + wd_FirstGadget), kGad3);
    CHECK_EQ(r.get32(kGad3 + gg_NextGadget), kGad4);
    CHECK_EQ(r.get32(kGad4 + gg_NextGadget), kGad1);
    CHECK_EQ(r.get32(kGad1 + gg_NextGadget), kGad2);
    CHECK_EQ(r.get32(kGad2 + gg_NextGadget), 0u);

    CHECK_EQ(r.intuition.remove_glist(window, kGad4, 1), 1u);
    CHECK_EQ(r.intuition.remove_glist(window, kGad4, 1), 0xFFFFFFFFu);
    CHECK_EQ(r.intuition.remove_glist(window, kGad1, 2), 1u);
    CHECK_EQ(r.get32(window + wd_FirstGadget), kGad3);
    CHECK_EQ(r.get32(kGad3 + gg_NextGadget), 0u);
    CHECK_EQ(r.intuition.remove_glist(window, kGad3, 1), 0u);
    CHECK_EQ(r.get32(window + wd_FirstGadget), 0u);

    // Re-link two gadgets at once with count -1.
    r.put32(kGad1 + gg_NextGadget, kGad2);
    r.put32(kGad2 + gg_NextGadget, 0);
    CHECK_EQ(r.intuition.add_glist(window, kGad1, -1, -1), 0u);
    CHECK_EQ(r.get32(window + wd_FirstGadget), kGad1);
    CHECK_EQ(r.get32(kGad1 + gg_NextGadget), kGad2);
}

// A long chain goes in and comes out whole, its links untouched.
void a_chain_of_a_hundred_gadgets_stays_whole() {
    constexpr u32 kCount = 100;
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 20, 20, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 gadgets = r.exec.raw_alloc(kCount * Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(gadgets != 0);
    const auto at = [&](u32 i) { return gadgets + i * Gadget_SIZEOF; };
    for (u32 i = 0; i < kCount; ++i) {
        put_gadget(r, at(i), i + 1 < kCount ? at(i + 1) : 0, 10, 15, 10, 10, 0, 0,
                   GTYP_BOOLGADGET, 0);
    }
    put_gadget(r, kGad1, 0, 30, 15, 10, 10, 0, 0, GTYP_BOOLGADGET, 0);
    CHECK_EQ(r.intuition.add_glist(window, kGad1, -1, 1), 0u);
    CHECK_EQ(r.intuition.add_glist(window, gadgets, 0, -1), 0u);
    for (u32 i = 0; i + 1 < kCount; ++i) {
        CHECK_EQ(r.get32(at(i) + gg_NextGadget), at(i + 1));
    }
    CHECK_EQ(r.get32(at(kCount - 1) + gg_NextGadget), kGad1);
    CHECK_EQ(r.intuition.remove_glist(window, kGad1, 1), kCount);
    CHECK_EQ(r.intuition.add_glist(window, kGad1, -1, 1), kCount);
    CHECK_EQ(r.intuition.remove_glist(window, gadgets, -1), 0u);
    CHECK_EQ(r.get32(window + wd_FirstGadget), 0u);
}

// A chain that goes round is refused, and the walks along one end.
void a_chain_that_goes_round_ends() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 20, 20, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    put_gadget(r, kGad1, kGad2, 10, 15, 10, 10, 0, 0, GTYP_BOOLGADGET, 0);
    put_gadget(r, kGad2, kGad3, 30, 15, 10, 10, 0, 0, GTYP_BOOLGADGET, 0);
    put_gadget(r, kGad3, kGad2, 50, 15, 10, 10, 0, 0, GTYP_BOOLGADGET, 0);
    CHECK_EQ(r.intuition.add_glist(window, kGad1, -1, -1), 0xFFFFFFFFu);
    CHECK_EQ(r.get32(window + wd_FirstGadget), 0u);
    CHECK_EQ(r.get32(kGad3 + gg_NextGadget), kGad2);

    // The program links its window's gadgets into a ring itself.
    r.put32(window + wd_FirstGadget, kGad1);
    r.intuition.refresh_glist(kGad1, window, -1);
    CHECK_EQ(r.intuition.remove_glist(window, kGad4, 1), 0xFFFFFFFFu);
    CHECK_EQ(r.intuition.remove_glist(window, kGad1, -1), 0xFFFFFFFFu);
    CHECK_EQ(r.intuition.add_glist(window, kGad4, -1, 1), 0xFFFFFFFFu);
    CHECK_EQ(r.get32(window + wd_FirstGadget), kGad1);
}

void new_modify_prop_moves_knob() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_gadget(r, kGad1, 0, 20, 20, 14, 50, 0, 0, GTYP_PROPGADGET, kProp1);
    put_new_window(r, kNewWindow, 50, 50, 160, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    // Initially knob is at top (inner y 21..68, knob_h = 11 -> y 21..31); its
    // top edge is SHINEPEN (2), its inside and the container's BACKGROUNDPEN (0).
    CHECK_EQ(window_pixel(r, window, 25, 21), 2u);
    CHECK_EQ(window_pixel(r, window, 25, 65), 0u);

    r.intuition.new_modify_prop(kGad1, window, AUTOKNOB | FREEVERT, 0, MAXPOT, MAXBODY,
                                MAXBODY / 4, 1);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), MAXPOT);
    // Knob moved to bottom (y 58..68).
    CHECK_EQ(window_pixel(r, window, 25, 21), 0u);
    CHECK_EQ(window_pixel(r, window, 25, 57), 0u);
    CHECK_EQ(window_pixel(r, window, 25, 58), 2u);
}

// However little of it shows, the knob of a slider is KNOBHMIN wide.
void a_knob_is_no_narrower_than_the_least() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_prop_info(r, kProp1, AUTOKNOB | FREEHORIZ, 0, 0, MAXBODY / 256, MAXBODY);
    put_gadget(r, kGad1, 0, 20, 20, 50, 14, 0, 0, GTYP_PROPGADGET, kProp1);
    put_new_window(r, kNewWindow, 50, 50, 160, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    CHECK_EQ(window_pixel(r, window, 21, 26), 2u);
    CHECK_EQ(window_pixel(r, window, 26, 26), 1u);
    CHECK_EQ(window_pixel(r, window, 27, 26), 0u);
}

void relative_geometry_follows_resize() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT | PROPBORDERLESS, 0, 0, MAXBODY, MAXBODY / 4);
    put_gadget(r, kGad1, 0, -9, 16, 8, -26, GFLG_RELRIGHT | GFLG_RELHEIGHT, 0, GTYP_PROPGADGET,
               kProp1);
    put_new_window(r, kNewWindow, 40, 40, 200, 100, WFLG_SIZEGADGET, 0, 0, 0);
    r.put16(kNewWindow + nw_MaxWidth, 0xFFFF);
    r.put16(kNewWindow + nw_MaxHeight, 0xFFFF);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    // At 200x100: box x = 190..197, y = 16..89; knob at x 191..196, y 17..34,
    // its top edge SHINEPEN.
    CHECK_EQ(window_pixel(r, window, 194, 17), 2u);
    CHECK_EQ(window_pixel(r, window, 194, 80), 0u);

    r.intuition.size_window_to(window, 300, 160);
    // At 300x160: box x = 290..297, y = 16..149; knob at x 291..296, y 17..49.
    CHECK_EQ(window_pixel(r, window, 194, 17), 0u);
    CHECK_EQ(window_pixel(r, window, 294, 17), 2u);
    CHECK_EQ(window_pixel(r, window, 294, 140), 0u);
}

std::vector<u32> g_prop_pots;
u32 g_prop_hook_gadget = 0;

void record_prop_hook(void* ctx, u32 gadget, u32 vert_pot) {
    CHECK(ctx == &g_prop_pots);
    g_prop_hook_gadget = gadget;
    g_prop_pots.push_back(vert_pot);
}

void knob_drag_updates_pot_and_hook() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    // Window at (50, 50); gadget at (20, 20) 14x62 -> inner y 21..80 (h=60);
    // knob_h = 60 * 16383 / 65535 rounded down = 14, so the travel is 46.
    put_gadget(r, kGad1, 0, 20, 20, 14, 62, 0, GACT_IMMEDIATE | GACT_RELVERIFY, GTYP_PROPGADGET,
               kProp1);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    constexpr u32 kOwner = 0x7000;
    r.exec.set_this_task(kOwner);
    const u32 window = open_win(r, kNewWindow);
    r.exec.set_this_task(0);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    g_prop_pots.clear();
    g_prop_hook_gadget = 0;
    r.intuition.set_gadget_hook(kGad1, &record_prop_hook, &g_prop_pots);
    CHECK(!r.intuition.gadget_held_by(kOwner));

    // Grab near bottom of knob (screen y = 50 + 30 = 80, offset = 9 inside 21..35).
    press(r, 77, 80);
    CHECK((r.get16(kProp1 + pi_Flags) & KNOBHIT) != 0);
    CHECK((r.get16(kGad1 + gg_Flags) & GFLG_SELECTED) != 0);
    // The knob is held for the window's task only.
    CHECK(r.intuition.gadget_held_by(kOwner));
    CHECK(!r.intuition.gadget_held_by(kOwner + 0x100));

    // Move slightly down: grab offset preserved -> knob top moves 5px -> pot ~ 5/45 * 65535.
    move_to(r, 77, 85);
    move_to(r, 77, 95);
    move_to(r, 77, 110);
    move_to(r, 77, 126);
    release(r, 77, 126);

    CHECK((r.get16(kProp1 + pi_Flags) & KNOBHIT) == 0);
    CHECK((r.get16(kGad1 + gg_Flags) & GFLG_SELECTED) == 0);
    CHECK(!r.intuition.gadget_held_by(kOwner));
    CHECK_EQ(g_prop_hook_gadget, kGad1);
    CHECK_EQ(g_prop_pots.size(), 4u);
    for (usize i = 1; i < g_prop_pots.size(); ++i) {
        CHECK(g_prop_pots[i] > g_prop_pots[i - 1]);
    }
    CHECK(g_prop_pots.back() >= MAXPOT - 1000);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), g_prop_pots.back());
}

void container_click_pages_by_body() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, 0x4000);
    put_gadget(r, kGad1, 0, 20, 20, 14, 62, 0, GACT_IMMEDIATE | GACT_RELVERIFY, GTYP_PROPGADGET,
               kProp1);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    g_prop_pots.clear();
    r.intuition.set_gadget_hook(kGad1, &record_prop_hook, &g_prop_pots);

    // Click below knob (screen y = 50 + 75 = 125).
    press(r, 77, 125);
    release(r, 77, 125);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), 0x4000u);

    press(r, 77, 125);
    release(r, 77, 125);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), 0x8000u);

    // Repeat to clamp at MAXPOT.
    press(r, 77, 128);
    release(r, 77, 128);
    press(r, 77, 128);
    release(r, 77, 128);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), MAXPOT);

    // Click above knob (screen y = 50 + 23 = 73).
    press(r, 77, 73);
    release(r, 77, 73);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), MAXPOT - 0x4000u);
    CHECK_EQ(g_prop_pots.size(), 5u);
    // Knob visually moved up from bottom.
    CHECK_EQ(window_pixel(r, window, 25, 75), 0u);
}

void gadget_idcmp_down_move_up() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_gadget(r, kGad1, 0, 20, 20, 14, 62, 0,
               GACT_IMMEDIATE | GACT_RELVERIFY | GACT_FOLLOWMOUSE, GTYP_PROPGADGET, kProp1);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    // No WFLG_REPORTMOUSE: MOUSEMOVE must still arrive via GACT_FOLLOWMOUSE.
    r.put32(kNewWindow + nw_IDCMPFlags,
            IDCMP_GADGETDOWN | IDCMP_GADGETUP | IDCMP_MOUSEMOVE | IDCMP_MOUSEBUTTONS);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    press(r, 77, 75);
    move_to(r, 77, 90);
    release(r, 77, 90);

    std::vector<u32> msgs;
    const std::vector<u32> classes = queued_classes(r, window, &msgs);
    CHECK_EQ(classes.size(), 3u);
    CHECK_EQ(classes[0], IDCMP_GADGETDOWN);
    CHECK_EQ(classes[1], IDCMP_MOUSEMOVE);
    CHECK_EQ(classes[2], IDCMP_GADGETUP);
    for (u32 msg : msgs) {
        CHECK_EQ(r.get32(msg + im_IAddress), kGad1);
        reply_msg(r, msg);
    }

    // Container click posts GADGETDOWN and GADGETUP without SELECTDOWN/SELECTUP.
    press(r, 77, 73);
    release(r, 77, 73);
    msgs.clear();
    const std::vector<u32> page_classes = queued_classes(r, window, &msgs);
    CHECK_EQ(page_classes.size(), 2u);
    CHECK_EQ(page_classes[0], IDCMP_GADGETDOWN);
    CHECK_EQ(page_classes[1], IDCMP_GADGETUP);
    for (u32 msg : msgs) {
        CHECK_EQ(r.get32(msg + im_IAddress), kGad1);
        reply_msg(r, msg);
    }
}

void disabled_gadget_ignores_input() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, 0x4000);
    put_gadget(r, kGad1, 0, 20, 20, 14, 62, 0, GACT_IMMEDIATE | GACT_RELVERIFY, GTYP_PROPGADGET,
               kProp1);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETDOWN | IDCMP_GADGETUP | IDCMP_MOUSEBUTTONS);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    g_prop_pots.clear();
    r.intuition.set_gadget_hook(kGad1, &record_prop_hook, &g_prop_pots);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::OffGadget), ExitReason::Halt);
    CHECK((r.get16(kGad1 + gg_Flags) & GFLG_DISABLED) != 0);

    press(r, 77, 120);
    release(r, 77, 120);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), 0u);
    CHECK_EQ(g_prop_pots.size(), 0u);
    const std::vector<u32> dis_classes = queued_classes(r, window);
    CHECK_EQ(dis_classes.size(), 2u);
    CHECK_EQ(dis_classes[0], IDCMP_MOUSEBUTTONS);
    CHECK_EQ(dis_classes[1], IDCMP_MOUSEBUTTONS);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::OnGadget), ExitReason::Halt);
    CHECK((r.get16(kGad1 + gg_Flags) & GFLG_DISABLED) == 0);

    press(r, 77, 120);
    release(r, 77, 120);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), 0x4000u);
    CHECK_EQ(g_prop_pots.size(), 1u);
}

void a_boolean_gadget_takes_the_click_from_the_window() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_gadget(r, kGad1, 0, 20, 20, 40, 20, 0, GACT_IMMEDIATE, GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETDOWN | IDCMP_MOUSEBUTTONS);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_FirstGadget), kGad1);

    r.intuition.refresh_glist(kGad1, window, -1);
    press(r, 80, 80);
    release(r, 80, 80);

    // GADGETDOWN for the IMMEDIATE gadget, and no button messages: the
    // gadget had the click.
    CHECK(!logged("intuition: gadget type 1 not handled"));
    const std::vector<u32> classes = queued_classes(r, window);
    CHECK_EQ(classes.size(), 1u);
    CHECK_EQ(classes[0], IDCMP_GADGETDOWN);
}

// A gadget with GACT_IMMEDIATE and no GACT_RELVERIFY stays selected when
// the button is let go, complemented as its highlight asks, for its
// program to unselect: a row of tool gadgets keeps the chosen one so.
// The release goes to no one.
void a_gadget_without_relverify_stays_selected_when_let_go() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_gadget(r, kGad1, 0, 20, 20, 40, 20, 0, GACT_IMMEDIATE, GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETDOWN | IDCMP_GADGETUP);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    CHECK_EQ(window_pixel(r, window, 30, 30), 0u);

    press(r, 80, 80);
    release(r, 80, 80);
    CHECK((r.get16(kGad1 + gg_Flags) & GFLG_SELECTED) != 0);
    CHECK_EQ(window_pixel(r, window, 30, 30), 3u);
    const std::vector<u32> classes = queued_classes(r, window);
    CHECK_EQ(classes.size(), 1u);
    CHECK_EQ(classes[0], IDCMP_GADGETDOWN);
}

// Intuition's own complement highlight turns over the two low planes alone,
// on a screen of eight planes as on one of two: pen 0 becomes 3 and pen 5
// becomes 6. A program's own COMPLEMENT fill still turns over every plane.
void complement_highlights_turn_over_the_two_low_planes() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_gadget(r, kGad1, 0, 20, 20, 40, 20, 0, GACT_IMMEDIATE, GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    r.graphics.set_pens(rp, 5, 0, JAM1);
    r.graphics.rect_fill(rp, 40, 30, 59, 39);
    r.put8(rp + rp_Mask, 0xFF);

    press(r, 80, 80);
    release(r, 80, 80);
    CHECK_EQ(window_pixel(r, window, 25, 25), 3u);
    CHECK_EQ(window_pixel(r, window, 45, 35), 6u);
    // The program's pens and mask are as they were.
    CHECK_EQ(r.get8(rp + rp_FgPen), 5u);
    CHECK_EQ(r.get8(rp + rp_DrawMode), static_cast<u32>(JAM1));
    CHECK_EQ(r.get8(rp + rp_Mask), 0xFFu);

    r.graphics.set_pens(rp, 1, 0, COMPLEMENT);
    r.graphics.rect_fill(rp, 100, 30, 109, 39);
    CHECK_EQ(window_pixel(r, window, 105, 35), 0xFFu);
}

void gadget_list_cycle_is_bounded() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 2);
    put_prop_info(r, kProp2, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 2);
    put_gadget(r, kGad1, kGad2, 10, 15, 10, 30, 0, 0, GTYP_PROPGADGET, kProp1);
    put_gadget(r, kGad2, kGad1, 30, 15, 10, 30, 0, 0, GTYP_PROPGADGET, kProp2);

    put_new_window(r, kNewWindow, 50, 50, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    r.intuition.refresh_glist(kGad1, window, -1);
    press(r, 120, 120);
    release(r, 120, 120);
    CHECK_EQ(r.intuition.remove_glist(window, kGad3, -1), 0xFFFFFFFFu);
    r.intuition.close_window(window);
    CHECK(!r.intuition.window_open(window));
}

void close_during_knob_drag() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_gadget(r, kGad1, 0, 20, 20, 14, 62, 0, 0, GTYP_PROPGADGET, kProp1);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    g_prop_pots.clear();
    r.intuition.set_gadget_hook(kGad1, &record_prop_hook, &g_prop_pots);
    press(r, 77, 75);
    move_to(r, 77, 90);
    const usize calls_before_close = g_prop_pots.size();
    CHECK(calls_before_close >= 1u);

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);

    move_to(r, 77, 110);
    release(r, 77, 110);
    CHECK_EQ(g_prop_pots.size(), calls_before_close);

    // Reopen with the same gadget address: hook was cleared on close.
    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 again = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(again != 0);
    press(r, 77, 120);
    release(r, 77, 120);
    CHECK_EQ(g_prop_pots.size(), calls_before_close);
}

void wheel_event_posts_newmouse_rawkey() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_RAWKEY);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.intuition.window_under(100, 100), window);
    CHECK_EQ(r.intuition.window_under(10, 10), 0u);

    r.intuition.wheel_event(2);
    r.intuition.wheel_event(-3);
    r.intuition.wheel_event(0);

    const u32 port = r.get32(window + wd_UserPort);
    const u32 expected[5] = {NM_WHEEL_UP, NM_WHEEL_UP, NM_WHEEL_DOWN, NM_WHEEL_DOWN,
                             NM_WHEEL_DOWN};
    for (u32 code : expected) {
        const u32 msg = get_msg(r, port);
        CHECK(msg != 0);
        CHECK_EQ(r.get32(msg + im_Class), IDCMP_RAWKEY);
        CHECK_EQ(r.get16(msg + im_Code), code);
        reply_msg(r, msg);
    }
    CHECK_EQ(get_msg(r, port), 0u);

    put_new_window(r, kNewWindow, 300, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 no_raw = open_win(r, kNewWindow);
    CHECK(no_raw != 0);
    r.intuition.wheel_event(2);
    CHECK_EQ(get_msg(r, r.get32(no_raw + wd_UserPort)), 0u);
}

constexpr u16 kQualLShift = 0x0001;
constexpr u16 kKeyUp = 0x80;

// An active window of 200x100 at left, 50 with the IDCMP flags.
u32 open_key_window(GfxRig& r, i32 left, u32 idcmp) {
    put_new_window(r, kNewWindow, left, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, idcmp);
    return open_win(r, kNewWindow);
}

// Takes the next message off the window's port, checks its class, code and
// qualifier, and replies to it.
void expect_key_message(GfxRig& r, u32 window, u32 idcmp_class, u32 code, u32 qualifier) {
    const u32 msg = get_msg(r, r.get32(window + wd_UserPort));
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), idcmp_class);
    CHECK_EQ(r.get16(msg + im_Code), code);
    CHECK_EQ(r.get16(msg + im_Qualifier), qualifier);
    CHECK_EQ(r.get32(msg + im_IAddress), 0u);
    reply_msg(r, msg);
}

void raw_key_posts_rawkey_with_code_and_qualifier() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    r.intuition.raw_key(0x20, 0);  // no active window: nothing happens

    const u32 window = open_key_window(r, 50, IDCMP_RAWKEY);
    CHECK(window != 0);
    r.intuition.raw_key(0x20, kQualLShift);
    r.intuition.raw_key(0x20 | kKeyUp, 0);
    r.intuition.raw_key(0x50, 0x0100);
    expect_key_message(r, window, IDCMP_RAWKEY, 0x20, kQualLShift);
    expect_key_message(r, window, IDCMP_RAWKEY, 0xA0, 0);
    expect_key_message(r, window, IDCMP_RAWKEY, 0x50, 0x0100);
    CHECK_EQ(get_msg(r, r.get32(window + wd_UserPort)), 0u);
}

// Three repeats of a held key wait at most, or as many as WA_RptQueue says;
// other keys are not held back.
void repeated_keys_wait_for_replies() {
    constexpr u16 kRepeat = 0x0200;
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 window = open_key_window(r, 50, IDCMP_RAWKEY);
    CHECK(window != 0);
    r.intuition.raw_key(0x20, 0);
    for (u32 i = 0; i < 6; ++i) {
        r.intuition.raw_key(0x20, kRepeat);
    }
    r.intuition.raw_key(0x20 | kKeyUp, 0);
    expect_key_message(r, window, IDCMP_RAWKEY, 0x20, 0);
    expect_key_message(r, window, IDCMP_RAWKEY, 0x20, kRepeat);
    r.intuition.raw_key(0x20, kRepeat);
    r.intuition.raw_key(0x20, kRepeat);
    expect_key_message(r, window, IDCMP_RAWKEY, 0x20, kRepeat);
    expect_key_message(r, window, IDCMP_RAWKEY, 0x20, kRepeat);
    expect_key_message(r, window, IDCMP_RAWKEY, 0xA0, 0);
    expect_key_message(r, window, IDCMP_RAWKEY, 0x20, kRepeat);
    CHECK_EQ(get_msg(r, r.get32(window + wd_UserPort)), 0u);
}

void raw_key_posts_vanillakey_characters() {
    GfxRig r;
    KeymapLibrary keymaps;
    CHECK(keymaps.init(r.machine, r.exec));
    r.intuition.set_keymap_library(&keymaps);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    const u32 window = open_key_window(r, 50, IDCMP_VANILLAKEY);
    CHECK(window != 0);
    r.intuition.raw_key(0x20, 0);
    r.intuition.raw_key(0x20, kQualLShift);
    r.intuition.raw_key(0x20 | kKeyUp, 0);  // a release types nothing
    r.intuition.raw_key(0x50, 0);           // F1 types a string
    r.intuition.raw_key(0x60, kQualLShift);  // a qualifier key types nothing
    expect_key_message(r, window, IDCMP_VANILLAKEY, 'a', 0);
    expect_key_message(r, window, IDCMP_VANILLAKEY, 'A', kQualLShift);
    CHECK_EQ(get_msg(r, r.get32(window + wd_UserPort)), 0u);
}

void a_window_with_both_key_flags_gets_rawkey() {
    GfxRig r;
    KeymapLibrary keymaps;
    CHECK(keymaps.init(r.machine, r.exec));
    r.intuition.set_keymap_library(&keymaps);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    const u32 window = open_key_window(r, 50, IDCMP_RAWKEY | IDCMP_VANILLAKEY);
    r.intuition.raw_key(0x20, 0);
    expect_key_message(r, window, IDCMP_RAWKEY, 0x20, 0);
    CHECK_EQ(get_msg(r, r.get32(window + wd_UserPort)), 0u);
}

void a_window_without_key_flags_gets_no_keys() {
    GfxRig r;
    KeymapLibrary keymaps;
    CHECK(keymaps.init(r.machine, r.exec));
    r.intuition.set_keymap_library(&keymaps);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    const u32 plain = open_key_window(r, 50, IDCMP_MOUSEBUTTONS);
    CHECK(!r.intuition.wants_keys(plain));
    r.intuition.raw_key(0x20, 0);
    CHECK_EQ(get_msg(r, r.get32(plain + wd_UserPort)), 0u);

    const u32 raw = open_key_window(r, 300, IDCMP_RAWKEY);
    const u32 vanilla = open_key_window(r, 300, IDCMP_VANILLAKEY);
    CHECK(r.intuition.wants_keys(raw));
    CHECK(r.intuition.wants_keys(vanilla));
    CHECK(!r.intuition.wants_keys(0));
    CHECK(!r.intuition.wants_keys(kData));
}

void mouse_buttons_carry_the_keyboard_qualifier() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 window = open_key_window(r, 50, IDCMP_MOUSEBUTTONS);
    CHECK(window != 0);

    r.intuition.set_qualifier(kQualLShift);
    r.intuition.pointer_event(125, 115, kMouseLeft, kMouseLeft, 0, false);
    const u32 msg = get_msg(r, r.get32(window + wd_UserPort));
    CHECK(msg != 0);
    CHECK_EQ(r.get16(msg + im_Code), SELECTDOWN);
    CHECK_EQ(r.get16(msg + im_Qualifier), kQualLShift);
}

// A gadget typed as a custom one that is no BOOPSI object is drawn like the
// old plain gadgets, from its border chain, and refreshing it does not read
// its fields as an object header.
void a_custom_typed_gadget_that_is_no_object_draws_its_border() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    constexpr u32 kBorderAt = 0x7000;
    constexpr u32 kPointsAt = 0x7020;
    for (u32 i = 0; i < 0x40; ++i) {
        r.put8(kBorderAt + i, 0);
    }
    r.put8(kBorderAt + 4, 3);   // FrontPen
    r.put8(kBorderAt + 7, 2);   // Count
    r.put32(kBorderAt + 8, kPointsAt);
    r.put16(kPointsAt + 2, 0);
    r.put16(kPointsAt, 0);
    r.put16(kPointsAt + 4, 10);
    r.put16(kPointsAt + 6, 0);
    put_gadget(r, kGad1, 0, 20, 20, 12, 8, GFLG_GADGHIMAGE, GACT_RELVERIFY, 5, 0);
    r.put32(kGad1 + gg_GadgetRender, kBorderAt);
    r.put32(kGad1 + gg_SelectRender, 0xD60013);

    r.cpu().a[0] = window;
    r.cpu().a[1] = kGad1;
    r.cpu().d[0] = 0xFFFF;
    r.cpu().d[1] = 1;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::AddGList), 0u);
    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
    CHECK_EQ(window_pixel(r, window, 25, 20), 3u);
}

// The IntuitionBase carries the structure programs read after LockIBase:
// the front screen's ViewPort in ViewLord, the active window and screen
// and the first screen, and the library's name stays reachable.
void the_intuition_base_shows_the_screens_and_the_active_window() {
    GfxRig r;
    const u32 base = r.base(Base::Intuition);
    CHECK_EQ(r.get32(base + LN_NAME) != 0, true);
    CHECK(r.read_str(r.get32(base + LN_NAME)) == "intuition.library");
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::LockIBase), 0u);
    CHECK_EQ(r.get32(base + 34), 0u);       // ViewLord.ViewPort
    CHECK_EQ(r.get32(base + 52), 0u);       // ActiveWindow
    CHECK_EQ(r.get32(base + 60), 0u);       // FirstScreen

    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::LockIBase), 0u);
    CHECK_EQ(r.get32(base + 34), screen + sc_ViewPort);
    CHECK_EQ(r.get32(base + 52), window);
    CHECK_EQ(r.get32(base + 56), screen);
    CHECK_EQ(r.get32(base + 60), screen);
}

// Programs that read FirstScreen, ActiveScreen and ActiveWindow without
// LockIBase find them as they are now, after each change.
void the_intuition_base_follows_without_a_lock() {
    GfxRig r;
    const u32 base = r.base(Base::Intuition);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    CHECK(first != 0);
    CHECK_EQ(r.get32(base + 60), first);
    CHECK_EQ(r.get32(base + 34), first + sc_ViewPort);
    const u32 second = open_new(r, kNewScreen);
    CHECK(second != 0);
    CHECK_EQ(r.get32(base + 60), second);
    r.intuition.screen_to_front(first);
    CHECK_EQ(r.get32(base + 60), first);
    CHECK_EQ(r.get32(base + 34), first + sc_ViewPort);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get32(base + 52), window);
    CHECK_EQ(r.get32(base + 56), r.get32(window + wd_WScreen));
    r.cpu().a[0] = second;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    CHECK_EQ(r.get32(base + 60), first);
}

// MakeScreen, RemakeDisplay and RethinkDisplay rebuild what is shown from
// what the screens hold; with nothing to rebuild they still answer 0.
void the_display_can_be_rethought() {
    GfxRig r;
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::RemakeDisplay), 0u);
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::RethinkDisplay), 0u);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::MakeScreen), 0u);
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::RemakeDisplay), 0u);
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::RethinkDisplay), 0u);
}

void display_beep_returns() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.cpu().a[0] = screen;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
    // Without a clock there is nothing to flash.
    CHECK_EQ(r.get16(screen + sc_Flags) & 0x20, 0u);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
}

void display_beep_flashes_each_screen_until_the_clock_passes() {
    GfxRig r;
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 10000000ULL;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    CHECK(first != 0);
    r.put16(kNewScreen + ns_TopEdge, 100);
    const u32 second = open_new(r, kNewScreen);
    CHECK(second != 0);
    CHECK_EQ(r.display.shown_count, 2u);
    CHECK_EQ(r.display.shown[0].screen, second);
    CHECK_EQ(r.display.shown[1].screen, first);
    const auto colours = [&r](u32 screen) {
        const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
        return std::pair<u16, u16>{r.get16(r.get32(map + cm_ColorTable)),
                                   r.get16(r.get32(map + cm_LowColorBits))};
    };
    const std::pair<u16, u16> first_colours = colours(first);
    const std::pair<u16, u16> second_colours = colours(second);
    const auto beeping = [&r](u32 screen) {
        return (r.get16(screen + sc_Flags) & 0x20) != 0;
    };
    const auto both_flash = [&] { return beeping(first) && beeping(second); };

    // An unknown screen is ignored.
    const usize before = r.refreshes.size();
    r.cpu().a[0] = 0x123456;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
    CHECK(!beeping(first) && !beeping(second));
    CHECK_EQ(r.refreshes.size(), before);

    // The one screen flashes and the front screen is told to draw again.
    r.refreshes.clear();
    r.refreshed_screens.clear();
    r.cpu().a[0] = first;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
    CHECK(!beeping(second));
    CHECK(beeping(first));
    CHECK(colours(first) != first_colours);
    CHECK(colours(second) == second_colours);
    CHECK(refreshed(r, second, 0, 0, 639, 399));

    // A second beep extends the flash by another 200 ms.
    g_fake_time_us += 150000;
    r.cpu().a[0] = first;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
    g_fake_time_us += 199999;
    r.intuition.intui_ticks();
    CHECK(beeping(first));
    // The deadline clears the flash before intui_ticks' own 100 ms gate.
    g_fake_time_us += 1;
    r.refreshes.clear();
    r.refreshed_screens.clear();
    r.intuition.intui_ticks();
    CHECK(!beeping(first));
    CHECK(colours(first) == first_colours);
    CHECK(refreshed(r, second, 0, 0, 639, 399));

    // NULL flashes every screen.
    r.refreshes.clear();
    r.refreshed_screens.clear();
    r.cpu().a[0] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
    CHECK(both_flash());
    CHECK(colours(first) != first_colours && colours(second) != second_colours);
    CHECK(refreshed(r, second, 0, 0, 639, 399));
    g_fake_time_us += 200000;
    r.intuition.intui_ticks();
    CHECK(!beeping(first) && !beeping(second));
    CHECK(colours(first) == first_colours && colours(second) == second_colours);

    // Beeps while the screen flashes already draw nothing more.
    r.cpu().a[0] = second;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
    r.refreshes.clear();
    r.refreshed_screens.clear();
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
    CHECK_EQ(r.refreshes.size(), 0u);
    CHECK(beeping(second));

    // The flash of a batch's screen ends once the batch has.
    g_fake_time_us += 200000;
    r.intuition.begin_batch();
    r.intuition.intui_ticks();
    CHECK(beeping(second));
    r.intuition.end_batch();
    r.intuition.intui_ticks();
    CHECK(!beeping(second));
    CHECK(colours(second) == second_colours);

    // A system time set back does not keep the screen flashed.
    r.cpu().a[0] = second;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
    CHECK(beeping(second));
    g_fake_time_us -= 5000000;
    r.intuition.intui_ticks();
    CHECK(!beeping(second));

    // After the flashes end, both ColorMaps hold their old colour 0 again.
    CHECK(colours(first) == first_colours);
    CHECK(colours(second) == second_colours);
}

// DisplayBeep writes colour 0 of a planar screen's ColorMap to its flash
// words in both tables and sets the BEEPING flag, restoring the old colour
// unless the program changed it meanwhile.
void a_beep_changes_colour_0_in_the_colormap() {
    GfxRig r;
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 10000000ULL;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    CHECK(first != 0);
    r.put16(kNewScreen + ns_TopEdge, 100);
    const u32 second = open_new(r, kNewScreen);
    CHECK(second != 0);
    CHECK_EQ(r.display.shown_count, 2u);
    const auto map_of = [&r](u32 screen) {
        return r.get32(screen + sc_ViewPort + vp_ColorMap);
    };
    const auto table_of = [&](u32 screen) { return r.get32(map_of(screen) + cm_ColorTable); };
    const auto low_of = [&](u32 screen) { return r.get32(map_of(screen) + cm_LowColorBits); };
    const auto colours = [&](u32 screen) {
        return std::pair<u16, u16>{r.get16(table_of(screen)), r.get16(low_of(screen))};
    };
    const auto set_colour = [&](u32 screen, u16 high, u16 low) {
        r.put16(table_of(screen), high);
        r.put16(low_of(screen), low);
    };
    const auto is_colour = [&](u32 screen, u16 high, u16 low) {
        return colours(screen) == std::pair<u16, u16>{high, low};
    };
    const auto beeping = [&r](u32 screen) {
        return (r.get16(screen + sc_Flags) & 0x20) != 0;
    };
    const auto beep = [&](u32 screen) {
        r.cpu().a[0] = screen;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
    };
    const auto end_flash = [&] {
        g_fake_time_us += 200000;
        r.intuition.intui_ticks();
    };

    const u32 first_flags = r.get16(first + sc_Flags);
    const u32 palette_gen = r.display.palette_gen;
    struct FlashCase {
        u16 high;
        u16 flash;
    };
    for (const FlashCase& c :
         {FlashCase{0x0AAA, 0x0555}, FlashCase{0x0123, 0x0CCC}, FlashCase{0x0F00, 0x05CC}}) {
        const u16 low = 0x0BEE;
        set_colour(first, c.high, low);
        beep(first);
        CHECK(is_colour(first, c.flash, c.flash));
        CHECK_EQ(r.get16(first + sc_Flags), first_flags | 0x20);
        CHECK_EQ(r.display.palette_gen, palette_gen);
        CHECK(!r.display.shown[0].flash && !r.display.shown[1].flash);
        end_flash();
        CHECK(is_colour(first, c.high, low));
        CHECK_EQ(r.get16(first + sc_Flags), first_flags);
        CHECK_EQ(r.display.palette_gen, palette_gen);
    }

    set_colour(first, 0x0AAA, 0x0123);
    set_colour(second, 0x0F00, 0x0456);
    const std::pair<u16, u16> second_colours = colours(second);
    const u32 second_flags = r.get16(second + sc_Flags);
    beep(first);
    CHECK(beeping(first));
    CHECK(!beeping(second));
    CHECK(is_colour(first, 0x0555, 0x0555));
    CHECK(colours(second) == second_colours);
    CHECK_EQ(r.get16(second + sc_Flags), second_flags);
    end_flash();
    CHECK(is_colour(first, 0x0AAA, 0x0123));

    set_colour(first, 0x0AAA, 0x0123);
    set_colour(second, 0x0123, 0x0456);
    beep(0);
    CHECK(beeping(first) && beeping(second));
    CHECK(is_colour(first, 0x0555, 0x0555));
    CHECK(is_colour(second, 0x0CCC, 0x0CCC));
    end_flash();
    CHECK(is_colour(first, 0x0AAA, 0x0123));
    CHECK(is_colour(second, 0x0123, 0x0456));

    set_colour(first, 0x0F00, 0x0456);
    beep(first);
    g_fake_time_us += 150000;
    beep(first);
    g_fake_time_us += 199999;
    r.intuition.intui_ticks();
    CHECK(beeping(first));
    CHECK(is_colour(first, 0x05CC, 0x05CC));
    g_fake_time_us += 1;
    r.intuition.intui_ticks();
    CHECK(!beeping(first));
    CHECK(is_colour(first, 0x0F00, 0x0456));

    set_colour(first, 0x0AAA, 0x0456);
    beep(first);
    r.cpu().a[0] = first + sc_ViewPort;
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 1;
    r.cpu().d[2] = 2;
    r.cpu().d[3] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB4), ExitReason::Halt);
    CHECK(is_colour(first, 0x0123, 0x0123));
    end_flash();
    CHECK(is_colour(first, 0x0123, 0x0123));
    CHECK(!beeping(first));
}

// A screen that closes while it flashes takes its flash with it: neither the
// one behind it nor one opened in its place flashes.
void a_flashing_screen_can_close() {
    GfxRig r;
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 10000000ULL;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 behind = open_new(r, kNewScreen);
    const u32 closing = open_new(r, kNewScreen);
    CHECK(behind != 0 && closing != 0);
    const auto beeping = [&r](u32 screen) {
        return (r.get16(screen + sc_Flags) & 0x20) != 0;
    };
    r.cpu().a[0] = closing;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DisplayBeep), ExitReason::Halt);
    CHECK(beeping(closing));
    CHECK(r.intuition.close_screen(closing));
    CHECK_EQ(r.display.shown[0].screen, behind);
    CHECK(!beeping(behind));
    const u32 again = open_new(r, kNewScreen);
    CHECK_EQ(r.display.shown[0].screen, again);
    CHECK(!beeping(again));

    // The last screen goes, and the tick after it finds nothing to end.
    r.intuition.display_beep(0);
    CHECK(r.intuition.close_screen(again));
    CHECK(r.intuition.close_screen(behind));
    CHECK_EQ(r.display.shown_count, 0u);
    g_fake_time_us += 200000;
    r.refreshes.clear();
    r.refreshed_screens.clear();
    r.intuition.intui_ticks();
    CHECK_EQ(r.refreshes.size(), 0u);
}

// A disabled boolean gadget is drawn over with a dot of the window's detail
// pen every fourth pixel of the window, the dots of the odd rows two pixels
// along from those of the even ones, and the window's RastPort stays as it was.
void a_disabled_bool_gadget_is_ghosted() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put8(kNewWindow + nw_DetailPen, 1);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    put_gadget(r, kGad1, 0, 20, 20, 16, 4, GFLG_GADGHNONE | GFLG_DISABLED, 0, GTYP_BOOLGADGET, 0);
    const u32 rp = r.get32(window + wd_RPort);
    const u32 pen = r.get8(rp + rp_FgPen);
    const u32 beside = window_pixel(r, window, 36, 20);

    r.cpu().a[0] = window;
    r.cpu().a[1] = kGad1;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::AddGadget), 0u);
    const u32 inside = window_pixel(r, window, 21, 20);
    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);

    u32 ghost = r.get8(window + wd_DetailPen);
    if (ghost == 0xFF) {
        ghost = r.get8(r.intuition.front_screen() + sc_DetailPen);
    }
    for (u32 x = 0; x < 16; ++x) {
        CHECK_EQ(window_pixel(r, window, 20 + x, 20), (20 + x) % 4 == 1 ? ghost : inside);
        CHECK_EQ(window_pixel(r, window, 20 + x, 21), (20 + x) % 4 == 3 ? ghost : inside);
    }
    CHECK_EQ(window_pixel(r, window, 36, 20), beside);
    CHECK_EQ(r.get8(rp + rp_FgPen), pen);
}

// OffGadget and OnGadget redraw the gadget and every one after it in the
// window's list, so a gadget disabled by its flag shows it then.
void off_gadget_redraws_the_rest_of_the_list() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_gadget(r, kGad1, kGad2, 20, 20, 16, 4, GFLG_GADGHNONE, 0, GTYP_BOOLGADGET, 0);
    put_gadget(r, kGad2, 0, 60, 20, 16, 4, GFLG_GADGHNONE, 0, GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put8(kNewWindow + nw_DetailPen, 1);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 before = window_pixel(r, window, 61, 20);
    r.put16(kGad2 + gg_Flags, GFLG_GADGHNONE | GFLG_DISABLED);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::OffGadget), ExitReason::Halt);
    u32 ghost = r.get8(window + wd_DetailPen);
    if (ghost == 0xFF) {
        ghost = r.get8(r.intuition.front_screen() + sc_DetailPen);
    }
    CHECK(before != ghost);
    CHECK_EQ(window_pixel(r, window, 61, 20), ghost);
}

// ModifyProp redraws the prop gadget and every gadget after it in the list,
// as its autodoc says; NewModifyProp redraws only the number it is given.
void modify_prop_redraws_the_rest_of_the_list() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_gadget(r, kGad1, kGad2, 20, 20, 14, 50, 0, 0, GTYP_PROPGADGET, kProp1);
    put_gadget(r, kGad2, 0, 60, 20, 16, 4, GFLG_GADGHNONE, 0, GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put8(kNewWindow + nw_DetailPen, 1);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 before = window_pixel(r, window, 61, 20);
    r.put16(kGad2 + gg_Flags, GFLG_GADGHNONE | GFLG_DISABLED);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = AUTOKNOB | FREEVERT;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = MAXPOT;
    r.cpu().d[3] = MAXBODY;
    r.cpu().d[4] = MAXBODY / 4;
    r.cpu().d[5] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::NewModifyProp), ExitReason::Halt);
    CHECK_EQ(window_pixel(r, window, 61, 20), before);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[2] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ModifyProp), ExitReason::Halt);
    u32 ghost = r.get8(window + wd_DetailPen);
    if (ghost == 0xFF) {
        ghost = r.get8(r.intuition.front_screen() + sc_DetailPen);
    }
    CHECK(before != ghost);
    CHECK_EQ(window_pixel(r, window, 61, 20), ghost);
}

// A program that draws through the screen's RastPort over a window, and
// then has the window's gadgets drawn again, sees the gadgets on top, as
// on an Amiga, even where they come back as they were before.
void gadgets_drawn_after_a_screen_write_cover_it() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    // A white box of 65 by 11 pixels round the gadget's 64 by 10.
    constexpr u32 kPoints = kData + 0x900;
    constexpr u32 kBorder = kData + 0x940;
    const u32 points[] = {0, 0, 64, 0, 64, 10, 0, 10, 0, 0};
    for (u32 i = 0; i < 10; ++i) {
        r.put16(kPoints + 2 * i, points[i]);
    }
    r.put32(kBorder, 0);
    r.put8(kBorder + 4, 1);
    r.put8(kBorder + 5, 0);
    r.put8(kBorder + 6, JAM1);
    r.put8(kBorder + 7, 5);
    r.put32(kBorder + 8, kPoints);
    r.put32(kBorder + 12, 0);
    put_gadget(r, kGad1, 0, 20, 20, 64, 10, GFLG_GADGHNONE, 0, GTYP_BOOLGADGET, 0);
    r.put32(kGad1 + gg_GadgetRender, kBorder);
    put_new_window(r, kNewWindow, 0, 20, 200, 120, WFLG_BORDERLESS, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    // The border's bottom edge, on the screen.
    const i32 x = static_cast<i32>(r.get16(window + wd_LeftEdge)) + 30;
    const i32 y = static_cast<i32>(r.get16(window + wd_TopEdge)) + 30;
    CHECK_EQ(screen_pixel(r, screen, x, y), 1u);

    const u32 rp = screen + sc_RastPort;
    r.graphics.set_pens(rp, 0, 0, JAM1);
    r.graphics.rect_fill(rp, x - 5, y - 2, x + 10, y);
    CHECK_EQ(screen_pixel(r, screen, x, y), 0u);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
    CHECK_EQ(screen_pixel(r, screen, x, y), 1u);
    CHECK_EQ(screen_pixel(r, screen, x, y - 1), 0u);
}

// Left Amiga with M sends the front screen to the back and Left Amiga with N
// brings the Workbench screen to the front, as Intuition does; the keys are
// Intuition's and no window gets them.
void left_amiga_m_and_n_switch_screens() {
    GfxRig r;
    constexpr u16 kLeftAmiga = 0x0040;
    constexpr u16 kKeyM = 0x37;
    constexpr u16 kKeyN = 0x36;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 workbench = open_new(r, kNewScreen);
    CHECK(workbench != 0);
    r.intuition.set_default_screen(workbench);
    put_new_screen(r, kNewScreen, 320, 200, 2, 0, 1, 0);
    const u32 other = open_new(r, kNewScreen);
    CHECK(other != 0);
    CHECK_EQ(r.intuition.front_screen(), other);

    // M alone does nothing to the screens.
    r.intuition.raw_key(kKeyM, 0);
    CHECK_EQ(r.intuition.front_screen(), other);
    CHECK(!r.intuition.is_command_key(kKeyM, 0));
    CHECK(r.intuition.is_command_key(kKeyM, kLeftAmiga));
    CHECK(r.intuition.is_command_key(kKeyM | kKeyUp, kLeftAmiga));

    r.intuition.raw_key(kKeyM, kLeftAmiga);
    r.intuition.raw_key(kKeyM | kKeyUp, kLeftAmiga);
    CHECK_EQ(r.intuition.front_screen(), workbench);
    CHECK_EQ(r.display.front_screen, workbench);
    r.intuition.raw_key(kKeyM, kLeftAmiga);
    CHECK_EQ(r.intuition.front_screen(), other);

    r.intuition.raw_key(kKeyN, kLeftAmiga);
    CHECK_EQ(r.intuition.front_screen(), workbench);
    // The key's repeats go on doing nothing more.
    r.intuition.raw_key(kKeyN, kLeftAmiga | 0x0200);
    CHECK_EQ(r.intuition.front_screen(), workbench);
}

// Drawing the gadgets of a window leaves the program's pens, draw mode and
// pen position in its RastPort as they were: a program may set JAM2, redraw a
// gadget, and rely on its text still clearing what it prints over.
void refreshing_gadgets_keeps_the_rastport_of_the_program() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    // An IntuiText in pens 2 and 3, JAM1, and a gadget that shows it.
    const u32 text = kBuffer + 0x40;
    for (u32 i = 0; i < 20; ++i) {
        r.put8(text + i, 0);
    }
    r.put8(text + 0, 2);
    r.put8(text + 1, 3);
    r.put8(text + 2, JAM1);
    r.put16(text + 4, 4);
    r.put16(text + 6, 2);
    r.put32(text + 12, kBuffer + 0x80);
    r.str(kBuffer + 0x80, "Go");
    put_gadget(r, kGad1, 0, 20, 20, 40, 14, GFLG_GADGHNONE, 0, GTYP_BOOLGADGET, 0);
    r.put32(kGad1 + gg_GadgetText, text);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    r.graphics.set_pens(rp, 1, 0, JAM2);
    r.put16(rp + rp_cp_x, 77);
    r.put16(rp + rp_cp_y, 33);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
    CHECK_EQ(r.get8(rp + rp_FgPen), 1u);
    CHECK_EQ(r.get8(rp + rp_BgPen), 0u);
    CHECK_EQ(r.get8(rp + rp_DrawMode), static_cast<u32>(JAM2));
    CHECK_EQ(r.get16(rp + rp_cp_x), 77u);
    CHECK_EQ(r.get16(rp + rp_cp_y), 33u);
}

void gadget_lvos_from_guest_calls() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_prop_info(r, kProp2, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 2);
    put_gadget(r, kGad1, kGad2, 20, 20, 14, 50, 0, 0, GTYP_PROPGADGET, kProp1);
    put_gadget(r, kGad2, 0, 50, 20, 14, 50, 0, 0, GTYP_PROPGADGET, kProp2);

    r.cpu().a[0] = window;
    r.cpu().a[1] = kGad1;
    r.cpu().d[0] = 0xFFFF;
    r.cpu().d[1] = 2;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::AddGList), 0u);
    CHECK_EQ(r.get32(window + wd_FirstGadget), kGad1);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 2;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
    CHECK_EQ(window_pixel(r, window, 25, 21), 2u);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = AUTOKNOB | FREEVERT;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = MAXPOT;
    r.cpu().d[3] = MAXBODY;
    r.cpu().d[4] = MAXBODY / 4;
    r.cpu().d[5] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::NewModifyProp), ExitReason::Halt);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), MAXPOT);
    CHECK_EQ(window_pixel(r, window, 25, 58), 2u);

    r.cpu().a[0] = window;
    r.cpu().a[1] = kGad1;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::RemoveGList), 0u);
    CHECK_EQ(r.get32(window + wd_FirstGadget), kGad2);

    r.cpu().a[0] = window;
    r.cpu().a[1] = kGad1;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::AddGadget), 0u);
    CHECK_EQ(r.get32(window + wd_FirstGadget), kGad1);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = AUTOKNOB | FREEVERT;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = 0;
    r.cpu().d[3] = MAXBODY;
    r.cpu().d[4] = MAXBODY / 4;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ModifyProp), ExitReason::Halt);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), 0u);
    CHECK_EQ(window_pixel(r, window, 25, 21), 2u);

    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGadgets), ExitReason::Halt);

    r.cpu().a[0] = window;
    r.cpu().a[1] = kGad2;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::RemoveGadget), 1u);
    CHECK_EQ(r.get32(kGad1 + gg_NextGadget), 0u);
}

void modify_prop_ignores_non_prop_gadget() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    put_prop_info(r, kProp1, 0x0012, 0x1234, 0x5678, 0x9ABC, 0xDEF0);
    put_gadget(r, kGad1, 0, 20, 20, 20, 20, 0, 0, 1, kProp1);
    r.intuition.add_glist(window, kGad1, -1, 1);

    const std::vector<u8> before = screen_planes(r, r.intuition.front_screen());
    r.intuition.new_modify_prop(kGad1, window, AUTOKNOB | FREEVERT, 0, MAXPOT, MAXBODY,
                                MAXBODY / 4, 1);

    CHECK_EQ(r.get16(kProp1 + pi_Flags), 0x0012u);
    CHECK_EQ(r.get16(kProp1 + pi_HorizPot), 0x1234u);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), 0x5678u);
    CHECK_EQ(r.get16(kProp1 + pi_HorizBody), 0x9ABCu);
    CHECK_EQ(r.get16(kProp1 + pi_VertBody), 0xDEF0u);
    CHECK(screen_planes(r, r.intuition.front_screen()) == before);
}

void modify_prop_keeps_knobhit_during_drag() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_gadget(r, kGad1, 0, 20, 20, 14, 62, 0, GACT_IMMEDIATE | GACT_RELVERIFY, GTYP_PROPGADGET,
               kProp1);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    press(r, 77, 75);
    CHECK((r.get16(kProp1 + pi_Flags) & KNOBHIT) != 0);

    r.intuition.new_modify_prop(kGad1, window, AUTOKNOB | FREEVERT, 0, MAXPOT / 2, MAXBODY,
                                MAXBODY / 4, 1);
    CHECK((r.get16(kProp1 + pi_Flags) & KNOBHIT) != 0);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), MAXPOT / 2);

    // Disabling during an active drag stops drag_prop from moving the knob.
    g_prop_pots.clear();
    r.intuition.set_gadget_hook(kGad1, &record_prop_hook, &g_prop_pots);
    r.intuition.off_gadget(kGad1, window);
    move_to(r, 77, 115);
    CHECK_EQ(r.get16(kProp1 + pi_VertPot), MAXPOT / 2);
    CHECK(g_prop_pots.empty());

    release(r, 77, 115);
    CHECK((r.get16(kProp1 + pi_Flags) & KNOBHIT) == 0);
}

void remove_glist_clears_hook() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, 0x4000);
    put_prop_info(r, kProp2, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, 0x4000);
    put_gadget(r, kGad1, kGad2, 20, 20, 14, 62, 0, 0, GTYP_PROPGADGET, kProp1);
    put_gadget(r, kGad2, 0, 50, 20, 14, 62, 0, 0, GTYP_PROPGADGET, kProp2);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    g_prop_pots.clear();
    r.intuition.set_gadget_hook(kGad1, &record_prop_hook, &g_prop_pots);
    r.intuition.set_gadget_hook(kGad2, &record_prop_hook, &g_prop_pots);

    CHECK_EQ(r.intuition.remove_glist(window, kGad1, 1), 0u);
    CHECK_EQ(r.intuition.add_glist(window, kGad1, -1, 1), 1u);

    // Removed gadget's hook was cleared; surviving gadget's hook stays.
    press(r, 77, 125);
    release(r, 77, 125);
    CHECK(g_prop_pots.empty());

    press(r, 107, 125);
    release(r, 107, 125);
    CHECK_EQ(g_prop_pots.size(), 1u);
}

void border_sizes_with_without_size_gadget_and_borderless() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    put_new_window(r, kNewWindow, 20, 20, 160, 80, 0, 0, 0, 0);
    const u32 plain = open_win(r, kNewWindow);
    CHECK(plain != 0);
    CHECK_EQ(r.get8(plain + wd_BorderLeft), 2u);
    CHECK_EQ(r.get8(plain + wd_BorderTop), 15u);
    CHECK_EQ(r.get8(plain + wd_BorderRight), 2u);
    CHECK_EQ(r.get8(plain + wd_BorderBottom), 2u);

    put_new_window(r, kNewWindow, 200, 20, 160, 80, WFLG_SIZEGADGET, 0, 0, 0);
    const u32 sizable = open_win(r, kNewWindow);
    CHECK(sizable != 0);
    CHECK_EQ(r.get8(sizable + wd_BorderLeft), 2u);
    CHECK_EQ(r.get8(sizable + wd_BorderTop), 15u);
    CHECK_EQ(r.get8(sizable + wd_BorderRight), 14u);
    CHECK_EQ(r.get8(sizable + wd_BorderBottom), 2u);

    put_new_window(r, kNewWindow, 20, 120, 160, 80, WFLG_SIZEGADGET | WFLG_SIZEBBOTTOM, 0, 0, 0);
    const u32 sbottom = open_win(r, kNewWindow);
    CHECK(sbottom != 0);
    CHECK_EQ(r.get8(sbottom + wd_BorderRight), 2u);
    CHECK_EQ(r.get8(sbottom + wd_BorderBottom), 14u);

    put_new_window(r, kNewWindow, 200, 120, 160, 80,
                   WFLG_SIZEGADGET | WFLG_SIZEBRIGHT | WFLG_SIZEBBOTTOM, 0, 0, 0);
    const u32 sboth = open_win(r, kNewWindow);
    CHECK(sboth != 0);
    CHECK_EQ(r.get8(sboth + wd_BorderRight), 14u);
    CHECK_EQ(r.get8(sboth + wd_BorderBottom), 14u);

    put_new_window(r, kNewWindow, 380, 120, 160, 80, WFLG_SIZEGADGET | WFLG_SIZEBRIGHT, 0, 0, 0);
    const u32 sright = open_win(r, kNewWindow);
    CHECK(sright != 0);
    CHECK_EQ(r.get8(sright + wd_BorderRight), 14u);
    CHECK_EQ(r.get8(sright + wd_BorderBottom), 2u);

    put_new_window(r, kNewWindow, 380, 20, 160, 80, WFLG_BORDERLESS, 0, 0, 0);
    const u32 borderless = open_win(r, kNewWindow);
    CHECK(borderless != 0);
    CHECK_EQ(r.get8(borderless + wd_BorderLeft), 1u);
    CHECK_EQ(r.get8(borderless + wd_BorderTop), 1u);
    CHECK_EQ(r.get8(borderless + wd_BorderRight), 1u);
    CHECK_EQ(r.get8(borderless + wd_BorderBottom), 1u);
}

void close_depth_size_hit_at_new_positions() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    put_new_window(r, kNewWindow, 40, 40, 200, 100,
                   WFLG_CLOSEGADGET | WFLG_DEPTHGADGET | WFLG_SIZEGADGET, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_CLOSEWINDOW);
    r.put16(kNewWindow + nw_MaxWidth, 0xFFFF);
    r.put16(kNewWindow + nw_MaxHeight, 0xFFFF);
    const u32 w1 = open_win(r, kNewWindow);
    CHECK(w1 != 0);

    put_new_window(r, kNewWindow, 100, 70, 160, 80, WFLG_DEPTHGADGET, 0, 0, 0);
    const u32 w2 = open_win(r, kNewWindow);
    CHECK(w2 != 0);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), w2);

    const Rect d2 = Intuition::depth_box_rect(100, 70, 160);
    const i32 d2_cx = (d2.x0 + d2.x1) / 2;
    const i32 d2_cy = (d2.y0 + d2.y1) / 2;
    press(r, d2_cx, d2_cy);
    release(r, d2_cx, d2_cy);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), w1);

    const Rect c1 = Intuition::close_box_rect(40, 40);
    const i32 c1_cx = (c1.x0 + c1.x1) / 2;
    const i32 c1_cy = (c1.y0 + c1.y1) / 2;
    press(r, c1_cx, c1_cy);
    release(r, c1_cx, c1_cy);
    const u32 close_msg = get_msg(r, r.get32(w1 + wd_UserPort));
    CHECK(close_msg != 0);
    CHECK_EQ(r.get32(close_msg + im_Class), IDCMP_CLOSEWINDOW);
    reply_msg(r, close_msg);

    const Rect s1 = Intuition::size_box_rect(40, 40, 200, 100);
    const i32 s1_cx = (s1.x0 + s1.x1) / 2;
    const i32 s1_cy = (s1.y0 + s1.y1) / 2;
    press(r, s1_cx, s1_cy);
    move_to(r, s1_cx + 20, s1_cy + 15);
    release(r, s1_cx + 20, s1_cy + 15);
    CHECK_EQ(r.get16(w1 + wd_Width), 220u);
    CHECK_EQ(r.get16(w1 + wd_Height), 115u);
}

void depth8_chrome_pixel_spot_checks() {
    GfxRig r;
    r.str(kTitle, "Screen");
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, kTitle);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    // The screen bar is shaded from top to bottom, over the label pen's
    // line.
    u32 prev_screen_bar = chrome::kScreenBar0;
    for (i32 y = 0; y <= 13; ++y) {
        const u32 p = screen_pixel(r, screen, 100, y);
        CHECK(p >= prev_screen_bar && p <= chrome::kScreenBar3);
        prev_screen_bar = p;
    }
    CHECK_EQ(screen_pixel(r, screen, 100, 0), static_cast<u32>(chrome::kScreenBar0));
    CHECK_EQ(prev_screen_bar, static_cast<u32>(chrome::kScreenBar3));
    CHECK_EQ(screen_pixel(r, screen, 100, 14), static_cast<u32>(chrome::kMenuLabelPen));

    r.str(kWinTitle, "H");
    put_new_window(r, kNewWindow, 40, 30, 220, 120,
                   WFLG_ACTIVATE | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET | WFLG_SIZEGADGET,
                   kWinTitle, 0, 0);
    const u32 w1 = open_win(r, kNewWindow);
    CHECK(w1 != 0);

    CHECK_EQ(screen_pixel(r, screen, 40, 30), 0u);
    CHECK_EQ(screen_pixel(r, screen, 43, 30), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 259, 30), 0u);
    CHECK_EQ(screen_pixel(r, screen, 256, 30), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 40, 149), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 259, 149), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 41, 60), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 258, 60), static_cast<u32>(chrome::kInactiveBar5));
    CHECK_EQ(screen_pixel(r, screen, 100, 148), static_cast<u32>(chrome::kInactiveBar5));
    CHECK_EQ(screen_pixel(r, screen, 42, 45), 0u);

    CHECK_EQ(screen_pixel(r, screen, 120, 31), static_cast<u32>(chrome::kFrameLight));
    u32 prev_bar = screen_pixel(r, screen, 120, 32);
    CHECK_EQ(prev_bar, static_cast<u32>(chrome::kActiveBar0));
    for (i32 row = 2; row <= 13; ++row) {
        const u32 p = screen_pixel(r, screen, 120, 30 + row);
        CHECK(p >= chrome::kActiveBar0 && p <= chrome::kActiveBar7);
        CHECK(p >= prev_bar);
        prev_bar = p;
    }
    CHECK_EQ(prev_bar, static_cast<u32>(chrome::kActiveBar7));
    CHECK_EQ(screen_pixel(r, screen, 120, 44), static_cast<u32>(chrome::kFrameDark));

    // The close button: outline, shaded body and the light square with its
    // dark outline.
    CHECK_EQ(screen_pixel(r, screen, 49, 32), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 45, 33), static_cast<u32>(chrome::kKnob0));
    CHECK_EQ(screen_pixel(r, screen, 45, 41), static_cast<u32>(chrome::kKnob2));
    CHECK_EQ(screen_pixel(r, screen, 49, 37), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 46, 37), static_cast<u32>(chrome::kFrameDark));
    // The depth button: outline, the shaded sheet behind and the light one
    // in front, each with its dark edge.
    CHECK_EQ(screen_pixel(r, screen, 250, 32), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 247, 34), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 248, 35), static_cast<u32>(chrome::kKnob2));
    CHECK_EQ(screen_pixel(r, screen, 249, 36), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 250, 37), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 59, 33), static_cast<u32>(chrome::kTitleActive));
    CHECK_EQ(screen_pixel(r, screen, 256, 146), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 255, 145), static_cast<u32>(chrome::kFrameLight));

    put_new_window(r, kNewWindow, 300, 30, 200, 100,
                   WFLG_ACTIVATE | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET, kWinTitle, 0, 0);
    const u32 w2 = open_win(r, kNewWindow);
    CHECK(w2 != 0);

    u32 prev_inact = screen_pixel(r, screen, 120, 32);
    CHECK_EQ(prev_inact, static_cast<u32>(chrome::kInactiveBar0));
    for (i32 row = 2; row <= 13; ++row) {
        const u32 p = screen_pixel(r, screen, 120, 30 + row);
        CHECK(p >= chrome::kInactiveBar0 && p <= chrome::kInactiveBar5);
        CHECK(p >= prev_inact);
        prev_inact = p;
    }
    CHECK_EQ(prev_inact, static_cast<u32>(chrome::kInactiveBar5));
    // An inactive window keeps the buttons' bodies and greys their symbols.
    CHECK_EQ(screen_pixel(r, screen, 49, 32), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 45, 33), static_cast<u32>(chrome::kKnob0));
    CHECK_EQ(screen_pixel(r, screen, 49, 37), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 46, 37), static_cast<u32>(chrome::kTitleInactive));
    CHECK_EQ(screen_pixel(r, screen, 250, 32), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 249, 36), static_cast<u32>(chrome::kTitleInactive));
    CHECK_EQ(screen_pixel(r, screen, 250, 37), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 59, 33), static_cast<u32>(chrome::kTitleInactive));
    CHECK_EQ(screen_pixel(r, screen, 400, 32), static_cast<u32>(chrome::kActiveBar0));
    CHECK_EQ(screen_pixel(r, screen, 400, 43), static_cast<u32>(chrome::kActiveBar7));
}

void depth8_prop_gadget_chrome_pixels() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_prop_info(r, kProp2, AUTOKNOB | FREEVERT | PROPBORDERLESS, 0, 0, MAXBODY, MAXBODY / 4);
    put_prop_info(r, kProp3, AUTOKNOB | FREEHORIZ, 0, 0, MAXBODY / 4, MAXBODY);
    put_gadget(r, kGad1, kGad2, 20, 20, 12, 40, 0, 0, GTYP_PROPGADGET, kProp1);
    put_gadget(r, kGad2, kGad3, 50, 20, 12, 82, 0, 0, GTYP_PROPGADGET, kProp2);
    put_gadget(r, kGad3, 0, 80, 20, 82, 12, 0, 0, GTYP_PROPGADGET, kProp3);

    put_new_window(r, kNewWindow, 50, 50, 220, 140, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    // kGad1: knob y=21..29 (height 9, no grip), track y=30..58.
    CHECK_EQ(window_pixel(r, window, 20, 20), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(window_pixel(r, window, 20, 50), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(window_pixel(r, window, 25, 50), static_cast<u32>(chrome::kTrack));
    CHECK_EQ(window_pixel(r, window, 21, 21), static_cast<u32>(chrome::kTrack));
    CHECK_EQ(window_pixel(r, window, 23, 21), static_cast<u32>(chrome::kFrameDark));
    const u32 k1_centre = window_pixel(r, window, 25, 25);
    CHECK(k1_centre >= chrome::kKnob0 && k1_centre <= chrome::kKnob2);
    CHECK_EQ(window_pixel(r, window, 25, 22), static_cast<u32>(chrome::kKnob0));
    CHECK_EQ(window_pixel(r, window, 25, 28), static_cast<u32>(chrome::kKnob2));

    // Selecting/dragging kGad1 switches knob to kActiveBar2..kActiveBar5.
    press(r, 75, 75);
    const u32 k1_drag = window_pixel(r, window, 25, 25);
    CHECK(k1_drag >= chrome::kActiveBar2 && k1_drag <= chrome::kActiveBar5);
    release(r, 75, 75);
    const u32 k1_rel = window_pixel(r, window, 25, 25);
    CHECK(k1_rel >= chrome::kKnob0 && k1_rel <= chrome::kKnob2);

    // kGad2: PROPBORDERLESS, knob y=21..40 (height 20 >= 12, 3 grip lines at y=28,30,32).
    CHECK_EQ(window_pixel(r, window, 50, 20), static_cast<u32>(chrome::kTrack));
    CHECK_EQ(window_pixel(r, window, 55, 28), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(window_pixel(r, window, 55, 30), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(window_pixel(r, window, 55, 32), static_cast<u32>(chrome::kFrameDark));
    const u32 k2_fill = window_pixel(r, window, 55, 29);
    CHECK(k2_fill >= chrome::kKnob0 && k2_fill <= chrome::kKnob2);

    // kGad3: FREEHORIZ-only, knob x=81..99, y=21..30 (width 19 >= 12, 3 grip lines at x=88,90,92).
    CHECK_EQ(window_pixel(r, window, 82, 25), static_cast<u32>(chrome::kKnob0));
    CHECK_EQ(window_pixel(r, window, 98, 25), static_cast<u32>(chrome::kKnob2));
    CHECK_EQ(window_pixel(r, window, 88, 25), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(window_pixel(r, window, 90, 25), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(window_pixel(r, window, 92, 25), static_cast<u32>(chrome::kFrameDark));
}

void depth2_fallback_chrome_pens() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_gadget(r, kGad1, 0, 20, 20, 12, 40, 0, 0, GTYP_PROPGADGET, kProp1);
    r.str(kWinTitle, "H");
    put_new_window(r, kNewWindow, 20, 20, 200, 100,
                   WFLG_ACTIVATE | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET, kWinTitle, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 active = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(active != 0);

    // The active window: SHINEPEN (2) edge, FILLPEN (3) bar, FILLTEXTPEN (1) title.
    CHECK_EQ(screen_pixel(r, screen, 20, 20), 2u);
    CHECK_EQ(screen_pixel(r, screen, 100, 25), 3u);
    CHECK_EQ(screen_pixel(r, screen, 39, 23), 1u);
    // The close image: its glyph etched in SHADOWPEN and SHINEPEN, the fill
    // pen inside and round it, and the groove that ends its cell.
    CHECK_EQ(screen_pixel(r, screen, 24, 27), 1u);
    CHECK_EQ(screen_pixel(r, screen, 30, 27), 2u);
    CHECK_EQ(screen_pixel(r, screen, 27, 27), 3u);
    CHECK_EQ(screen_pixel(r, screen, 22, 27), 3u);
    CHECK_EQ(screen_pixel(r, screen, 35, 27), 1u);
    CHECK_EQ(screen_pixel(r, screen, 36, 27), 2u);
    // The knob: SHINEPEN on top, BACKGROUNDPEN inside its edges and in the container.
    CHECK_EQ(window_pixel(r, active, 25, 21), 2u);
    CHECK_EQ(window_pixel(r, active, 25, 25), 0u);
    CHECK_EQ(window_pixel(r, active, 25, 50), 0u);

    // The inactive window: BACKGROUNDPEN (0) bar, TEXTPEN (1) title.
    put_new_window(r, kNewWindow, 260, 20, 160, 80, WFLG_CLOSEGADGET, kWinTitle, 0, 0);
    const u32 inactive = open_win(r, kNewWindow);
    CHECK(inactive != 0);
    CHECK_EQ(screen_pixel(r, screen, 320, 25), 0u);
    CHECK_EQ(screen_pixel(r, screen, 260, 20), 2u);
    CHECK_EQ(screen_pixel(r, screen, 279, 23), 1u);
}

void the_look_follows_the_number_of_planes() {
    CHECK(chrome::style_for_depth(1) == chrome::Style::Classic);
    CHECK(chrome::style_for_depth(4) == chrome::Style::Classic);
    for (u32 depth = 5; depth <= 8; ++depth) {
        CHECK(chrome::style_for_depth(depth) == chrome::Style::Modern);
    }
}

// The classic chrome is drawn in the pens of the screen's DrawInfo once one is
// made, and until then in the pens IPrefs sent for the screen's depth.
void classic_chrome_follows_the_draw_info_or_else_the_pen_prefs() {
    GfxRig r;
    const u32 size = put_pen_prefs(r, 0, 3);
    set_iprefs(r, kIPrefs, size, 9);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    // The prefs' BARBLOCKPEN.
    CHECK_EQ(screen_pixel(r, screen, 5, 5), 3u);

    // Once there is a DrawInfo, its FILLPEN fills the frame of an active
    // window and its BACKGROUNDPEN that of an inactive one.
    const u32 pens = r.get32(r.intuition.screen_draw_info(screen) + dri_Pens);
    r.put16(pens + 5 * 2, 2);
    r.put16(pens + 7 * 2, 1);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    CHECK(open_win(r, kNewWindow) != 0);
    put_new_window(r, kNewWindow, 300, 60, 200, 100, 0, 0, 0, 0);
    CHECK(open_win(r, kNewWindow) != 0);
    CHECK_EQ(screen_pixel(r, screen, 100, 65), 2u);
    CHECK_EQ(screen_pixel(r, screen, 350, 65), 1u);
}

// Activating a window gives its borders the fill pen, as it does its bar, and
// the window that gives up the activation the background pen. The right
// border of a window with a size gadget is wide enough to show it.
void classic_borders_change_colour_with_the_activation() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 30, 30, 180, 100, WFLG_ACTIVATE | WFLG_SIZEGADGET, 0, 0, 0);
    const u32 first = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 250, 30, 180, 100, WFLG_SIZEGADGET, 0, 0, 0);
    const u32 second = open_win(r, kNewWindow);
    CHECK(first != 0 && second != 0);
    CHECK_EQ(r.intuition.active_window(), first);
    CHECK_EQ(screen_pixel(r, screen, 30 + 180 - 8, 30 + 50), 3u);
    CHECK_EQ(screen_pixel(r, screen, 250 + 180 - 8, 30 + 50), 0u);

    press(r, 300, 80);
    release(r, 300, 80);
    CHECK_EQ(r.intuition.active_window(), second);
    CHECK_EQ(screen_pixel(r, screen, 30 + 180 - 8, 30 + 50), 0u);
    CHECK_EQ(screen_pixel(r, screen, 250 + 180 - 8, 30 + 50), 3u);
}

// Text a program puts in JAM2 on a window's title bar, in the pen the bar
// of a 3.1 screen is filled with, FILLPEN when the window is active and
// BACKGROUNDPEN when not, shows the bar as it is drawn behind its glyphs.
// Text in another pen, or anywhere outside the bar, still fills its box.
void text_in_the_bar_pen_on_a_window_bar_shows_the_bar_behind_it() {
    constexpr u32 kChars = kData + 0x2900;
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 pens = r.get32(r.intuition.screen_draw_info(screen) + dri_Pens);
    const u32 fill = r.get16(pens + 5 * 2);
    const u32 fill_text = r.get16(pens + 6 * 2);
    const u32 background = r.get16(pens + 7 * 2);
    put_new_window(r, kNewWindow, 50, 60, 300, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 active = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 50, 200, 300, 100, 0, 0, 0, 0);
    const u32 inactive = open_win(r, kNewWindow);
    CHECK(active != 0 && inactive != 0);
    CHECK_EQ(r.intuition.active_window(), active);
    r.str(kChars, "66, 17");

    // The text's box: 8 columns a character from x, the font's 8 rows
    // from the bar's top.
    const auto text = [&](u32 window, u32 front, u32 back, i32 x, i32 baseline) {
        const u32 rp = r.get32(window + wd_RPort);
        r.graphics.set_pens(rp, front, back, JAM2);
        r.graphics.move(rp, x, baseline);
        r.cpu().a[1] = rp;
        r.cpu().a[0] = kChars;
        r.cpu().d[0] = 6;
        CHECK_EQ(r.call(Base::Graphics, graphics_lvo::Text), ExitReason::Halt);
    };
    const auto bar = [&](u32 window) {
        std::vector<u32> pixels;
        for (i32 y = 1; y <= 8; ++y) {
            for (i32 x = 100; x < 148; ++x) {
                pixels.push_back(window_pixel(r, window, x, y));
            }
        }
        return pixels;
    };
    // The box keeps the bar's pixels wherever no glyph is, and the glyphs
    // are there.
    const auto shows_bar = [&](u32 window, const std::vector<u32>& before, u32 front) {
        u32 glyph = 0;
        u32 i = 0;
        for (i32 y = 1; y <= 8; ++y) {
            for (i32 x = 100; x < 148; ++x, ++i) {
                const u32 now = window_pixel(r, window, x, y);
                if (now != before[i]) {
                    CHECK_EQ(now, front);
                    ++glyph;
                }
            }
        }
        CHECK(glyph > 20);
    };

    const std::vector<u32> active_bar = bar(active);
    // The bar is no flat fill of FILLPEN, so a filled box would show.
    bool flat = true;
    for (const u32 pixel : active_bar) {
        flat = flat && pixel == fill;
    }
    CHECK(!flat);
    text(active, fill_text, fill, 100, 8);
    shows_bar(active, active_bar, fill_text);
    // New text over the old has the bar back where the old glyphs were.
    r.str(kChars, "      ");
    text(active, fill_text, fill, 100, 8);
    CHECK(bar(active) == active_bar);
    r.str(kChars, "66, 17");

    const std::vector<u32> inactive_bar = bar(inactive);
    text(inactive, fill_text, background, 100, 8);
    shows_bar(inactive, inactive_bar, fill_text);

    // FILLPEN on the inactive bar is no bar pen: the box is filled.
    text(inactive, fill_text, fill, 100, 8);
    u32 filled = 0;
    for (const u32 pixel : bar(inactive)) {
        filled += pixel == fill ? 1 : 0;
    }
    CHECK(filled > 100);
    // Under the bar the box is filled as ever.
    text(active, fill_text, fill, 100, 40);
    CHECK_EQ(window_pixel(r, active, 100, 35), fill);
    CHECK_EQ(window_pixel(r, active, 147, 35), fill);
}

// A classic knob is BACKGROUNDPEN, and FILLPEN while it is dragged.
void classic_knob_takes_the_fill_pen_while_dragged() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
    put_gadget(r, kGad1, 0, 20, 20, 12, 40, 0, GACT_IMMEDIATE | GACT_RELVERIFY,
               GTYP_PROPGADGET, kProp1);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, kGad1);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    CHECK_EQ(window_pixel(r, window, 25, 25), 0u);
    press(r, 75, 75);
    CHECK_EQ(window_pixel(r, window, 25, 25), 3u);
    release(r, 75, 75);
    CHECK_EQ(window_pixel(r, window, 25, 25), 0u);
}

void activation_switch_redraws_both_bars() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    put_new_window(r, kNewWindow, 30, 30, 180, 100, WFLG_ACTIVATE | WFLG_CLOSEGADGET, 0, 0, 0);
    const u32 w1 = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 250, 30, 180, 100, WFLG_CLOSEGADGET, 0, 0, 0);
    const u32 w2 = open_win(r, kNewWindow);
    CHECK(w1 != 0 && w2 != 0);
    CHECK_EQ(r.intuition.active_window(), w1);
    CHECK_EQ(screen_pixel(r, screen, 120, 32), static_cast<u32>(chrome::kActiveBar0));
    CHECK_EQ(screen_pixel(r, screen, 340, 32), static_cast<u32>(chrome::kInactiveBar0));

    r.refreshes.clear();
    press(r, 300, 80);
    release(r, 300, 80);
    CHECK_EQ(r.intuition.active_window(), w2);
    CHECK_EQ(r.refreshes.size(), 1u);
    CHECK_EQ(screen_pixel(r, screen, 120, 32), static_cast<u32>(chrome::kInactiveBar0));
    CHECK_EQ(screen_pixel(r, screen, 120, 43), static_cast<u32>(chrome::kInactiveBar5));
    CHECK_EQ(screen_pixel(r, screen, 340, 32), static_cast<u32>(chrome::kActiveBar0));
    CHECK_EQ(screen_pixel(r, screen, 340, 43), static_cast<u32>(chrome::kActiveBar7));
}

void bar_buttons_are_centred_and_mirror_each_other() {
    const Rect close_box = chrome::close_button_box();
    const Rect depth_box = chrome::depth_button_box(200);
    const chrome::Metrics topaz{};
    CHECK_EQ(close_box.x1 - close_box.x0 + 1, topaz.button_width());
    CHECK_EQ(close_box.y1 - close_box.y0 + 1, topaz.button_height());
    CHECK_EQ(depth_box.x1 - depth_box.x0 + 1, topaz.button_width());
    CHECK_EQ(depth_box.y0, close_box.y0);
    CHECK_EQ(depth_box.y1, close_box.y1);
    // Row 0 is the frame and row bar_height() the line under the bar.
    CHECK_EQ(close_box.y0 - 1, topaz.bar_height() - 1 - close_box.y1);
    CHECK_EQ(close_box.x0, 199 - depth_box.x1);

    const Rect close_hit = Intuition::close_box_rect(50, 60);
    const Rect depth_hit = Intuition::depth_box_rect(50, 60, 200);
    CHECK_EQ(close_hit.x0, 50 + close_box.x0);
    CHECK_EQ(close_hit.y0, 60 + close_box.y0);
    CHECK_EQ(close_hit.x1, 50 + close_box.x1);
    CHECK_EQ(close_hit.y1, 60 + close_box.y1);
    CHECK_EQ(depth_hit.x0, 50 + depth_box.x0);
    CHECK_EQ(depth_hit.y0, 60 + depth_box.y0);
    CHECK_EQ(depth_hit.x1, 50 + depth_box.x1);
    CHECK_EQ(depth_hit.y1, 60 + depth_box.y1);
}

bool held_shade(u32 pen) { return pen >= chrome::kActiveBar2 && pen <= chrome::kActiveBar5; }

bool knob_shade(u32 pen) { return pen >= chrome::kKnob0 && pen <= chrome::kKnob2; }

void held_bar_button_shows_pressed_while_the_pointer_is_over_it() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100,
                   WFLG_ACTIVATE | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_CLOSEWINDOW);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    const Rect close_box = Intuition::close_box_rect(50, 60);
    const Rect depth_box = Intuition::depth_box_rect(50, 60, 200);
    const i32 close_cx = (close_box.x0 + close_box.x1) / 2;
    const i32 depth_cx = (depth_box.x0 + depth_box.x1) / 2;
    const i32 cy = (close_box.y0 + close_box.y1) / 2;
    // A pixel of each body beside its symbol.
    const i32 close_body = close_box.x0 + 2;
    const i32 depth_body = depth_box.x0 + 1;
    CHECK(knob_shade(screen_pixel(r, screen, close_body, cy)));
    CHECK(knob_shade(screen_pixel(r, screen, depth_body, cy)));

    press(r, close_cx, cy);
    CHECK(held_shade(screen_pixel(r, screen, close_body, cy)));
    // Held, the square's outline turns light and its face dark.
    CHECK_EQ(screen_pixel(r, screen, close_cx - 3, cy), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, close_cx, cy), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, close_cx, close_box.y0),
             static_cast<u32>(chrome::kFrameDark));
    CHECK(knob_shade(screen_pixel(r, screen, depth_body, cy)));

    // Off the button it rises again, and back over it it goes down again.
    move_to(r, close_box.x1 + 10, cy);
    CHECK(knob_shade(screen_pixel(r, screen, close_body, cy)));
    CHECK_EQ(screen_pixel(r, screen, close_cx - 3, cy), static_cast<u32>(chrome::kFrameDark));
    move_to(r, close_cx, cy);
    CHECK(held_shade(screen_pixel(r, screen, close_body, cy)));
    release(r, close_cx, cy);
    CHECK(knob_shade(screen_pixel(r, screen, close_body, cy)));
    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_CLOSEWINDOW);
    reply_msg(r, msg);

    press(r, depth_cx, cy);
    CHECK(held_shade(screen_pixel(r, screen, depth_body, cy)));
    CHECK_EQ(screen_pixel(r, screen, depth_cx + 1, cy + 1),
             static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, depth_cx - 3, cy - 3),
             static_cast<u32>(chrome::kFrameLight));
    CHECK(knob_shade(screen_pixel(r, screen, close_body, cy)));
    // Released off the button, it rises and the window stays where it is.
    move_to(r, depth_cx, depth_box.y1 + 30);
    CHECK(knob_shade(screen_pixel(r, screen, depth_body, cy)));
    release(r, depth_cx, depth_box.y1 + 30);
    CHECK(knob_shade(screen_pixel(r, screen, depth_body, cy)));
    CHECK_EQ(r.get32(screen + sc_FirstWindow), window);
    CHECK_EQ(get_msg(r, port), 0u);
}

void held_bar_button_sinks_on_a_four_colour_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100,
                   WFLG_ACTIVATE | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    const Rect depth_box = Intuition::depth_box_rect(50, 60, 200);
    const i32 cx = (depth_box.x0 + depth_box.x1) / 2;
    const i32 cy = (depth_box.y0 + depth_box.y1) / 2;
    const i32 right = 50 + 200 - 1;
    const i32 top = 60;
    const i32 under = top + chrome::Metrics{}.bar_height();
    // Raised: after the SHADOWPEN line that ends the title, the button's
    // SHINEPEN edge on the left and along the top, the window's SHADOWPEN
    // edge on the right and the line under the bar, and FILLPEN (3)
    // between.
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0 + 1, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0 + 2, cy), 3u);
    CHECK_EQ(screen_pixel(r, screen, right, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, right - 1, cy), 3u);
    CHECK_EQ(screen_pixel(r, screen, cx, top), 2u);
    CHECK_EQ(screen_pixel(r, screen, cx, under), 1u);
    press(r, cx, cy);
    // Held, it is sunken: its edges swap their pens, and the dark line that
    // ends the title stays.
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0 + 1, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0 + 2, cy), 3u);
    CHECK_EQ(screen_pixel(r, screen, right, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, right - 1, cy), 3u);
    CHECK_EQ(screen_pixel(r, screen, cx, top), 1u);
    CHECK_EQ(screen_pixel(r, screen, cx, under), 2u);
    release(r, cx, cy);
    CHECK_EQ(screen_pixel(r, screen, depth_box.x0 + 1, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, right, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, cx, top), 2u);
    CHECK_EQ(screen_pixel(r, screen, cx, under), 1u);
}

void fill_backdrop_rect(GfxRig& r, u32 screen, i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
    const u32 brp = r.intuition.backdrop_rastport(screen);
    CHECK(brp != 0);
    r.graphics.set_pens(brp, pen, 0, JAM2);
    r.graphics.rect_fill(brp, x0, y0, x1, y1);
}

void fill_window_rect(GfxRig& r, u32 window, i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
    const u32 rp = r.get32(window + wd_RPort);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = pen;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = static_cast<u32>(x0);
    r.cpu().d[1] = static_cast<u32>(y0);
    r.cpu().d[2] = static_cast<u32>(x1);
    r.cpu().d[3] = static_cast<u32>(y1);
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);
}

u32 rgb24_luminance(u32 rgb24) {
    const u32 r = (rgb24 >> 16) & 0xFF;
    const u32 g = (rgb24 >> 8) & 0xFF;
    const u32 b = rgb24 & 0xFF;
    return 299u * r + 587u * g + 114u * b;
}

void rounded_top_corners_on_depth8_show_backdrop_and_chrome() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    fill_backdrop_rect(r, screen, 0, 15, 639, 399, 5);

    put_new_window(r, kNewWindow, 50, 40, 120, 80, WFLG_ACTIVATE | WFLG_CLOSEGADGET, 0, 0, 0);
    const u32 win = open_win(r, kNewWindow);
    CHECK(win != 0);

    // Top-left cut corner pixels show the backdrop (pen 5).
    for (i32 x = 50; x <= 52; ++x) {
        CHECK_EQ(screen_pixel(r, screen, x, 40), 5u);
    }
    CHECK_EQ(screen_pixel(r, screen, 50, 41), 5u);
    CHECK_EQ(screen_pixel(r, screen, 51, 41), 5u);
    CHECK_EQ(screen_pixel(r, screen, 50, 42), 5u);

    // Top-right cut corner pixels show the backdrop (pen 5).
    for (i32 x = 167; x <= 169; ++x) {
        CHECK_EQ(screen_pixel(r, screen, x, 40), 5u);
    }
    CHECK_EQ(screen_pixel(r, screen, 168, 41), 5u);
    CHECK_EQ(screen_pixel(r, screen, 169, 41), 5u);
    CHECK_EQ(screen_pixel(r, screen, 169, 42), 5u);

    // Pixels just inside the cut corners show window chrome.
    CHECK_EQ(screen_pixel(r, screen, 53, 40), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 52, 41), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 53, 41), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 51, 42), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 166, 40), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 167, 41), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 168, 42), static_cast<u32>(chrome::kFrameDark));

    // Bottom corners stay square.
    CHECK_EQ(screen_pixel(r, screen, 50, 119), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 169, 119), static_cast<u32>(chrome::kFrameDark));

    // Borderless window on an 8-plane screen gets no corner cut.
    put_new_window(r, kNewWindow, 220, 40, 80, 60, WFLG_BORDERLESS, 0, 0, 0);
    const u32 borderless = open_win(r, kNewWindow);
    CHECK(borderless != 0);
    CHECK_EQ(screen_pixel(r, screen, 220, 40), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 299, 40), static_cast<u32>(chrome::kFrameDark));
}

void drop_shadow_darkens_backdrop_and_behind_window_only() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    fill_backdrop_rect(r, screen, 0, 15, 639, 399, 5);

    const u8* strong = nullptr;
    const u8* light = nullptr;
    CHECK(r.intuition.shade_tables(screen, strong, light));
    CHECK(strong[5] != 5u && light[5] != 5u);
    CHECK(strong[2] != 2u && light[2] != 2u);

    // Back window filled with pen 2 inside its interior.
    put_new_window(r, kNewWindow, 150, 80, 140, 90, 0, 0, 0, 0);
    const u32 back_win = open_win(r, kNewWindow);
    CHECK(back_win != 0);
    fill_window_rect(r, back_win, 4, 16, 135, 85, 2);

    // Front window: left=60, top=50, width=120, height=80 -> right=179, bottom=129.
    put_new_window(r, kNewWindow, 60, 50, 120, 80, WFLG_ACTIVATE, 0, 0, 0);
    const u32 front_win = open_win(r, kNewWindow);
    CHECK(front_win != 0);

    // Shadow over backdrop (above back_win at y=60, and left of back_win at x=70,y=131..133).
    CHECK_EQ(screen_pixel(r, screen, 180, 60), static_cast<u32>(strong[5]));
    CHECK_EQ(screen_pixel(r, screen, 181, 60), static_cast<u32>(strong[5]));
    CHECK_EQ(screen_pixel(r, screen, 182, 60), static_cast<u32>(light[5]));
    CHECK_EQ(screen_pixel(r, screen, 183, 60), static_cast<u32>(light[5]));
    CHECK_EQ(screen_pixel(r, screen, 70, 130), static_cast<u32>(strong[5]));
    CHECK_EQ(screen_pixel(r, screen, 70, 131), static_cast<u32>(strong[5]));
    CHECK_EQ(screen_pixel(r, screen, 70, 132), static_cast<u32>(light[5]));
    CHECK_EQ(screen_pixel(r, screen, 70, 133), static_cast<u32>(light[5]));

    // Areas outside the shadow band remain untouched backdrop pen 5.
    CHECK_EQ(screen_pixel(r, screen, 59, 60), 5u);
    CHECK_EQ(screen_pixel(r, screen, 180, 53), 5u);
    CHECK_EQ(screen_pixel(r, screen, 181, 50), 5u);
    CHECK_EQ(screen_pixel(r, screen, 63, 130), 5u);
    CHECK_EQ(screen_pixel(r, screen, 184, 60), 5u);

    // Shadow over back_win's interior (pen 2) at y=100, right+1..right+4 (x=180..183).
    CHECK_EQ(screen_pixel(r, screen, 181, 100), static_cast<u32>(strong[2]));
    CHECK_EQ(screen_pixel(r, screen, 183, 100), static_cast<u32>(light[2]));
    // Corner square over back_win (x=180..183, y=130..133): inner 2x2 strong, rest light.
    CHECK_EQ(screen_pixel(r, screen, 181, 131), static_cast<u32>(strong[2]));
    CHECK_EQ(screen_pixel(r, screen, 182, 131), static_cast<u32>(light[2]));
    CHECK_EQ(screen_pixel(r, screen, 181, 132), static_cast<u32>(light[2]));
    CHECK_EQ(screen_pixel(r, screen, 183, 133), static_cast<u32>(light[2]));

    // front_win's own pixels are never darkened.
    CHECK_EQ(screen_pixel(r, screen, 80, 80), 0u);
    CHECK_EQ(screen_pixel(r, screen, 179, 129), static_cast<u32>(chrome::kFrameDark));

    // Backdrop and borderless windows get no shadow.
    put_new_window(r, kNewWindow, 330, 50, 80, 60, WFLG_BACKDROP, 0, 0, 0);
    CHECK(open_win(r, kNewWindow) != 0);
    CHECK_EQ(screen_pixel(r, screen, 411, 70), 5u);
    CHECK_EQ(screen_pixel(r, screen, 350, 111), 5u);

    put_new_window(r, kNewWindow, 440, 50, 80, 60, WFLG_BORDERLESS, 0, 0, 0);
    CHECK(open_win(r, kNewWindow) != 0);
    CHECK_EQ(screen_pixel(r, screen, 521, 70), 5u);
    CHECK_EQ(screen_pixel(r, screen, 460, 111), 5u);
}

void moving_and_closing_window_removes_old_shadow() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    fill_backdrop_rect(r, screen, 0, 15, 639, 399, 5);

    const u8* strong = nullptr;
    const u8* light = nullptr;
    CHECK(r.intuition.shade_tables(screen, strong, light));

    // Window at (60, 50, 100, 60) -> right=159, bottom=109.
    r.refreshes.clear();
    put_new_window(r, kNewWindow, 60, 50, 100, 60, WFLG_ACTIVATE | WFLG_DRAGBAR, 0, 0, 0);
    const u32 win = open_win(r, kNewWindow);
    CHECK(win != 0);
    CHECK(refreshed(r, screen, 60, 50, 163, 113));
    CHECK_EQ(screen_pixel(r, screen, 161, 60), static_cast<u32>(strong[5]));
    CHECK_EQ(screen_pixel(r, screen, 100, 113), static_cast<u32>(light[5]));

    // MoveWindow-style move restores old shadow area to plain backdrop.
    r.refreshes.clear();
    r.intuition.move_window_to(win, 200, 150);
    CHECK(refreshed(r, screen, 60, 50, 303, 213));
    CHECK_EQ(screen_pixel(r, screen, 161, 60), 5u);
    CHECK_EQ(screen_pixel(r, screen, 100, 113), 5u);
    CHECK_EQ(screen_pixel(r, screen, 301, 160), static_cast<u32>(strong[5]));
    CHECK_EQ(screen_pixel(r, screen, 240, 213), static_cast<u32>(light[5]));

    // Drag path also restores old shadow area.
    press(r, 230, 156);
    move_to(r, 330, 206);
    release(r, 330, 206);
    CHECK_EQ(r.get16(win + wd_LeftEdge), 300u);
    CHECK_EQ(r.get16(win + wd_TopEdge), 200u);
    CHECK_EQ(screen_pixel(r, screen, 301, 160), 5u);
    CHECK_EQ(screen_pixel(r, screen, 240, 213), 5u);
    CHECK_EQ(screen_pixel(r, screen, 401, 210), static_cast<u32>(strong[5]));
    CHECK_EQ(screen_pixel(r, screen, 340, 263), static_cast<u32>(light[5]));

    // Closing the window removes its shadow cleanly.
    r.refreshes.clear();
    r.cpu().a[0] = win;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK(refreshed(r, screen, 300, 200, 403, 263));
    CHECK_EQ(screen_pixel(r, screen, 401, 210), 5u);
    CHECK_EQ(screen_pixel(r, screen, 340, 263), 5u);
}

u32 chrome_pen_on(u32 logical, u32 depth) {
    return chrome::physical_pen(static_cast<u8>(logical), depth);
}

// The chrome pens of an eight-plane screen reach a screen of fewer planes at
// physical_pen: all of them at the top of the ColorMap on seven and six planes,
// the mirrors there and 12 shared pens below them on five.
void chrome_pens_find_their_place_on_every_depth() {
    for (u32 logical = chrome::kScreenBar0; logical < 256; ++logical) {
        CHECK_EQ(chrome_pen_on(logical, 8), logical);
        CHECK_EQ(chrome_pen_on(logical, 7), logical - 128);
        CHECK_EQ(chrome_pen_on(logical, 6), logical - 192);
        CHECK_EQ(chrome_pen_on(logical, 4), logical);
    }
    CHECK_EQ(chrome_pen_on(15, 5), 15u);
    CHECK_EQ(chrome_pen_on(15, 8), 15u);

    bool used[32]{};
    for (u32 logical = chrome::kScreenBar0; logical < chrome::kTopPenBase; ++logical) {
        const u32 pen = chrome_pen_on(logical, 5);
        CHECK(pen >= 16 && pen <= 27);
        used[pen] = true;
    }
    for (u32 pen = 16; pen <= 27; ++pen) {
        CHECK(used[pen]);
    }
    for (u32 pen = 0; pen < chrome::kTopPens; ++pen) {
        CHECK_EQ(chrome_pen_on(chrome::top_pen(static_cast<u8>(pen)), 5), 28 + pen);
    }

    const auto same = [](u32 a, u32 b) { return chrome_pen_on(a, 5) == chrome_pen_on(b, 5); };
    // The active bar's 8 steps go 3, 2 and 3, the inactive bar's 6 by 3, the
    // screen bar's 4 two and two and the knob's 3 by 2 and 1.
    CHECK(same(chrome::kActiveBar0, chrome::kActiveBar2));
    CHECK(!same(chrome::kActiveBar2, chrome::kActiveBar3));
    CHECK(same(chrome::kActiveBar3, chrome::kActiveBar4));
    CHECK(!same(chrome::kActiveBar4, chrome::kActiveBar5));
    CHECK(same(chrome::kActiveBar5, chrome::kActiveBar7));
    CHECK(same(chrome::kInactiveBar0, chrome::kInactiveBar2));
    CHECK(!same(chrome::kInactiveBar2, chrome::kInactiveBar3));
    CHECK(same(chrome::kInactiveBar3, chrome::kInactiveBar5));
    CHECK(same(chrome::kScreenBar0, chrome::kScreenBar1));
    CHECK(!same(chrome::kScreenBar1, chrome::kScreenBar2));
    CHECK(same(chrome::kScreenBar2, chrome::kScreenBar3));
    CHECK(same(chrome::kKnob0, chrome::kKnob1));
    CHECK(!same(chrome::kKnob1, chrome::kKnob2));
    // The menu's label and lit text share the dark pen with the frame's dark
    // edge and the titles, its paper the light pen with the frame's light edge,
    // the ghost has its own, and the track is the inactive bar's darker pen.
    CHECK(same(chrome::kMenuLabelPen, chrome::kMenuLitPen));
    CHECK(same(chrome::kMenuLabelPen, chrome::kFrameDark));
    CHECK(same(chrome::kMenuLabelPen, chrome::kTitleActive));
    CHECK(same(chrome::kMenuLabelPen, chrome::kTitleInactive));
    CHECK(same(chrome::kMenuPaperPen, chrome::kFrameLight));
    CHECK(!same(chrome::kMenuGhostPen, chrome::kMenuPaperPen));
    CHECK(!same(chrome::kMenuGhostPen, chrome::kMenuLabelPen));
    CHECK(same(chrome::kTrack, chrome::kInactiveBar5));

    // A shared pen has the colour of the middle one of the pens it stands for.
    CHECK_EQ(chrome::logical_pen(chrome_pen_on(chrome::kActiveBar0, 5), 5),
             static_cast<u32>(chrome::kActiveBar1));
    CHECK_EQ(chrome::logical_pen(chrome_pen_on(chrome::kActiveBar3, 5), 5),
             static_cast<u32>(chrome::kActiveBar4));
    CHECK_EQ(chrome::logical_pen(chrome_pen_on(chrome::kActiveBar7, 5), 5),
             static_cast<u32>(chrome::kActiveBar6));
    CHECK_EQ(chrome::logical_pen(chrome_pen_on(chrome::kInactiveBar5, 5), 5),
             static_cast<u32>(chrome::kInactiveBar4));
    CHECK_EQ(chrome::logical_pen(chrome_pen_on(chrome::kFrameDark, 5), 5),
             static_cast<u32>(chrome::kMenuLabelPen));
    // The pens below the chrome range have no chrome pen.
    CHECK_EQ(chrome::logical_pen(15, 5), 0u);
    CHECK_EQ(chrome::logical_pen(27, 6), 0u);
    CHECK_EQ(chrome::logical_pen(91, 7), 0u);
    CHECK_EQ(chrome::logical_pen(219, 8), 0u);
    CHECK_EQ(chrome::logical_pen(220, 8), static_cast<u32>(chrome::kScreenBar0));
}

// What a 5, 6 or 7 plane screen draws of a window: the modern look in the pens
// physical_pen gives the chrome there.
void check_modern_window_chrome(u32 depth) {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const auto pen = [depth](u32 logical) { return chrome_pen_on(logical, depth); };

    // The screen bar is shaded from top to bottom, over the label pen's line.
    CHECK_EQ(screen_pixel(r, screen, 100, 0), pen(chrome::kScreenBar0));
    CHECK_EQ(screen_pixel(r, screen, 100, 13), pen(chrome::kScreenBar3));
    CHECK_EQ(screen_pixel(r, screen, 100, 14), pen(chrome::kMenuLabelPen));

    r.str(kWinTitle, "H");
    put_new_window(r, kNewWindow, 40, 30, 220, 120,
                   WFLG_ACTIVATE | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET | WFLG_SIZEGADGET,
                   kWinTitle, 0, 0);
    CHECK(open_win(r, kNewWindow) != 0);

    // The cut corner shows the backdrop, the outline is dark, the left border
    // light and the others the inactive bar's pen.
    CHECK_EQ(screen_pixel(r, screen, 40, 30), 0u);
    CHECK_EQ(screen_pixel(r, screen, 43, 30), pen(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 40, 149), pen(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 41, 60), pen(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 258, 60), pen(chrome::kInactiveBar5));
    CHECK_EQ(screen_pixel(r, screen, 100, 148), pen(chrome::kInactiveBar5));
    CHECK_EQ(screen_pixel(r, screen, 42, 45), 0u);

    // The active title bar: a light line, the bar from its first step to its
    // last, and a dark line.
    CHECK_EQ(screen_pixel(r, screen, 120, 31), pen(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 120, 32), pen(chrome::kActiveBar0));
    CHECK_EQ(screen_pixel(r, screen, 120, 43), pen(chrome::kActiveBar7));
    CHECK_EQ(screen_pixel(r, screen, 120, 44), pen(chrome::kFrameDark));

    // The buttons, the title and the size gadget.
    CHECK_EQ(screen_pixel(r, screen, 49, 32), pen(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 45, 33), pen(chrome::kKnob0));
    CHECK_EQ(screen_pixel(r, screen, 45, 41), pen(chrome::kKnob2));
    CHECK_EQ(screen_pixel(r, screen, 49, 37), pen(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 248, 35), pen(chrome::kKnob2));
    CHECK_EQ(screen_pixel(r, screen, 250, 37), pen(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 59, 33), pen(chrome::kTitleActive));
    CHECK_EQ(screen_pixel(r, screen, 256, 146), pen(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 255, 145), pen(chrome::kFrameLight));

    // A pen of the modern look is not one of the classic look's.
    CHECK(screen_pixel(r, screen, 120, 32) > 3u);
}

void shallow_modern_screens_draw_the_window_chrome_in_the_mapped_pens() {
    for (const u32 depth : {5u, 6u, 7u}) {
        check_modern_window_chrome(depth);
    }
}

void shallow_modern_screens_draw_prop_gadgets_in_the_mapped_pens() {
    for (const u32 depth : {5u, 6u, 7u}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
        CHECK(open_new(r, kNewScreen) != 0);
        const auto pen = [depth](u32 logical) { return chrome_pen_on(logical, depth); };

        put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
        put_gadget(r, kGad1, 0, 20, 20, 12, 40, 0, 0, GTYP_PROPGADGET, kProp1);
        put_new_window(r, kNewWindow, 50, 50, 220, 140, WFLG_ACTIVATE, 0, 0, 0);
        r.put32(kNewWindow + nw_FirstGadget, kGad1);
        const u32 window = open_win(r, kNewWindow);
        r.put32(kNewWindow + nw_FirstGadget, 0);
        CHECK(window != 0);

        // The container's dark edge and track, the knob's first and last steps.
        CHECK_EQ(window_pixel(r, window, 20, 20), pen(chrome::kFrameDark));
        CHECK_EQ(window_pixel(r, window, 25, 50), pen(chrome::kTrack));
        CHECK_EQ(window_pixel(r, window, 21, 21), pen(chrome::kTrack));
        CHECK_EQ(window_pixel(r, window, 25, 22), pen(chrome::kKnob0));
        CHECK_EQ(window_pixel(r, window, 25, 28), pen(chrome::kKnob2));

        // Dragged, the knob takes the active bar's pens.
        press(r, 75, 75);
        const u32 held = window_pixel(r, window, 25, 25);
        CHECK(held >= pen(chrome::kActiveBar2) && held <= pen(chrome::kActiveBar5));
        release(r, 75, 75);
        const u32 plain = window_pixel(r, window, 25, 25);
        CHECK(plain >= pen(chrome::kKnob0) && plain <= pen(chrome::kKnob2));
    }
}

// Each pen of the chrome range holds the colour of the chrome pen it stands
// for on an eight-plane screen, the pens below it keep the base palette and
// the colour cube, and the top four pens take the colours of 4 to 7.
void shallow_modern_screens_hold_the_chrome_colours_at_the_mapped_pens() {
    GfxRig full;
    put_new_screen(full, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 full_screen = open_new(full, kNewScreen);
    CHECK(full_screen != 0);
    const u32 full_map = full.get32(full_screen + sc_ViewPort + vp_ColorMap);

    for (const u32 depth : {5u, 6u, 7u}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
        const u32 pens = 1u << depth;
        CHECK_EQ(r.get16(map + cm_Count), pens);

        CHECK_EQ(colormap_rgb24(r, map, 0), 0xAAAAAAu);
        CHECK_EQ(colormap_rgb24(r, map, 3), 0x6688BBu);
        CHECK_EQ(colormap_rgb24(r, map, 8), 0x000000u);
        CHECK_EQ(colormap_rgb24(r, map, 9), 0x000033u);

        const u32 first = depth == 5 ? 16 : pens - chrome::kChromePens;
        CHECK(first > 15);
        for (u32 pen = first; pen < pens; ++pen) {
            const u32 logical = chrome::logical_pen(pen, depth);
            CHECK(logical >= chrome::kScreenBar0);
            CHECK_EQ(chrome_pen_on(logical, depth), pen);
            CHECK_EQ(colormap_rgb24(r, map, pen), colormap_rgb24(full, full_map, logical));
        }
        for (u32 pen = 0; pen < chrome::kTopPens; ++pen) {
            CHECK_EQ(colormap_rgb24(r, map, pens - chrome::kTopPens + pen),
                     colormap_rgb24(r, map, 4 + pen));
        }
    }
}

// Shadows pick the nearest of the screen's own 2^depth colours.
void shallow_modern_screens_cast_shadows_in_their_own_palette() {
    for (const u32 depth : {5u, 6u, 7u}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        fill_backdrop_rect(r, screen, 0, 15, 639, 399, 5);

        const u8* strong = nullptr;
        const u8* light = nullptr;
        CHECK(r.intuition.shade_tables(screen, strong, light));
        for (u32 pen = 0; pen < (1u << depth); ++pen) {
            CHECK(strong[pen] < (1u << depth));
            CHECK(light[pen] < (1u << depth));
        }
        CHECK(strong[5] != 5u && light[5] != 5u);

        put_new_window(r, kNewWindow, 60, 50, 120, 80, WFLG_ACTIVATE, 0, 0, 0);
        CHECK(open_win(r, kNewWindow) != 0);
        CHECK_EQ(screen_pixel(r, screen, 180, 60), static_cast<u32>(strong[5]));
        CHECK_EQ(screen_pixel(r, screen, 182, 60), static_cast<u32>(light[5]));
        CHECK_EQ(screen_pixel(r, screen, 59, 60), 5u);
        CHECK_EQ(screen_pixel(r, screen, 184, 60), 5u);
    }
}

// The arrow button of a scroll gadget on a classic screen is the system's
// arrow image of an active window's border, in whatever DrawInfo pens: what
// sysimage draws for UP, DOWN, LEFT and RIGHTIMAGE, held down or not.
void classic_arrow_buttons_are_the_system_images() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    native::Bus bus(r.machine);
    const u32 rp = screen + sc_RastPort;
    const u32 images[4] = {UPIMAGE, DOWNIMAGE, LEFTIMAGE, RIGHTIMAGE};
    const u16 pen_sets[2][12] = {{0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1},
                                 {0, 1, 2, 3, 2, 1, 0, 3, 2, 1, 2, 1}};
    const i32 sizes[4][2] = {{14, 10}, {14, 14}, {16, 10}, {20, 12}};
    for (const u16* pen_set : {&pen_sets[0][0], &pen_sets[1][0]}) {
        chrome::DrawInfoPens drawinfo;
        for (u32 i = 0; i < sysimage::kPenCount; ++i) {
            drawinfo.pen[i] = pen_set[i];
        }
        for (const i32* size : sizes) {
            for (u32 arrow = 0; arrow < 4; ++arrow) {
                for (const bool pressed : {false, true}) {
                    u8 pens[20 * 14];
                    chrome::paint_arrow_button(pens, size[0], size[1],
                                               static_cast<chrome::Arrow>(arrow), pressed,
                                               chrome::Skin::Classic, 2, drawinfo);
                    sysimage::draw(r.graphics, bus, rp, images[arrow],
                                   Rect{20, 60, 20 + size[0] - 1, 60 + size[1] - 1},
                                   pressed ? IDS_SELECTED : IDS_NORMAL, drawinfo.pen,
                                   chrome::Skin::Classic);
                    for (i32 y = 0; y < size[1]; ++y) {
                        for (i32 x = 0; x < size[0]; ++x) {
                            CHECK_EQ(static_cast<u32>(pens[y * size[0] + x]),
                                     screen_pixel(r, screen, 20 + x, 60 + y));
                        }
                    }
                }
            }
        }
    }

    // With the 3.1 pens an up arrow on the fill pen has SHINEPEN along its
    // top and left and SHADOWPEN along its bottom and right, and held down
    // the two the other way round; its triangle is SHADOWPEN.
    const chrome::DrawInfoPens defaults{{0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1}};
    u8 up[14 * 10];
    chrome::paint_arrow_button(up, 14, 10, chrome::Arrow::Up, false, chrome::Skin::Classic, 2,
                               defaults);
    CHECK_EQ(static_cast<u32>(up[0]), 2u);
    CHECK_EQ(static_cast<u32>(up[13]), 1u);
    CHECK_EQ(static_cast<u32>(up[9 * 14]), 2u);
    CHECK_EQ(static_cast<u32>(up[9 * 14 + 13]), 1u);
    CHECK_EQ(static_cast<u32>(up[5 * 14 + 3]), 3u);
    CHECK_EQ(static_cast<u32>(up[3 * 14 + 6]), 1u);
    chrome::paint_arrow_button(up, 14, 10, chrome::Arrow::Up, true, chrome::Skin::Classic, 2,
                               defaults);
    CHECK_EQ(static_cast<u32>(up[0]), 1u);
    CHECK_EQ(static_cast<u32>(up[13]), 2u);
    CHECK_EQ(static_cast<u32>(up[5 * 14 + 3]), 3u);
}

// A toolbar button is the face the skin gives it: the background pen with a
// raised or sunken edge on the classic look, a knob in the modern looks,
// without an icon.
void toolbar_buttons_take_the_skins_face() {
    const chrome::DrawInfoPens defaults{{0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1}};
    u8 b[20 * 20];

    chrome::paint_toolbar_button(b, 20, 20, false, chrome::Skin::Classic, 2, defaults);
    CHECK_EQ(static_cast<u32>(b[0]), 2u);
    CHECK_EQ(static_cast<u32>(b[19]), 2u);
    CHECK_EQ(static_cast<u32>(b[380]), 2u);
    CHECK_EQ(static_cast<u32>(b[399]), 1u);
    CHECK_EQ(static_cast<u32>(b[21]), 0u);
    chrome::paint_toolbar_button(b, 20, 20, true, chrome::Skin::Classic, 2, defaults);
    CHECK_EQ(static_cast<u32>(b[0]), 1u);
    CHECK_EQ(static_cast<u32>(b[19]), 1u);
    CHECK_EQ(static_cast<u32>(b[380]), 1u);
    CHECK_EQ(static_cast<u32>(b[399]), 2u);
    CHECK_EQ(static_cast<u32>(b[21]), 0u);

    chrome::paint_toolbar_button(b, 20, 20, false, chrome::Skin::Hombre, 8, defaults);
    CHECK_EQ(static_cast<u32>(b[0]), 241u);
    CHECK_EQ(static_cast<u32>(b[1]), 241u);
    CHECK_EQ(static_cast<u32>(b[2]), 242u);
    CHECK_EQ(static_cast<u32>(b[20]), 241u);
    CHECK_EQ(static_cast<u32>(b[21]), 242u);
    CHECK_EQ(static_cast<u32>(b[40]), 242u);
    CHECK_EQ(static_cast<u32>(b[210]), 247u);
    chrome::paint_toolbar_button(b, 20, 20, true, chrome::Skin::Hombre, 8, defaults);
    CHECK_EQ(static_cast<u32>(b[0]), 241u);
    CHECK_EQ(static_cast<u32>(b[210]), 232u);

    // OS4 away from the triangle is the arrow button's body.
    for (const bool pressed : {false, true}) {
        u8 a[20 * 20];
        chrome::paint_arrow_button(a, 20, 20, chrome::Arrow::Up, pressed, chrome::Skin::OS4, 8,
                                   defaults);
        chrome::paint_toolbar_button(b, 20, 20, pressed, chrome::Skin::OS4, 8, defaults);
        for (const i32 at : {0, 19, 380, 399, 10 * 20 + 1, 10 * 20 + 18}) {
            CHECK_EQ(static_cast<u32>(b[at]), static_cast<u32>(a[at]));
        }
    }

    chrome::paint_toolbar_button(b, 20, 20, false, chrome::Skin::Elementary, 8, defaults);
    for (const u8 pen : b) {
        CHECK_EQ(static_cast<u32>(pen), 238u);
    }
    chrome::paint_toolbar_button(b, 20, 20, true, chrome::Skin::Elementary, 8, defaults);
    CHECK_EQ(static_cast<u32>(b[0]), 248u);
    CHECK_EQ(static_cast<u32>(b[210]), 239u);
}

// In the Hombre look the system's arrow images, which programs put in their
// borders, are the same knobs as the sliders', not the classic bevel.
void hombre_arrow_images_are_knobs() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    native::Bus bus(r.machine);
    const u32 rp = screen + sc_RastPort;
    const u32 images[4] = {UPIMAGE, DOWNIMAGE, LEFTIMAGE, RIGHTIMAGE};
    const chrome::DrawInfoPens drawinfo{{0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1}};
    for (u32 arrow = 0; arrow < 4; ++arrow) {
        for (const bool pressed : {false, true}) {
            u8 pens[18 * 11];
            chrome::paint_arrow_button(pens, 18, 11, static_cast<chrome::Arrow>(arrow), pressed,
                                       chrome::Skin::Hombre, 8, drawinfo);
            sysimage::draw(r.graphics, bus, rp, images[arrow], Rect{20, 60, 37, 70},
                           pressed ? IDS_SELECTED : IDS_NORMAL, drawinfo.pen,
                           chrome::Skin::Hombre);
            for (i32 y = 0; y < 11; ++y) {
                for (i32 x = 0; x < 18; ++x) {
                    CHECK_EQ(static_cast<u32>(pens[y * 18 + x]),
                             screen_pixel(r, screen, 20 + x, 60 + y));
                }
            }
        }
    }
}

// In the OS4 look a checkbox is a button with a check mark that keeps its
// shape in the middle, and a radio button is outlined all round.
void os4_check_and_radio_images_match_the_buttons() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    native::Bus bus(r.machine);
    const u32 rp = screen + sc_RastPort;
    const chrome::DrawInfoPens drawinfo{{0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1}};
    const auto image = [&](u32 which, const Rect& box, bool on) {
        sysimage::draw(r.graphics, bus, rp, which, box, on ? IDS_SELECTED : IDS_NORMAL,
                       drawinfo.pen, chrome::Skin::OS4);
    };
    chrome::AmigaSurface state{r.graphics, rp};
    const chrome::Surface surface = chrome::amiga_surface(state, 8);
    chrome::os4_face(surface, chrome::Look{8}, Rect{100, 60, 125, 70},
                     chrome::Os4State::Normal);
    image(CHECKIMAGE, Rect{20, 60, 45, 70}, false);
    for (i32 y = 60; y <= 70; ++y) {
        for (i32 x = 20; x <= 45; ++x) {
            CHECK_EQ(screen_pixel(r, screen, x, y), screen_pixel(r, screen, x + 80, y));
        }
    }
    image(CHECKIMAGE, Rect{20, 60, 45, 70}, true);
    i32 first = 45;
    i32 last = 20;
    for (i32 y = 62; y <= 68; ++y) {
        for (i32 x = 22; x <= 43; ++x) {
            if (screen_pixel(r, screen, x, y) != screen_pixel(r, screen, x + 80, y)) {
                first = std::min(first, x);
                last = std::max(last, x);
            }
        }
    }
    CHECK(last - first >= 9 && last - first <= 11);
    CHECK(std::abs((first + last) - (20 + 45)) <= 1);

    const u32 outside = screen_pixel(r, screen, 200, 60);
    image(MXIMAGE, Rect{200, 60, 216, 68}, false);
    CHECK_EQ(screen_pixel(r, screen, 200, 60), outside);
    for (i32 x = 204; x <= 212; ++x) {
        CHECK_EQ(screen_pixel(r, screen, x, 60), u32{chrome::kFrameDark});
        CHECK_EQ(screen_pixel(r, screen, x, 68), u32{chrome::kFrameDark});
    }
    CHECK_EQ(screen_pixel(r, screen, 200, 64), u32{chrome::kFrameDark});
    CHECK_EQ(screen_pixel(r, screen, 216, 64), u32{chrome::kFrameDark});
    CHECK_EQ(screen_pixel(r, screen, 208, 64), u32{chrome::kKnob1});
    image(MXIMAGE, Rect{200, 60, 216, 68}, true);
    CHECK_EQ(screen_pixel(r, screen, 208, 64), u32{chrome::kActiveBar6});
    CHECK_EQ(screen_pixel(r, screen, 202, 64), u32{chrome::kKnob1});
}

// An Elementary arrow in a window's border has the border's face and leaves
// the window's outline whole: down the right of an up or down arrow, along
// the bottom of a left or right one.
void elementary_border_arrows_keep_the_window_outline() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    native::Bus bus(r.machine);
    const u32 rp = screen + sc_RastPort;
    const chrome::DrawInfoPens drawinfo{{0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1}};
    const u32 images[4] = {UPIMAGE, DOWNIMAGE, LEFTIMAGE, RIGHTIMAGE};
    for (u32 arrow = 0; arrow < 4; ++arrow) {
        sysimage::draw(r.graphics, bus, rp, images[arrow], Rect{20, 60, 33, 73}, IDS_NORMAL,
                       drawinfo.pen, chrome::Skin::Elementary);
        const bool vertical = arrow < 2;
        for (i32 i = 0; i < 13; ++i) {
            CHECK_EQ(screen_pixel(r, screen, vertical ? 33 : 20 + i, vertical ? 60 + i : 73),
                     u32{chrome::kKnob2});
        }
        CHECK_EQ(screen_pixel(r, screen, 20, 60), u32{chrome::kInactiveBar2});

        // Workbench's own border arrows are the same picture.
        u8 pens[14 * 14];
        chrome::paint_arrow_button(pens, 14, 14, static_cast<chrome::Arrow>(arrow), false,
                                   chrome::Skin::Elementary, 8, drawinfo, true);
        for (i32 y = 0; y < 14; ++y) {
            for (i32 x = 0; x < 14; ++x) {
                CHECK_EQ(static_cast<u32>(pens[y * 14 + x]),
                         screen_pixel(r, screen, 20 + x, 60 + y));
            }
        }
    }
}

// On a screen of 5, 6 or 7 planes an arrow button is the modern look's, the
// pens of an eight-plane screen's at their place on that screen.
void shallow_modern_arrow_buttons_use_the_mapped_pens() {
    const chrome::DrawInfoPens drawinfo;
    const i32 sizes[3][2] = {{14, 10}, {14, 14}, {16, 10}};
    for (const u32 depth : {5u, 6u, 7u}) {
        for (const i32* size : sizes) {
            for (u32 arrow = 0; arrow < 4; ++arrow) {
                for (const bool pressed : {false, true}) {
                    u8 full[16 * 14];
                    u8 shallow[16 * 14];
                    const chrome::Arrow which = static_cast<chrome::Arrow>(arrow);
                    chrome::paint_arrow_button(full, size[0], size[1], which, pressed,
                                               chrome::Skin::Hombre, 8, drawinfo);
                    chrome::paint_arrow_button(shallow, size[0], size[1], which, pressed,
                                               chrome::Skin::Hombre, depth, drawinfo);
                    for (i32 i = 0; i < size[0] * size[1]; ++i) {
                        CHECK(full[i] >= chrome::kScreenBar0);
                        CHECK_EQ(static_cast<u32>(shallow[i]), chrome_pen_on(full[i], depth));
                        CHECK(shallow[i] != full[i]);
                    }
                }
            }
        }
    }
}

void depth2_screen_has_no_corners_and_no_shadow() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    fill_backdrop_rect(r, screen, 0, 15, 639, 399, 3);

    const u8* strong = nullptr;
    const u8* light = nullptr;
    CHECK(!r.intuition.shade_tables(screen, strong, light));

    put_new_window(r, kNewWindow, 50, 40, 120, 80, WFLG_ACTIVATE, 0, 0, 0);
    const u32 win = open_win(r, kNewWindow);
    CHECK(win != 0);

    // No corner cut on 2-plane screen: the raised edge reaches both corners.
    CHECK_EQ(screen_pixel(r, screen, 50, 40), 2u);
    CHECK_EQ(screen_pixel(r, screen, 169, 40), 1u);

    // No shadow on 2-plane screen.
    CHECK_EQ(screen_pixel(r, screen, 171, 50), 3u);
    CHECK_EQ(screen_pixel(r, screen, 173, 50), 3u);
    CHECK_EQ(screen_pixel(r, screen, 100, 121), 3u);
    CHECK_EQ(screen_pixel(r, screen, 100, 123), 3u);
}

void shade_table_darkens_default_pen0_and_updates_on_setrgb32() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    const u8* strong = nullptr;
    const u8* light = nullptr;
    CHECK(r.intuition.shade_tables(screen, strong, light));
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    const u32 rgb0 = colormap_rgb24(r, map, 0);
    const u32 rgb_strong0 = colormap_rgb24(r, map, strong[0]);
    const u32 rgb_light0 = colormap_rgb24(r, map, light[0]);
    CHECK(strong[0] != 0u);
    CHECK(light[0] != 0u);
    CHECK(rgb24_luminance(rgb_strong0) < rgb24_luminance(rgb0));
    CHECK(rgb24_luminance(rgb_light0) < rgb24_luminance(rgb0));

    // Change pen 0 to pure white and pens 10/11 to exact 0.70 / 0.85 targets.
    const u32 vp = screen + sc_ViewPort;
    auto set_rgb32 = [&](u32 pen, u8 cr, u8 cg, u8 cb) {
        r.cpu().a[0] = vp;
        r.cpu().d[0] = pen;
        r.cpu().d[1] = static_cast<u32>(cr) * 0x01010101u;
        r.cpu().d[2] = static_cast<u32>(cg) * 0x01010101u;
        r.cpu().d[3] = static_cast<u32>(cb) * 0x01010101u;
        CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB32), ExitReason::Halt);
    };
    set_rgb32(0, 0xFF, 0xFF, 0xFF);
    set_rgb32(10, 179, 179, 179);  // 255 * 0.70 = 178.5 -> 179
    set_rgb32(11, 217, 217, 217);  // 255 * 0.85 = 216.75 -> 217

    CHECK(r.intuition.shade_tables(screen, strong, light));
    CHECK_EQ(strong[0], 10u);
    CHECK_EQ(light[0], 11u);

    // Opening a window after SetRGB32 uses the rebuilt shade table in compose.
    put_new_window(r, kNewWindow, 50, 40, 100, 60, 0, 0, 0, 0);
    CHECK(open_win(r, kNewWindow) != 0);
    CHECK_EQ(screen_pixel(r, screen, 151, 50), 10u);
    CHECK_EQ(screen_pixel(r, screen, 153, 50), 11u);
}

std::vector<u8> screen_plane_bytes(GfxRig& r, u32 screen) {
    const u32 bm = screen + sc_BitMap;
    const u32 bpr = r.get16(bm + bm_BytesPerRow);
    const u32 rows = r.get16(bm + bm_Rows);
    const u32 depth = r.get8(bm + bm_Depth);
    const u32 plane_bytes = bpr * rows;
    std::vector<u8> out(plane_bytes * depth);
    for (u32 plane = 0; plane < depth; ++plane) {
        const u32 ptr = r.get32(bm + bm_Planes + plane * 4);
        for (u32 i = 0; i < plane_bytes; ++i) {
            out[plane * plane_bytes + i] = static_cast<u8>(r.get8(ptr + i));
        }
    }
    return out;
}

void flush_palette_recomposes_8plane_shadows_and_end_batch_flushes() {
    auto setup_scene = [](GfxRig& r, bool palette_before_windows) -> u32 {
        put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        fill_backdrop_rect(r, screen, 0, 15, 639, 399, 5);

        auto load_new_palette = [&]() {
            const u32 table = r.exec.raw_alloc(256, MEMF_PUBLIC | MEMF_CLEAR);
            CHECK(table != 0);
            u32 p = table;
            // Change pen 5 (backdrop) to bright cyan and pen 2 to bright yellow,
            // and put exact 0.70 / 0.85 shade targets in pens 200..203.
            r.put32(p, (1u << 16) | 5u);
            p += 4;
            r.put32(p, 0x00000000u);
            r.put32(p + 4, 0xFFFFFFFFu);
            r.put32(p + 8, 0xFFFFFFFFu);
            p += 12;
            r.put32(p, (1u << 16) | 2u);
            p += 4;
            r.put32(p, 0xFFFFFFFFu);
            r.put32(p + 4, 0xFFFFFFFFu);
            r.put32(p + 8, 0x00000000u);
            p += 12;
            r.put32(p, (4u << 16) | 200u);
            p += 4;
            // 200: 0.70 * (0,255,255) -> (0, 179, 179)
            r.put32(p, 0u);
            r.put32(p + 4, 179u * 0x01010101u);
            r.put32(p + 8, 179u * 0x01010101u);
            p += 12;
            // 201: 0.85 * (0,255,255) -> (0, 217, 217)
            r.put32(p, 0u);
            r.put32(p + 4, 217u * 0x01010101u);
            r.put32(p + 8, 217u * 0x01010101u);
            p += 12;
            // 202: 0.70 * (255,255,0) -> (179, 179, 0)
            r.put32(p, 179u * 0x01010101u);
            r.put32(p + 4, 179u * 0x01010101u);
            r.put32(p + 8, 0u);
            p += 12;
            // 203: 0.85 * (255,255,0) -> (217, 217, 0)
            r.put32(p, 217u * 0x01010101u);
            r.put32(p + 4, 217u * 0x01010101u);
            r.put32(p + 8, 0u);
            p += 12;
            r.put32(p, 0u);

            r.cpu().a[0] = screen + sc_ViewPort;
            r.cpu().a[1] = table;
            CHECK_EQ(r.call(Base::Graphics, graphics_lvo::LoadRGB32), ExitReason::Halt);
        };

        if (palette_before_windows) {
            load_new_palette();
            r.intuition.flush_palette();
        }
        put_new_window(r, kNewWindow, 150, 80, 140, 90, 0, 0, 0, 0);
        const u32 back_win = open_win(r, kNewWindow);
        CHECK(back_win != 0);
        fill_window_rect(r, back_win, 4, 16, 135, 85, 2);

        put_new_window(r, kNewWindow, 60, 50, 120, 80, WFLG_ACTIVATE, 0, 0, 0);
        const u32 front_win = open_win(r, kNewWindow);
        CHECK(front_win != 0);

        if (!palette_before_windows) {
            r.refreshes.clear();
            load_new_palette();
            CHECK(r.refreshes.empty());
        }
        return screen;
    };

    GfxRig ref;
    const u32 ref_screen = setup_scene(ref, true);
    GfxRig r;
    const u32 screen = setup_scene(r, false);

    // Shadow pixels are still stale until flush_palette() runs.
    CHECK(screen_pixel(r, screen, 180, 60) != 200u);
    r.intuition.flush_palette();
    // The screen is composed again, and once more where the chrome pens
    // follow the pen that changed.
    CHECK(!r.refreshes.empty() && r.refreshes.size() <= 2u);
    CHECK_EQ(r.refreshes[0].x0, 0);
    CHECK_EQ(r.refreshes[0].y0, 0);
    CHECK_EQ(r.refreshes[0].x1, 639);
    CHECK_EQ(r.refreshes[0].y1, 399);

    const u8* strong = nullptr;
    const u8* light = nullptr;
    CHECK(r.intuition.shade_tables(screen, strong, light));
    CHECK_EQ(strong[5], 200u);
    CHECK_EQ(light[5], 201u);
    CHECK_EQ(strong[2], 202u);
    CHECK_EQ(light[2], 203u);

    for (i32 y = 54; y <= 133; ++y) {
        for (i32 x = 64; x <= 183; ++x) {
            if (x <= 179 && y <= 129) {
                continue;
            }
            if ((x <= 181 && y <= 131) && (x >= 180 || y >= 130)) {
                const u32 under = (x >= 154 && x <= 285 && y >= 96 && y <= 165) ? 2u : 5u;
                if (x >= 150 && y >= 80 && !(x >= 154 && y >= 96)) {
                    continue;
                }
                CHECK_EQ(screen_pixel(r, screen, x, y), static_cast<u32>(strong[under]));
            } else if (x >= 180 || y >= 130) {
                const u32 under = (x >= 154 && x <= 285 && y >= 96 && y <= 165) ? 2u : 5u;
                if (x >= 150 && y >= 80 && !(x >= 154 && y >= 96)) {
                    continue;
                }
                CHECK_EQ(screen_pixel(r, screen, x, y), static_cast<u32>(light[under]));
            }
        }
    }
    CHECK(screen_plane_bytes(r, screen) == screen_plane_bytes(ref, ref_screen));

    // Nested batches defer palette flush until the outermost end_batch().
    r.refreshes.clear();
    r.intuition.begin_batch();
    r.intuition.begin_batch();
    for (u32 i = 0; i < 10; ++i) {
        r.cpu().a[0] = screen + sc_ViewPort;
        r.cpu().d[0] = 20 + i;
        r.cpu().d[1] = 0x11111111u * (i + 1);
        r.cpu().d[2] = 0x11111111u * (i + 1);
        r.cpu().d[3] = 0x11111111u * (i + 1);
        CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB32), ExitReason::Halt);
    }
    r.intuition.end_batch();
    CHECK(r.refreshes.empty());
    CHECK(r.display.palette_dirty);
    r.intuition.end_batch();
    CHECK_EQ(r.refreshes.size(), 1u);
    CHECK(!r.display.palette_dirty);
}

void backdrop_window_has_square_corners_no_shadow_and_stays_behind() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    fill_backdrop_rect(r, screen, 0, 15, 639, 399, 5);

    put_new_window(r, kNewWindow, 100, 50, 140, 90, WFLG_ACTIVATE, 0, 0, 0);
    const u32 n1 = open_win(r, kNewWindow);
    CHECK(n1 != 0);
    fill_window_rect(r, n1, 4, 16, 135, 85, 2);

    put_new_window(r, kNewWindow, 60, 40, 120, 80,
                   WFLG_BACKDROP | WFLG_DRAGBAR | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET,
                   0, 0, 0);
    const u32 b1 = open_win(r, kNewWindow);
    CHECK(b1 != 0);

    // b1 opened behind n1.
    CHECK_EQ(r.get32(screen + sc_FirstWindow), n1);
    CHECK_EQ(r.get32(n1 + wd_NextWindow), b1);
    CHECK_EQ(screen_pixel(r, screen, 120, 70), 2u);

    // Square corners (no cut corners) and no drop shadow on b1.
    CHECK_EQ(screen_pixel(r, screen, 60, 40), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, 61, 41), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 62, 41), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, 80, 121), 5u);
    CHECK_EQ(screen_pixel(r, screen, 80, 123), 5u);

    put_new_window(r, kNewWindow, 70, 45, 120, 80, WFLG_BACKDROP, 0, 0, 0);
    const u32 b2 = open_win(r, kNewWindow);
    CHECK(b2 != 0);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), n1);
    CHECK_EQ(r.get32(n1 + wd_NextWindow), b2);
    CHECK_EQ(r.get32(b2 + wd_NextWindow), b1);
    CHECK_EQ(screen_pixel(r, screen, 189, 45), static_cast<u32>(chrome::kFrameDark));

    // WindowToFront on b1 brings it ahead of b2, never above normal window n1.
    r.cpu().a[0] = b1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::WindowToFront), ExitReason::Halt);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), n1);
    CHECK_EQ(r.get32(n1 + wd_NextWindow), b1);
    CHECK_EQ(r.get32(b1 + wd_NextWindow), b2);
    CHECK_EQ(screen_pixel(r, screen, 120, 70), 2u);

    // New normal window opens in front of both n1 and backdrop windows.
    put_new_window(r, kNewWindow, 260, 50, 100, 60, WFLG_ACTIVATE, 0, 0, 0);
    const u32 n2 = open_win(r, kNewWindow);
    CHECK(n2 != 0);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), n2);
    CHECK_EQ(r.get32(n2 + wd_NextWindow), n1);

    // WindowToBack on n2 puts it behind n1, still ahead of backdrop windows.
    r.cpu().a[0] = n2;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::WindowToBack), ExitReason::Halt);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), n1);
    CHECK_EQ(r.get32(n1 + wd_NextWindow), n2);
    CHECK_EQ(r.get32(n2 + wd_NextWindow), b1);
}

// A borderless backdrop window over the whole screen, filled with pen 3.
u32 open_covering_backdrop(GfxRig& r, u32 screen, u32 idcmp = 0) {
    put_new_window(r, kNewWindow, 0, 0, 640, 400, WFLG_BACKDROP | WFLG_BORDERLESS, 0, screen,
                   CUSTOMSCREEN);
    r.put32(kNewWindow + nw_IDCMPFlags, idcmp);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    fill_window_rect(r, window, 0, 0, 639, 399, 3);
    return window;
}

// A screen opens with SHOWTITLE set, and its title bar shows in front of
// backdrop windows but behind every other window.
void a_screen_shows_its_title_bar_in_front_of_backdrop_windows() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_Flags) & SHOWTITLE, static_cast<u32>(SHOWTITLE));
    const u32 bar = screen_pixel(r, screen, 400, 4);
    CHECK(bar != 3);
    open_covering_backdrop(r, screen);
    CHECK_EQ(screen_pixel(r, screen, 400, 4), bar);
    // Below the bar the backdrop window shows.
    CHECK_EQ(screen_pixel(r, screen, 400, 100), 3u);
    // A window that is not a backdrop covers the bar. It is as tall as the
    // screen, so it cannot be moved below the bar when it opens.
    put_new_window(r, kNewWindow, 380, 0, 100, 400, WFLG_BORDERLESS, 0, screen, CUSTOMSCREEN);
    const u32 front = open_win(r, kNewWindow);
    CHECK(front != 0);
    CHECK_EQ(r.get16(front + wd_TopEdge), 0u);
    fill_window_rect(r, front, 0, 0, 99, 399, 1);
    CHECK_EQ(screen_pixel(r, screen, 400, 4), 1u);
}

// SA_ShowTitle FALSE opens the screen with its title bar behind the
// backdrop windows and SHOWTITLE clear. A quiet screen shows no bar either
// way.
void sa_show_title_false_puts_the_title_bar_behind_backdrop_windows() {
    GfxRig r;
    const u32 tags = r.tags(kTagList, {{SA_Width, 640}, {SA_Height, 400}, {SA_Depth, 2},
                                       {SA_ShowTitle, 0}, {TAG_DONE, 0}});
    const u32 screen = open_tags(r, 0, tags);
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_Flags) & SHOWTITLE, 0u);
    open_covering_backdrop(r, screen);
    CHECK_EQ(screen_pixel(r, screen, 400, 4), 3u);

    const u32 quiet_tags = r.tags(kTagList, {{SA_Width, 640}, {SA_Height, 400},
                                             {SA_Depth, 2}, {SA_Quiet, 1}, {TAG_DONE, 0}});
    const u32 quiet = open_tags(r, 0, quiet_tags);
    CHECK(quiet != 0);
    CHECK_EQ(r.get16(quiet + sc_Flags) & SHOWTITLE, static_cast<u32>(SHOWTITLE));
    open_covering_backdrop(r, quiet);
    CHECK_EQ(screen_pixel(r, quiet, 400, 4), 3u);
}

void show_title(GfxRig& r, u32 screen, u32 show) {
    r.cpu().a[0] = screen;
    r.cpu().d[0] = show;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ShowTitle), ExitReason::Halt);
}

// ShowTitle sets or clears SHOWTITLE, a word's worth of D0, and puts the
// bar behind or in front of the backdrop windows; a window that is not a
// backdrop stays in front either way.
void show_title_moves_the_title_bar_behind_and_in_front_of_backdrops() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 bar = screen_pixel(r, screen, 400, 4);
    open_covering_backdrop(r, screen);
    // As tall as the screen, so it stays at the top over the bar.
    put_new_window(r, kNewWindow, 0, 0, 100, 400, WFLG_BORDERLESS, 0, screen, CUSTOMSCREEN);
    const u32 front = open_win(r, kNewWindow);
    CHECK(front != 0);
    CHECK_EQ(r.get16(front + wd_TopEdge), 0u);
    fill_window_rect(r, front, 0, 0, 99, 399, 1);

    show_title(r, screen, 0);
    CHECK_EQ(r.get16(screen + sc_Flags) & SHOWTITLE, 0u);
    CHECK_EQ(screen_pixel(r, screen, 400, 4), 3u);
    CHECK_EQ(screen_pixel(r, screen, 50, 4), 1u);
    show_title(r, screen, 0xFFFF);
    CHECK_EQ(r.get16(screen + sc_Flags) & SHOWTITLE, static_cast<u32>(SHOWTITLE));
    CHECK_EQ(screen_pixel(r, screen, 400, 4), bar);
    CHECK_EQ(screen_pixel(r, screen, 50, 4), 1u);
    // Only the low word counts.
    show_title(r, screen, 0x10000);
    CHECK_EQ(r.get16(screen + sc_Flags) & SHOWTITLE, 0u);
    CHECK_EQ(screen_pixel(r, screen, 400, 4), 3u);
    show_title(r, screen, 1);
    CHECK_EQ(screen_pixel(r, screen, 400, 4), bar);
    // A screen that is not open is left alone.
    r.put16(kData + 0x4000 + sc_Flags, 0);
    show_title(r, kData + 0x4000, 1);
    CHECK_EQ(r.get16(kData + 0x4000 + sc_Flags), 0u);
}

// A press on a title bar in front of a backdrop window goes to the screen,
// not to the window; below the bar the window gets it.
void a_press_on_a_shown_title_bar_goes_to_the_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 window = open_covering_backdrop(r, screen, IDCMP_MOUSEBUTTONS);
    press(r, 300, 3);
    release(r, 300, 3);
    CHECK(queued_classes(r, window).empty());
    press(r, 300, 100);
    release(r, 300, 100);
    CHECK(queued_classes(r, window) ==
          std::vector<u32>({IDCMP_MOUSEBUTTONS, IDCMP_MOUSEBUTTONS}));
}

void size_box_hit_test_matches_border_placement() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);

    // Right-border default: x width-11..width-2, y height-11..height-2.
    const Rect rb = Intuition::size_box_rect(40, 40, 200, 100, WFLG_SIZEGADGET);
    CHECK_EQ(rb.x0, 229);
    CHECK_EQ(rb.y0, 129);
    CHECK_EQ(rb.x1, 238);
    CHECK_EQ(rb.y1, 138);

    put_new_window(r, kNewWindow, 40, 40, 200, 100, WFLG_SIZEGADGET | WFLG_ACTIVATE, 0, 0, 0);
    r.put16(kNewWindow + nw_MaxWidth, 0xFFFF);
    r.put16(kNewWindow + nw_MaxHeight, 0xFFFF);
    const u32 w_right = open_win(r, kNewWindow);
    CHECK(w_right != 0);

    // 1 px above size box and 1 px outer frames do not trigger resize.
    press(r, 229, 128);
    move_to(r, 239, 138);
    release(r, 239, 138);
    CHECK_EQ(r.get16(w_right + wd_Width), 200u);
    CHECK_EQ(r.get16(w_right + wd_Height), 100u);

    press(r, 239, 135);
    move_to(r, 249, 145);
    release(r, 249, 145);
    CHECK_EQ(r.get16(w_right + wd_Width), 200u);

    press(r, 235, 139);
    move_to(r, 245, 149);
    release(r, 245, 149);
    CHECK_EQ(r.get16(w_right + wd_Height), 100u);

    // Top-left pixel of the 10x10 size box resizes.
    press(r, 229, 129);
    move_to(r, 239, 139);
    release(r, 239, 139);
    CHECK_EQ(r.get16(w_right + wd_Width), 210u);
    CHECK_EQ(r.get16(w_right + wd_Height), 110u);

    // Bottom-border placement: y height-9..height-2.
    const Rect bb =
        Intuition::size_box_rect(300, 40, 200, 100, WFLG_SIZEGADGET | WFLG_SIZEBBOTTOM);
    CHECK_EQ(bb.x0, 489);
    CHECK_EQ(bb.y0, 131);
    CHECK_EQ(bb.x1, 498);
    CHECK_EQ(bb.y1, 138);

    put_new_window(r, kNewWindow, 300, 40, 200, 100,
                   WFLG_SIZEGADGET | WFLG_SIZEBBOTTOM | WFLG_ACTIVATE, 0, 0, 0);
    r.put16(kNewWindow + nw_MaxWidth, 0xFFFF);
    r.put16(kNewWindow + nw_MaxHeight, 0xFFFF);
    const u32 w_bottom = open_win(r, kNewWindow);
    CHECK(w_bottom != 0);

    press(r, 489, 130);
    move_to(r, 499, 140);
    release(r, 499, 140);
    CHECK_EQ(r.get16(w_bottom + wd_Width), 200u);

    press(r, 489, 131);
    move_to(r, 499, 141);
    release(r, 499, 141);
    CHECK_EQ(r.get16(w_bottom + wd_Width), 210u);
    CHECK_EQ(r.get16(w_bottom + wd_Height), 110u);
}

void lock_pub_screen_returns_the_default_screen() {
    GfxRig r;
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::LockPubScreen), 0u);
    r.cpu().a[0] = r.str(kBuffer, "Workbench");
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::LockPubScreen), 0u);

    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);

    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::LockPubScreen), screen);
    r.cpu().a[0] = r.str(kBuffer, "Workbench");
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::LockPubScreen), screen);
    r.cpu().a[0] = r.str(kBuffer, "WORKBENCH");
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::LockPubScreen), screen);
    r.cpu().a[0] = r.str(kBuffer, "workbench");
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::LockPubScreen), screen);
    r.cpu().a[0] = r.str(kBuffer, "Other");
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::LockPubScreen), 0u);

    r.cpu().a[0] = screen;
    r.cpu().d[0] = 0x12345678;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::UnlockPubScreen), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x12345678u);
}

void get_default_pub_screen_writes_workbench() {
    GfxRig r;
    r.str(kBuffer, "overwritten");
    r.cpu().a[0] = kBuffer;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::GetDefaultPubScreen), ExitReason::Halt);
    CHECK(r.read_str(kBuffer) == "Workbench");
    CHECK_EQ(r.get8(kBuffer + 9), 0u);
}

void set_default_pub_screen_keeps_the_workbench() {
    GfxRig r;
    for (const char* name : {"Workbench", "Other"}) {
        r.cpu().a[0] = r.str(kBuffer, name);
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetDefaultPubScreen), ExitReason::Halt);
    }
    r.cpu().a[0] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetDefaultPubScreen), ExitReason::Halt);
    r.cpu().a[0] = kBuffer;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::GetDefaultPubScreen), ExitReason::Halt);
    CHECK(r.read_str(kBuffer) == "Workbench");
}

void get_screen_draw_info_has_the_default_pens_and_topaz() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    r.cpu().a[0] = screen;
    const u32 info = r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo);
    CHECK(info != 0);
    CHECK_EQ(r.get16(info + dri_NumPens), 12u);
    const u32 pens = r.get32(info + dri_Pens);
    CHECK(pens != 0);
    const u32 expected[12] = {0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1};
    for (u32 i = 0; i < 12; ++i) {
        CHECK_EQ(r.get16(pens + i * 2), expected[i]);
    }
    CHECK_EQ(r.get16(pens + 12 * 2), 0xFFFFu);
    CHECK_EQ(r.get32(info + dri_Font), r.graphics.topaz_font());

    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo), info);
    r.cpu().a[0] = kBuffer;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo), 0u);
    r.cpu().a[0] = screen;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::FreeScreenDrawInfo), ExitReason::Halt);
}

void set_iprefs_type8_writes_the_palette_into_the_default_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);

    const u32 size = put_palette_pref(r, 0, 0x4444, 0x5555, 0x6666);
    set_iprefs(r, kIPrefs, size, 8);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    CHECK_EQ(colormap_rgb24(r, map, 0), 0x445566u);

    // A screen opened after the default closed takes the same palette.
    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 again = open_new(r, kNewScreen);
    CHECK(again != 0);
    const u32 next_map = r.get32(again + sc_ViewPort + vp_ColorMap);
    CHECK_EQ(colormap_rgb24(r, next_map, 0), 0x445566u);
}

constexpr u32 kPointerRecord = kData + 0x2600;
constexpr u32 kPointerBitmapA = kData + 0x2640;
constexpr u32 kPointerBitmapB = kData + 0x2680;
constexpr u32 kPointerPlanes = kData + 0x2700;

// A 16x16 BitMap of two planes of 32 bytes at planes: plane 0 has the left
// eight pixels of every row set and plane 1 pixels 4 to 7 and 12 to 15, so a
// row reads 1 1 1 1 3 3 3 3 0 0 0 0 2 2 2 2.
void put_pointer_bitmap(GfxRig& r, u32 bitmap, u32 planes) {
    r.put16(bitmap + bm_BytesPerRow, 2);
    r.put16(bitmap + bm_Rows, 16);
    r.put8(bitmap + bm_Depth, 2);
    r.put32(bitmap + bm_Planes, planes);
    r.put32(bitmap + bm_Planes + 4, planes + 32);
    for (u32 row = 0; row < 16; ++row) {
        r.put16(planes + row * 2, 0xFF00);
        r.put16(planes + 32 + row * 2, 0x0F0F);
    }
}

// SetIPrefs type 7 with the BitMap, the hot spot and which pointer: what it answers.
u32 set_pointer_prefs(GfxRig& r, u32 bitmap, u32 hot_x, u32 hot_y, u32 which) {
    r.put32(kPointerRecord, bitmap);
    r.put16(kPointerRecord + 4, hot_x);
    r.put16(kPointerRecord + 6, hot_y);
    r.put16(kPointerRecord + 8, 1);
    r.put16(kPointerRecord + 10, 5);  // the size and y-size choices IPrefs passes
    r.put16(kPointerRecord + 12, 0);
    r.put16(kPointerRecord + 14, which);
    r.put32(kPointerRecord + 16, 0);
    r.cpu().a[0] = kPointerRecord;
    r.cpu().d[0] = 20;
    r.cpu().d[1] = 7;
    return r.result(Base::Intuition, intuition_lvo::SetIPrefs);
}

void set_iprefs_type7_takes_the_pointer_image_and_hands_back_the_previous_bitmap() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_pointer_bitmap(r, kPointerBitmapA, kPointerPlanes);
    put_pointer_bitmap(r, kPointerBitmapB, kPointerPlanes + 0x40);
    CHECK(r.display.pointer == nullptr);
    r.refreshes.clear();

    CHECK_EQ(set_pointer_prefs(r, kPointerBitmapA, 3, 5, 0), 0xFFFFFFFFu);
    const PointerShape* shape = r.display.pointer;
    CHECK(shape != nullptr);
    CHECK(!r.refreshes.empty());
    CHECK_EQ(shape->width, 16);
    CHECK_EQ(shape->height, 16);
    CHECK_EQ(shape->hot_x, 3);
    CHECK_EQ(shape->hot_y, 5);
    const u8 row[16] = {1, 1, 1, 1, 3, 3, 3, 3, 0, 0, 0, 0, 2, 2, 2, 2};
    for (u32 x = 0; x < 16; ++x) {
        CHECK_EQ(shape->pixels[0][x], row[x]);
        CHECK_EQ(shape->pixels[15][x], row[x]);
    }

    // Which 1 is the busy pointer: kept, not shown.
    CHECK_EQ(set_pointer_prefs(r, kPointerBitmapB, 7, 7, 1), 0xFFFFFFFFu);
    CHECK(r.display.pointer == shape);
    CHECK_EQ(shape->hot_x, 3);
    CHECK_EQ(set_pointer_prefs(r, kPointerBitmapA, 7, 7, 1), kPointerBitmapB);

    // A second normal pointer gives back the first BitMap.
    CHECK_EQ(set_pointer_prefs(r, kPointerBitmapB, 0, 1, 0), kPointerBitmapA);
    CHECK_EQ(r.display.pointer->hot_x, 0);
    CHECK_EQ(r.display.pointer->hot_y, 1);
}

void set_iprefs_type7_refuses_a_record_without_an_image() {
    GfxRig r;
    put_pointer_bitmap(r, kPointerBitmapA, kPointerPlanes);
    CHECK_EQ(set_pointer_prefs(r, 0, 0, 0, 0), 0u);
    r.put16(kPointerRecord + 8, 0);
    r.put32(kPointerRecord, kPointerBitmapA);
    r.cpu().a[0] = kPointerRecord;
    r.cpu().d[0] = 20;
    r.cpu().d[1] = 7;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::SetIPrefs), 0u);
    r.put16(kPointerRecord + 8, 1);
    r.put16(kPointerBitmapA + bm_Rows, 0);
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::SetIPrefs), 0u);
    CHECK(r.display.pointer == nullptr);
}

// SetPointer gives a window a sprite of its own: after the two control
// words, each row is a word of the low plane then one of the high plane,
// and the offsets place the image from the hot spot. The display shows it
// while the window is active, and ClearPointer gives the window back the
// pointer every window has.
void a_window_shows_its_own_pointer_while_it_is_active() {
    constexpr u32 kSprite = kData + 0x2800;
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, WFLG_ACTIVATE, 0, 0, 0);
    const u32 first = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 200, 20, 100, 60, 0, 0, 0, 0);
    const u32 second = open_win(r, kNewWindow);
    CHECK(first != 0 && second != 0);
    CHECK(r.display.pointer == nullptr);

    // Three rows: colour 1 at the left, colour 2 at the right, colour 3
    // in the middle.
    r.put32(kSprite, 0);
    r.put16(kSprite + 4, 0x8000);
    r.put16(kSprite + 6, 0x0000);
    r.put16(kSprite + 8, 0x0000);
    r.put16(kSprite + 10, 0x0001);
    r.put16(kSprite + 12, 0x0100);
    r.put16(kSprite + 14, 0x0100);
    r.put32(kSprite + 16, 0);
    r.cpu().a[0] = first;
    r.cpu().a[1] = kSprite;
    r.cpu().d[0] = 3;
    r.cpu().d[1] = 16;
    r.cpu().d[2] = static_cast<u32>(-7);
    r.cpu().d[3] = static_cast<u32>(-1);
    r.refreshes.clear();
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetPointer), ExitReason::Halt);
    CHECK(!r.refreshes.empty());
    CHECK_EQ(r.get32(first + wd_Pointer), kSprite);
    CHECK_EQ(r.get8(first + wd_PtrHeight), 3u);
    CHECK_EQ(r.get8(first + wd_PtrWidth), 16u);
    CHECK_EQ(r.get8(first + wd_XOffset), 0xF9u);
    CHECK_EQ(r.get8(first + wd_YOffset), 0xFFu);
    const PointerShape* shape = r.display.pointer;
    CHECK(shape != nullptr);
    CHECK_EQ(shape->width, 16);
    CHECK_EQ(shape->height, 3);
    CHECK_EQ(shape->hot_x, 7);
    CHECK_EQ(shape->hot_y, 1);
    CHECK_EQ(shape->pixels[0][0], 1u);
    CHECK_EQ(shape->pixels[0][1], 0u);
    CHECK_EQ(shape->pixels[1][15], 2u);
    CHECK_EQ(shape->pixels[2][7], 3u);
    CHECK_EQ(shape->rgb[1], kDefaultPointerShape.rgb[1]);

    // Another window active shows the pointer of every window, the first
    // active again its own.
    r.intuition.pointer_event(220, 50, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(220, 50, 0, 0, kMouseLeft, false);
    CHECK_EQ(r.intuition.active_window(), second);
    CHECK(r.display.pointer == nullptr);
    r.intuition.pointer_event(30, 50, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(30, 50, 0, 0, kMouseLeft, false);
    CHECK(r.display.pointer != nullptr);
    CHECK_EQ(r.display.pointer->hot_x, 7);

    r.cpu().a[0] = first;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ClearPointer), ExitReason::Halt);
    CHECK(r.display.pointer == nullptr);
    CHECK_EQ(r.get32(first + wd_Pointer), 0u);

    // A window closed with its pointer takes it along.
    r.cpu().a[0] = first;
    r.cpu().a[1] = kSprite;
    r.cpu().d[0] = 3;
    r.cpu().d[1] = 16;
    r.cpu().d[2] = 0;
    r.cpu().d[3] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetPointer), ExitReason::Halt);
    CHECK(r.display.pointer != nullptr);
    r.intuition.close_window(first);
    CHECK(r.display.pointer == nullptr);
}

// A window's layer has a damage list as long as it lives: a program looks
// there for what it has to draw between BeginRefresh and EndRefresh.
void a_refreshed_window_has_its_damage_list() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 free = r.exec.free_bytes();
    for (const u32 flags : {0u, static_cast<u32>(WFLG_GIMMEZEROZERO)}) {
        put_new_window(r, kNewWindow, 10, 20, 100, 60, flags, 0, 0, 0);
        const u32 window = open_win(r, kNewWindow);
        CHECK(window != 0);
        const u32 layer = r.get32(r.get32(window + wd_RPort) + rp_Layer);
        const u32 region = r.get32(layer + ly_DamageList);
        CHECK(region != 0);
        CHECK_EQ(r.get32(region + rg_RegionRectangle), 0u);
        r.cpu().a[0] = window;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::BeginRefresh), ExitReason::Halt);
        const u32 right = r.get16(layer + ly_MaxX) - r.get16(layer + ly_MinX);
        const u32 bottom = r.get16(layer + ly_MaxY) - r.get16(layer + ly_MinY);
        CHECK(right > 50 && bottom > 30);
        const u32 rect = r.get32(region + rg_RegionRectangle);
        CHECK(rect != 0);
        for (const u32 bounds : {region + rg_bounds, rect + rr_bounds}) {
            CHECK_EQ(r.get32(bounds), 0u);
            CHECK_EQ(r.get16(bounds + 4), right);
            CHECK_EQ(r.get16(bounds + 6), bottom);
        }
        CHECK_EQ(r.get32(rect + rr_Next), 0u);
        r.cpu().a[0] = window;
        r.cpu().d[0] = 1;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::EndRefresh), ExitReason::Halt);
        CHECK_EQ(r.get32(region + rg_RegionRectangle), 0u);
        CHECK_EQ(r.get32(region + rg_bounds + 4), 0u);
        r.cpu().a[0] = window;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
        CHECK_EQ(r.exec.free_bytes(), free);
    }
}

// A window opens on the public screen its tags name, whatever screen is in
// front, and takes the flags other tags set.
void a_window_opens_on_the_public_screen_its_tags_name() {
    constexpr u32 kTags = kData + 0x2800;
    constexpr u32 kName = kData + 0x2880;
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 shared = open_new(r, kNewScreen);
    const u32 front = open_new(r, kNewScreen);
    CHECK(shared != 0 && front != 0);
    r.intuition.set_default_screen(shared);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, 0, 0, 0, 0);
    const auto screen_of = [&](std::initializer_list<std::pair<u32, u32>> tags) {
        const u32 window = open_win_tags(r, kNewWindow, r.tags(kTags, tags));
        if (window == 0) {
            return 0u;
        }
        const u32 screen = r.get32(window + wd_WScreen);
        r.intuition.close_window(window);
        return screen;
    };
    CHECK_EQ(screen_of({{TAG_DONE, 0}}), shared);
    CHECK_EQ(screen_of({{WA_PubScreen, 0}, {TAG_DONE, 0}}), shared);
    CHECK_EQ(screen_of({{WA_PubScreen, front}, {TAG_DONE, 0}}), front);
    r.str(kName, "workbench");
    CHECK_EQ(screen_of({{WA_PubScreenName, kName}, {TAG_DONE, 0}}), shared);
    CHECK_EQ(screen_of({{WA_PubScreenName, 0}, {TAG_DONE, 0}}), shared);
    r.str(kName, "Nowhere");
    CHECK_EQ(screen_of({{WA_PubScreenName, kName}, {TAG_DONE, 0}}), 0u);
    CHECK_EQ(screen_of({{WA_PubScreenName, kName}, {WA_PubScreenFallBack, 1}, {TAG_DONE, 0}}),
             shared);
    const auto flags_of = [&](std::initializer_list<std::pair<u32, u32>> tags) {
        const u32 window = open_win_tags(r, kNewWindow, r.tags(kTags, tags));
        CHECK(window != 0);
        const u32 flags = r.get32(window + wd_Flags);
        r.intuition.close_window(window);
        return flags & (WFLG_REFRESHBITS | WFLG_RMBTRAP | WFLG_NOCAREREFRESH | WFLG_NEWLOOKMENUS);
    };
    CHECK_EQ(flags_of({{WA_SimpleRefresh, 1}, {WA_RMBTrap, 1}, {TAG_DONE, 0}}),
             WFLG_SIMPLE_REFRESH | WFLG_RMBTRAP);
    CHECK_EQ(flags_of({{WA_Flags, WFLG_SIMPLE_REFRESH}, {WA_SimpleRefresh, 0},
                       {WA_NoCareRefresh, 1}, {TAG_DONE, 0}}),
             WFLG_SIMPLE_REFRESH | WFLG_NOCAREREFRESH);
    CHECK_EQ(flags_of({{WA_Flags, WFLG_SIMPLE_REFRESH}, {WA_SmartRefresh, 1},
                       {WA_NewLookMenus, 1}, {TAG_DONE, 0}}),
             WFLG_NEWLOOKMENUS);
}

// SetWindowPointerA gives a window the image of a pointerclass object, the
// busy pointer or, without a tag, the one every window has.
void a_window_takes_a_pointer_object_and_the_busy_pointer() {
    constexpr u32 kTags = kData + 0x2800;
    constexpr u32 kName = kData + 0x2880;
    GfxRig r;
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 10000000ULL;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 10, 20, 100, 60, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    put_pointer_bitmap(r, kPointerBitmapA, kPointerPlanes);
    Boopsi& boopsi = r.intuition.boopsi();
    r.str(kName, "pointerclass");
    const u32 object =
        boopsi.new_object(0, kName, r.tags(kTags, {{POINTERA_BitMap, kPointerBitmapA},
                                                   {POINTERA_WordWidth, 1},
                                                   {POINTERA_XOffset, static_cast<u32>(-4)},
                                                   {POINTERA_YOffset, static_cast<u32>(-9)},
                                                   {TAG_DONE, 0}}));
    CHECK(object != 0);
    const u32 free = r.exec.free_bytes();
    const auto set = [&](std::initializer_list<std::pair<u32, u32>> tags) {
        r.cpu().a[0] = window;
        r.cpu().a[1] = r.tags(kTags, tags);
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetWindowPointerA), ExitReason::Halt);
    };
    const auto tick = [&r](u32 times) {
        for (u32 i = 0; i < times; ++i) {
            g_fake_time_us += 100000;
            r.intuition.intui_ticks();
        }
    };
    const auto busy = [&r] {
        return r.display.pointer != nullptr &&
               r.display.pointer->hot_x == kBusyPointerShape.hot_x &&
               std::memcmp(r.display.pointer->pixels, kBusyPointerShape.pixels,
                           sizeof kBusyPointerShape.pixels) == 0;
    };

    r.refreshes.clear();
    set({{WA_Pointer, object}, {TAG_DONE, 0}});
    CHECK(!r.refreshes.empty());
    CHECK(r.display.pointer != nullptr);
    CHECK_EQ(r.display.pointer->width, 16);
    CHECK_EQ(r.display.pointer->height, 16);
    CHECK_EQ(r.display.pointer->hot_x, 4);
    CHECK_EQ(r.display.pointer->hot_y, 9);
    CHECK_EQ(r.display.pointer->pixels[0][4], 3u);
    CHECK_EQ(r.exec.free_bytes(), free);

    set({{WA_BusyPointer, 1}, {WA_Pointer, object}, {TAG_DONE, 0}});
    CHECK(busy());
    // IPrefs' busy pointer takes the place of the built-in one at once.
    CHECK_EQ(set_pointer_prefs(r, kPointerBitmapA, 2, 1, 1), 0xFFFFFFFFu);
    CHECK_EQ(r.display.pointer->hot_x, 2);
    set({{TAG_DONE, 0}});
    CHECK(r.display.pointer == nullptr);

    // With a delay the pointer comes after a moment, unless another change
    // comes before.
    set({{WA_BusyPointer, 1}, {WA_PointerDelay, 1}, {TAG_DONE, 0}});
    CHECK(r.display.pointer == nullptr);
    tick(4);
    CHECK(r.display.pointer == nullptr);
    tick(1);
    CHECK(r.display.pointer != nullptr);
    set({{TAG_DONE, 0}});
    set({{WA_BusyPointer, 1}, {WA_PointerDelay, 1}, {TAG_DONE, 0}});
    tick(3);
    set({{TAG_DONE, 0}});
    tick(6);
    CHECK(r.display.pointer == nullptr);

    // What is no object of the class, or has no image, gives the shared one.
    set({{WA_Pointer, object}, {TAG_DONE, 0}});
    set({{WA_Pointer, kPointerBitmapA}, {TAG_DONE, 0}});
    CHECK(r.display.pointer == nullptr);
    r.put16(kPointerBitmapA + bm_Rows, 0);
    set({{WA_Pointer, object}, {TAG_DONE, 0}});
    CHECK(r.display.pointer == nullptr);
    put_pointer_bitmap(r, kPointerBitmapA, kPointerPlanes);

    // The image is a copy, and a window may open with its pointer.
    r.cpu().a[0] = 0;
    r.cpu().a[1] = r.tags(kTags, {{WA_Width, 80},
                                  {WA_Height, 40},
                                  {WA_Activate, 1},
                                  {WA_Pointer, object},
                                  {TAG_DONE, 0}});
    const u32 second = r.result(Base::Intuition, intuition_lvo::OpenWindowTagList);
    CHECK(second != 0);
    boopsi.dispose_object(object);
    CHECK(r.display.pointer != nullptr);
    CHECK_EQ(r.display.pointer->hot_y, 9);
    r.intuition.close_window(second);
    CHECK(r.display.pointer == nullptr);
}

// A program may take the pointer's sprite, as MouseBlanker does with a blank
// image while keys are typed; RethinkDisplay brings the pointer back.
void the_pointers_sprite_takes_a_programs_image() {
    constexpr u32 kSimple = kData + 0x2800;
    constexpr u32 kImage = kData + 0x2840;
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    CHECK(r.display.pointer == nullptr);
    for (u32 i = 0; i < 32; i += 4) {
        r.put32(kSimple + i, 0);
        r.put32(kImage + i, 0);
    }
    const auto change = [&r] {
        r.cpu().a[0] = 0;
        r.cpu().a[1] = kSimple;
        r.cpu().a[2] = kImage;
        CHECK_EQ(r.call(Base::Graphics, graphics_lvo::ChangeSprite), ExitReason::Halt);
    };
    r.refreshes.clear();
    change();
    CHECK(!r.refreshes.empty());
    CHECK(r.display.pointer != nullptr);
    CHECK_EQ(r.display.pointer->height, 0);
    CHECK_EQ(r.display.pointer->hot_x, kDefaultPointerShape.hot_x);

    // The same again draws nothing.
    r.refreshes.clear();
    change();
    CHECK(r.refreshes.empty());

    r.put16(kSimple + 4, 1);
    r.put32(kImage + 4, 0x80000000);
    change();
    CHECK_EQ(r.display.pointer->height, 1);
    CHECK_EQ(r.display.pointer->pixels[0][0], 1u);
    CHECK_EQ(r.display.pointer->rgb[1], kDefaultPointerShape.rgb[1]);

    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RethinkDisplay), ExitReason::Halt);
    CHECK(r.display.pointer == nullptr);
}

void set_iprefs_type8_pens_8_to_10_are_the_pointer_colours() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    put_pointer_bitmap(r, kPointerBitmapA, kPointerPlanes);
    CHECK_EQ(set_pointer_prefs(r, kPointerBitmapA, 0, 0, 0), 0xFFFFFFFFu);
    const PointerShape* shape = r.display.pointer;
    const u32 pen8 = colormap_rgb24(r, map, 8);
    const u32 pen9 = colormap_rgb24(r, map, 9);
    const u32 pen10 = colormap_rgb24(r, map, 10);

    r.put16(kIPrefs, 8);
    r.put16(kIPrefs + 2, 0x1111);
    r.put16(kIPrefs + 4, 0x2222);
    r.put16(kIPrefs + 6, 0x3333);
    r.put16(kIPrefs + 8, 9);
    r.put16(kIPrefs + 10, 0x4444);
    r.put16(kIPrefs + 12, 0x5555);
    r.put16(kIPrefs + 14, 0x6666);
    r.put16(kIPrefs + 16, 10);
    r.put16(kIPrefs + 18, 0x7777);
    r.put16(kIPrefs + 20, 0x8888);
    r.put16(kIPrefs + 22, 0x9999);
    r.put16(kIPrefs + 24, 0xFFFF);
    r.refreshes.clear();
    set_iprefs(r, kIPrefs, 24, 8);
    CHECK_EQ(shape->rgb[1], 0x112233u);
    CHECK_EQ(shape->rgb[2], 0x445566u);
    CHECK_EQ(shape->rgb[3], 0x778899u);
    CHECK(!r.refreshes.empty());
    CHECK_EQ(colormap_rgb24(r, map, 8), pen8);
    CHECK_EQ(colormap_rgb24(r, map, 9), pen9);
    CHECK_EQ(colormap_rgb24(r, map, 10), pen10);

    // The colours go to a pointer that arrives later, and pens 0 to 7 stay screen pens.
    const u32 size = put_palette_pref(r, 1, 0xAAAA, 0xBBBB, 0xCCCC);
    set_iprefs(r, kIPrefs, size, 8);
    CHECK_EQ(colormap_rgb24(r, map, 1), 0xAABBCCu);
    CHECK_EQ(shape->rgb[1], 0x112233u);
    put_pointer_bitmap(r, kPointerBitmapB, kPointerPlanes + 0x40);
    CHECK_EQ(set_pointer_prefs(r, kPointerBitmapB, 0, 0, 0), kPointerBitmapA);
    CHECK_EQ(r.display.pointer->rgb[2], 0x445566u);
}

void set_iprefs_type9_and_apply_pen_prefs_rewrite_the_draw_info() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    CHECK(first != 0);
    r.intuition.set_default_screen(first);

    const u32 size = put_pen_prefs(r, 1, 5);
    set_iprefs(r, kIPrefs, size, 9);

    // A fresh screen made default takes kind 1's pens.
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    r.cpu().a[0] = screen;
    const u32 info = r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo);
    CHECK(info != 0);
    const u32 pens = r.get32(info + dri_Pens);
    CHECK_EQ(r.get16(pens + 10 * 2), 5u);

    // The same set rewrites a DrawInfo that already exists.
    put_pen_prefs(r, 1, 7);
    set_iprefs(r, kIPrefs, size, 9);
    r.intuition.apply_pen_prefs(screen);
    CHECK_EQ(r.get16(pens + 10 * 2), 7u);

    // PEN_C3 and PEN_C0 name the palette's colours 4 and 7, kept in pens 4
    // and 7.
    put_pen_prefs(r, 1, 0xFEFC);
    set_iprefs(r, kIPrefs, size, 9);
    r.intuition.apply_pen_prefs(screen);
    CHECK_EQ(r.get16(pens + 10 * 2), 4u);
    put_pen_prefs(r, 1, 0xFEFF);
    set_iprefs(r, kIPrefs, size, 9);
    r.intuition.apply_pen_prefs(screen);
    CHECK_EQ(r.get16(pens + 10 * 2), 7u);
}

// Images made with pens of the program's own have the sizes of 3.1 and its
// plain look on any screen; a copy of the screen's DrawInfo has the screen's.
void images_with_own_pens_have_the_classic_look() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.cpu().a[0] = screen;
    const u32 info = r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo);
    constexpr u32 kInfo = kData + 0x2800;
    constexpr u32 kPens = kData + 0x2840;
    for (u32 i = 0; i < 48; i += 2) {
        r.put16(kInfo + i, r.get16(info + i));
    }
    const auto width_of = [&](u32 which) {
        Boopsi& boopsi = r.intuition.boopsi();
        const u32 tags = r.tags(kTagList, {{SYSIA_Which, which}, {SYSIA_DrawInfo, kInfo},
                                           {TAG_DONE, 0}});
        const u32 image = boopsi.new_object(boopsi.sysi_class(), 0, tags);
        CHECK(image != 0);
        const u32 width = r.get16(image + 4);
        boopsi.dispose_object(image);
        return width;
    };
    const u32 themed = width_of(UPIMAGE);
    for (u32 i = 0; i < 12; ++i) {
        r.put16(kPens + i * 2, i % 4);
    }
    r.put16(kPens + 24, 0xFFFF);
    r.put32(kInfo + dri_Pens, kPens);
    CHECK_EQ(width_of(UPIMAGE), 18u);
    CHECK_EQ(width_of(SIZEIMAGE), 18u);
    CHECK(themed != 18u);
}

// SetIPrefs type 2 opens the font it names and keeps it: type 0 as the
// default font InitRastPort gives a RastPort, type 1 as the screen font.
// The TextAttr is copied out of IPrefs' stack, and a font the screen font
// replaces is closed.
void set_iprefs_type2_sets_the_system_and_screen_fonts() {
    GfxRig r;
    const u32 topaz = r.graphics.topaz_font();
    const u32 hasklig13 = font_address(r, 13);
    const u32 hasklig11 = font_address(r, 11);
    CHECK(hasklig13 != hasklig11);

    const u32 size = put_font_prefs(r, kIPrefs, "hasklig.font", 13, 0);
    set_iprefs(r, kIPrefs, size, 2);
    // Whatever IPrefs' stack held is gone, the font is not.
    for (u32 i = 0; i < size; ++i) {
        r.put8(kIPrefs + i, 0xAA);
    }
    CHECK_EQ(r.graphics.default_font(), hasklig13);
    CHECK_EQ(r.get32(r.graphics.graphics_base() + 154), hasklig13);
    CHECK_EQ(r.get16(hasklig13 + tf_Accessors), 1u);  // the default's
    CHECK_EQ(r.intuition.screen_font(), topaz);
    CHECK_EQ(r.intuition.screen_font_attr(), r.graphics.topaz_attr());

    // Type 1 moves only the screen font.
    put_font_prefs(r, kIPrefs, "hasklig.font", 13, 1);
    set_iprefs(r, kIPrefs, size, 2);
    for (u32 i = 0; i < size; ++i) {
        r.put8(kIPrefs + i, 0xAA);
    }
    CHECK_EQ(r.graphics.default_font(), hasklig13);
    CHECK_EQ(r.intuition.screen_font(), hasklig13);
    CHECK_EQ(r.get16(hasklig13 + tf_Accessors), 2u);  // the default and the screen's
    const u32 attr = r.intuition.screen_font_attr();
    CHECK(attr != 0);
    CHECK(r.read_str(r.get32(attr + ta_Name)) == "hasklig.font");
    CHECK_EQ(r.get16(attr + ta_YSize), 13u);

    // Another screen font closes the one it replaces, and the same one
    // again leaves the accessor where it was.
    put_font_prefs(r, kIPrefs, "hasklig.font", 11, 1);
    set_iprefs(r, kIPrefs, size, 2);
    CHECK_EQ(r.intuition.screen_font(), hasklig11);
    CHECK_EQ(r.get16(hasklig13 + tf_Accessors), 1u);
    CHECK_EQ(r.get16(hasklig11 + tf_Accessors), 1u);
    CHECK_EQ(r.get16(r.intuition.screen_font_attr() + ta_YSize), 11u);
    set_iprefs(r, kIPrefs, size, 2);
    CHECK_EQ(r.intuition.screen_font(), hasklig11);
    CHECK_EQ(r.get16(hasklig11 + tf_Accessors), 1u);
}

void close_and_open_workbench_follow_the_windows_and_the_pens() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);

    // A window that is not the Workbench's keeps CloseWorkBench from
    // resetting the screen.
    put_new_window(r, kNewWindow, 80, 60, 200, 100, 0, 0, screen, CUSTOMSCREEN);
    const u32 plain = open_win(r, kNewWindow);
    CHECK(plain != 0);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseWorkBench), 0u);
    r.cpu().a[0] = plain;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);

    put_new_window(r, kNewWindow, 80, 60, 200, 100, WFLG_WBENCHWINDOW, 0, screen,
                   CUSTOMSCREEN);
    const u32 workbench = open_win(r, kNewWindow);
    CHECK(workbench != 0);
    CHECK_EQ(r.get32(workbench + wd_Flags) & WFLG_WBENCHWINDOW, WFLG_WBENCHWINDOW);

    WorkbenchHookState hooks;
    r.intuition.set_workbench_hooks(
        Intuition::WorkbenchHooks{close_workbench_hook, open_workbench_hook, &hooks});
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseWorkBench), 1u);
    CHECK_EQ(hooks.closes, 1u);
    CHECK(logged("intuition: Workbench closed"));

    const u32 size = put_pen_prefs(r, 1, 5);
    set_iprefs(r, kIPrefs, size, 9);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::OpenWorkBench), screen);
    CHECK_EQ(hooks.opens, 1u);
    CHECK(logged("intuition: Workbench opened"));

    r.cpu().a[0] = screen;
    const u32 info = r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo);
    CHECK(info != 0);
    const u32 pens = r.get32(info + dri_Pens);
    CHECK_EQ(r.get16(pens + 10 * 2), 5u);

    // A second OpenWorkBench without a close resets the screen but opens
    // no Workbench windows.
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::OpenWorkBench), screen);
    CHECK_EQ(hooks.opens, 1u);
}

// A program that closed the Workbench and ended without opening it again
// has the Workbench open its windows again; another task's end, or the
// end of one that opened it again itself, changes nothing.
void a_workbench_closed_by_an_ended_program_opens_again() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    WorkbenchHookState hooks;
    r.intuition.set_workbench_hooks(
        Intuition::WorkbenchHooks{close_workbench_hook, open_workbench_hook, &hooks});
    constexpr u32 task = kData + 0x900;
    r.exec.set_this_task(task);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseWorkBench), 1u);
    r.intuition.reopen_workbench_closed_by(task + 0x80);
    CHECK_EQ(hooks.opens, 0u);
    r.intuition.reopen_workbench_closed_by(task);
    CHECK_EQ(hooks.opens, 1u);
    CHECK(logged("intuition: Workbench opened again after the program that closed it"));
    r.intuition.reopen_workbench_closed_by(task);
    CHECK_EQ(hooks.opens, 1u);

    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseWorkBench), 1u);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::OpenWorkBench), screen);
    CHECK_EQ(hooks.opens, 2u);
    r.intuition.reopen_workbench_closed_by(task);
    CHECK_EQ(hooks.opens, 2u);
}

constexpr u32 kModeHighRes = 0x8000;
constexpr u32 kModeEhbHighRes = 0x8080;
constexpr u32 kModeNtscHiresLace = 0x19004;
constexpr u32 kModePalHiresLace = 0x29004;
constexpr u32 kWindowGadgets = WFLG_SIZEGADGET | WFLG_DEPTHGADGET | WFLG_CLOSEGADGET |
                               WFLG_DRAGBAR;

// A struct ScreenModePrefs, as IPrefs sends it in SetIPrefs type 1.
void send_screen_mode(GfxRig& r, u32 mode_id, u32 width, u32 height, u32 depth,
                      u32 control = 3) {
    r.put32(kIPrefs, mode_id);
    r.put16(kIPrefs + 4, width);
    r.put16(kIPrefs + 6, height);
    r.put16(kIPrefs + 8, depth);
    r.put16(kIPrefs + 10, control);
    set_iprefs(r, kIPrefs, 12, 1);
}

// IPrefs' reset of the Workbench: CloseWorkBench, which has to succeed, and
// OpenWorkBench.
u32 reset_workbench(GfxRig& r) {
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseWorkBench), 1u);
    r.cpu().a[0] = 0;
    return r.result(Base::Intuition, intuition_lvo::OpenWorkBench);
}

u32 window_bitmap(GfxRig& r, u32 window) {
    return r.get32(r.get32(window + wd_RPort) + rp_BitMap);
}

// The highest pen drawn anywhere on the screen's BitMap.
u32 highest_pen_on_screen(GfxRig& r, u32 screen) {
    native::Bus bus(r.machine);
    raster::Bitmap bitmap{};
    CHECK(raster::load_bitmap(bus, screen + sc_BitMap, bitmap));
    u32 highest = 0;
    for (u32 y = 0; y < bitmap.rows; ++y) {
        for (u32 x = 0; x < bitmap.bytes_per_row * 8; ++x) {
            const u32 pen =
                raster::read_pixel(bus, bitmap, static_cast<i32>(x), static_cast<i32>(y));
            highest = pen > highest ? pen : highest;
        }
    }
    return highest;
}

// A quiet screen shows no title bar: Intuition draws nothing on it, not
// even the bar's bottom line, where a screen of its kind has one.
void a_quiet_screen_has_no_title_bar_drawn() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 256, 1, 0, 1, 0);
    r.put16(kNewScreen + ns_Type, CUSTOMSCREEN | SCREENQUIET);
    const u32 quiet = open_new(r, kNewScreen);
    CHECK(quiet != 0);
    CHECK_EQ(highest_pen_on_screen(r, quiet), 0u);

    GfxRig loud;
    put_new_screen(loud, kNewScreen, 640, 256, 1, 0, 1, 0);
    loud.put16(kNewScreen + ns_Type, CUSTOMSCREEN);
    const u32 screen = open_new(loud, kNewScreen);
    CHECK(screen != 0);
    CHECK_EQ(highest_pen_on_screen(loud, screen), 1u);
}

struct SizeHookState {
    GfxRig* rig = nullptr;
    u32 calls = 0;
    u32 width = 0;
    u32 height = 0;
};

void record_window_size(void* ctx, u32 window) {
    SizeHookState& state = *static_cast<SizeHookState*>(ctx);
    ++state.calls;
    state.width = state.rig->get16(window + wd_Width);
    state.height = state.rig->get16(window + wd_Height);
}

void set_iprefs_type_1_keeps_the_screen_mode_record() {
    GfxRig r;
    CHECK(!IntuitionTest::screen_mode(r.intuition).set);
    send_screen_mode(r, kModePalHiresLace, 0xFFFF, 0xFFFF, 4, 3);
    const auto& mode = IntuitionTest::screen_mode(r.intuition);
    CHECK(mode.set);
    CHECK_EQ(mode.mode_id, kModePalHiresLace);
    CHECK_EQ(mode.width, 0xFFFFu);
    CHECK_EQ(mode.height, 0xFFFFu);
    CHECK_EQ(mode.depth, 4u);
    CHECK_EQ(mode.control, 3u);

    // A record of fewer than 12 bytes is not taken; a later one replaces it.
    r.put32(kIPrefs, kModeHiresLace);
    set_iprefs(r, kIPrefs, 11, 1);
    CHECK_EQ(mode.mode_id, kModePalHiresLace);
    send_screen_mode(r, kModeHiresLace, 640, 400, 8, 1);
    CHECK_EQ(mode.mode_id, kModeHiresLace);
    CHECK_EQ(mode.width, 640u);
    CHECK_EQ(mode.height, 400u);
    CHECK_EQ(mode.depth, 8u);
    CHECK_EQ(mode.control, 1u);
}

// IPrefs sends the mode AmigaOS starts in, HIRES at its own size in four
// colours, before it reads screenmode.prefs. It is nobody's choice, so the
// Workbench keeps its mode; the same record sent again is one.
void the_mode_iprefs_starts_with_keeps_the_workbench_screen() {
    for (const u32 mode_id : {kModeHighRes, kModeHiresLace}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        r.intuition.set_default_screen(screen);
        const u32 planes = r.get32(screen + sc_BitMap + bm_Planes);

        send_screen_mode(r, mode_id, 0xFFFF, 0xFFFF, 2, 2);
        CHECK(!IntuitionTest::screen_mode(r.intuition).set);
        CHECK_EQ(reset_workbench(r), screen);
        CHECK_EQ(r.get16(screen + sc_Width), 640u);
        CHECK_EQ(r.get16(screen + sc_Height), 400u);
        CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 8u);
        CHECK_EQ(r.get32(screen + sc_BitMap + bm_Planes), planes);

        send_screen_mode(r, mode_id, 0xFFFF, 0xFFFF, 2, 2);
        CHECK(IntuitionTest::screen_mode(r.intuition).set);
        CHECK_EQ(reset_workbench(r), screen);
        CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 2u);
    }

    // Any other record is a choice from the first one on.
    GfxRig r;
    send_screen_mode(r, kModeHighRes, 0xFFFF, 0xFFFF, 3, 2);
    CHECK(IntuitionTest::screen_mode(r.intuition).set);
}

void close_workbench_does_not_wait_for_a_window_marked_to_stay() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    put_new_window(r, kNewWindow, 80, 60, 200, 100, 0, 0, screen, CUSTOMSCREEN);
    const u32 marked = open_win(r, kNewWindow);
    CHECK(marked != 0);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseWorkBench), 0u);

    r.intuition.keep_through_workbench_reset(0);
    r.intuition.keep_through_workbench_reset(0x1234);
    r.intuition.keep_through_workbench_reset(marked);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseWorkBench), 1u);
    CHECK(r.intuition.window_open(marked));

    // An ordinary window still keeps CloseWorkBench from succeeding.
    put_new_window(r, kNewWindow, 300, 60, 200, 100, 0, 0, screen, CUSTOMSCREEN);
    CHECK(open_win(r, kNewWindow) != 0);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseWorkBench), 0u);
}

// A screen dragged low on a tall mode stays on the view when the
// Workbench takes a shorter one.
void a_shorter_mode_keeps_a_moved_screen_on_the_view() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    move(r, screen, 350);
    CHECK_EQ(r.get16(screen + sc_TopEdge), 350u);

    send_screen_mode(r, kModeHighRes, 0xFFFF, 0xFFFF, 2);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK_EQ(r.display.mode_height, 200u);
    const u32 lowest = static_cast<u32>(200 - chrome::Metrics{}.bar_height() - 1);
    CHECK_EQ(r.get16(screen + sc_TopEdge), lowest);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_DyOffset), lowest);
    CHECK_EQ(r.display.shown_count, 1u);
    CHECK_EQ(r.display.shown[0].top, lowest);
}

void open_workbench_rebuilds_the_screen_for_the_mode_of_the_prefs() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 512, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    put_new_window(r, kNewWindow, 20, 30, 600, 450, kWindowGadgets, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    r.intuition.keep_through_workbench_reset(window);
    r.cpu().a[0] = screen;
    const u32 info = r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo);
    CHECK_EQ(r.get16(info + dri_Depth), 8u);
    const u32 old_planes = r.get32(screen + sc_BitMap + bm_Planes);
    const u32 old_window_planes = r.get32(window_bitmap(r, window) + bm_Planes);

    send_screen_mode(r, kModePalHiresLace, 0xFFFF, 0xFFFF, 4);
    CHECK_EQ(reset_workbench(r), screen);

    const u32 vp = screen + sc_ViewPort;
    CHECK_EQ(r.get16(screen + sc_Width), 640u);
    CHECK_EQ(r.get16(screen + sc_Height), 512u);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 4u);
    CHECK_EQ(r.get16(screen + sc_BitMap + bm_BytesPerRow), 80u);
    CHECK_EQ(r.get16(screen + sc_BitMap + bm_Rows), 512u);
    CHECK(r.get32(screen + sc_BitMap + bm_Planes) != old_planes);
    CHECK_EQ(r.get32(screen + sc_BitMap + bm_Planes + 4 * 4), 0u);
    CHECK_EQ(r.get16(vp + vp_Modes), kModeHiresLace);
    CHECK_EQ(r.get16(vp + vp_DWidth), 640u);
    CHECK_EQ(r.get16(vp + vp_DHeight), 512u);
    CHECK_EQ(vp_mode_id(r, screen), kModePalHiresLace);
    CHECK_EQ(r.intuition.screen_mode_id(screen), kModePalHiresLace);
    CHECK_EQ(r.get16(r.get32(vp + vp_ColorMap) + cm_Count), 32u);
    CHECK_EQ(r.get16(info + dri_Depth), 4u);
    CHECK_EQ(r.display.mode_width, 640u);
    CHECK_EQ(r.display.mode_height, 512u);
    CHECK_EQ(r.display.mode_flags, display_modes::find(kModePalHiresLace)->flags);

    // The window stays, on planes of the new depth, inside the screen.
    CHECK(r.intuition.window_open(window));
    CHECK_EQ(r.get16(window + wd_LeftEdge), 20u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 30u);
    CHECK_EQ(r.get16(window + wd_Width), 600u);
    CHECK_EQ(r.get16(window + wd_Height), 450u);
    CHECK_EQ(r.get8(window_bitmap(r, window) + bm_Depth), 4u);
    CHECK(r.get32(window_bitmap(r, window) + bm_Planes) != old_window_planes);

    // The screen and the window are drawn again in the classic pens: the
    // window's raised edge starts in SHINEPEN.
    CHECK_EQ(screen_pixel(r, screen, 20, 30), 2u);
    CHECK_EQ(screen_pixel(r, screen, 400, 14), 1u);
    CHECK(highest_pen_on_screen(r, screen) <= 3u);
    CHECK(logged("intuition: Workbench screen 640x512x4"));
}

void open_workbench_fits_its_windows_to_a_smaller_screen() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    put_new_window(r, kNewWindow, 20, 30, 600, 350, kWindowGadgets, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    r.intuition.keep_through_workbench_reset(window);
    SizeHookState hook;
    hook.rig = &r;
    r.intuition.set_size_hook(window, record_window_size, &hook);

    send_screen_mode(r, kModeHighRes, 0xFFFF, 0xFFFF, 2);
    CHECK_EQ(reset_workbench(r), screen);

    CHECK_EQ(r.get16(screen + sc_Width), 640u);
    CHECK_EQ(r.get16(screen + sc_Height), 200u);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 2u);
    CHECK_EQ(r.get16(screen + sc_ViewPort + vp_Modes), kModeHighRes);
    CHECK_EQ(r.display.mode_height, 200u);

    // Moved up and shrunk to the screen's 200 rows; its width fits as it was.
    CHECK(r.intuition.window_open(window));
    CHECK_EQ(r.get16(window + wd_LeftEdge), 20u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 0u);
    CHECK_EQ(r.get16(window + wd_Width), 600u);
    CHECK_EQ(r.get16(window + wd_Height), 200u);
    CHECK_EQ(r.get16(window + wd_MinHeight), 200u);
    CHECK_EQ(r.get16(window + wd_MaxHeight), 200u);
    CHECK_EQ(r.get16(window_bitmap(r, window) + bm_Rows), 200u);
    CHECK_EQ(r.get8(window_bitmap(r, window) + bm_Depth), 2u);

    // The window's own layout ran once, for the size it has now.
    CHECK_EQ(hook.calls, 1u);
    CHECK_EQ(hook.width, 600u);
    CHECK_EQ(hook.height, 200u);
}

// A size hook that closes another window, as a program's own layout code
// might.
struct ClosingHook {
    Intuition* intuition = nullptr;
    u32 other = 0;
};

void close_other_window(void* ctx, u32) {
    ClosingHook& hook = *static_cast<ClosingHook*>(ctx);
    if (hook.other != 0) {
        hook.intuition->close_window(hook.other);
        hook.other = 0;
    }
}

void open_workbench_lets_a_size_hook_close_a_window() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    put_new_window(r, kNewWindow, 20, 30, 300, 200, kWindowGadgets, 0, screen, CUSTOMSCREEN);
    const u32 first = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 40, 50, 300, 200, kWindowGadgets, 0, screen, CUSTOMSCREEN);
    const u32 second = open_win(r, kNewWindow);
    CHECK(first != 0 && second != 0);
    r.intuition.keep_through_workbench_reset(first);
    r.intuition.keep_through_workbench_reset(second);
    ClosingHook hook{&r.intuition, second};
    r.intuition.set_size_hook(first, close_other_window, &hook);
    const u32 free_before = r.exec.free_bytes();
    const u32 exec_base = r.get32(4);

    send_screen_mode(r, kModeHighRes, 0xFFFF, 0xFFFF, 2);
    CHECK_EQ(reset_workbench(r), screen);

    CHECK(r.intuition.window_open(first));
    CHECK(!r.intuition.window_open(second));
    CHECK_EQ(r.get8(window_bitmap(r, first) + bm_Depth), 2u);
    // Nothing was written for the closed window, and the planes made for it
    // went back.
    CHECK_EQ(r.get32(4), exec_base);
    CHECK(r.exec.free_bytes() > free_before);
}

// Under ECS, IPrefs holds the depth of screenmode.prefs to the four planes
// GetDisplayInfoData gives for High Res Laced. The Workbench is not held to
// the chips, so that depth keeps the mode's eight; fewer are a choice.
void open_workbench_is_not_held_to_the_chips_by_iprefs() {
    GfxRig r;
    const ChipLimitFor held(display_modes::ChipLimit::Ecs);
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);

    send_screen_mode(r, kModePalHiresLace, 0xFFFF, 0xFFFF, 4);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK_EQ(r.get16(screen + sc_Height), 512u);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 8u);

    send_screen_mode(r, kModePalHiresLace, 0xFFFF, 0xFFFF, 3);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 3u);
}

void open_workbench_keeps_a_screen_that_has_the_mode_of_the_prefs() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    put_new_window(r, kNewWindow, 20, 30, 300, 200, 0, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    r.intuition.keep_through_workbench_reset(window);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    const u32 backdrop = r.get32(r.intuition.backdrop_rastport(screen) + rp_BitMap);
    const u32 planes = r.get32(screen + sc_BitMap + bm_Planes);
    const u32 backdrop_planes = r.get32(backdrop + bm_Planes);
    const u32 colors = r.get32(map + cm_ColorTable);
    const u32 window_planes = r.get32(window_bitmap(r, window) + bm_Planes);
    const auto unchanged = [&] {
        CHECK_EQ(r.get32(screen + sc_BitMap + bm_Planes), planes);
        CHECK_EQ(r.get32(backdrop + bm_Planes), backdrop_planes);
        CHECK_EQ(r.get32(map + cm_ColorTable), colors);
        CHECK_EQ(r.get32(window_bitmap(r, window) + bm_Planes), window_planes);
        CHECK_EQ(r.get16(screen + sc_Height), 400u);
        CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 8u);
        CHECK_EQ(r.intuition.screen_mode_id(screen), kModeHiresLace);
    };

    // The default monitor and NTSC are one here, and 0xFFFF is the mode's size.
    send_screen_mode(r, kModeNtscHiresLace, 0xFFFF, 0xFFFF, 8, 1);
    CHECK_EQ(reset_workbench(r), screen);
    unchanged();

    send_screen_mode(r, kModeHiresLace, 640, 400, 8);
    CHECK_EQ(reset_workbench(r), screen);
    unchanged();
}

void open_workbench_keeps_the_screen_for_a_mode_it_cannot_have() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const u32 planes = r.get32(screen + sc_BitMap + bm_Planes);
    const auto unchanged = [&] {
        CHECK_EQ(r.get32(screen + sc_BitMap + bm_Planes), planes);
        CHECK_EQ(r.get16(screen + sc_Width), 640u);
        CHECK_EQ(r.get16(screen + sc_Height), 400u);
        CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 8u);
    };

    send_screen_mode(r, kModeUnknown, 0xFFFF, 0xFFFF, 8);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK(logged("intuition: Workbench screen mode $31004 not usable"));
    unchanged();

    // Seven planes are more than Extra Half-Brite has, and no planes at all
    // make no screen.
    send_screen_mode(r, kModeEhbHighRes, 0xFFFF, 0xFFFF, 7);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK(logged("intuition: Workbench screen mode $8080 not usable"));
    unchanged();

    send_screen_mode(r, kModeHiresLace, 0xFFFF, 0xFFFF, 0);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK(logged("intuition: Workbench screen mode $8004 not usable"));
    unchanged();
}

// Hombre starts as a PAL machine: ExecBase and GfxBase say so from the
// start, and the Workbench the kernel opens, of no mode and the standard
// size, is PAL:High Res Laced at 640x512. The screen mode DOS seeds for it
// leaves it as it is; a mode of the default monitor that IPrefs sends is
// the PAL monitor's, and so is QueryOverscan's rectangle for one.
void a_pal_machine_opens_a_pal_workbench() {
    g_video_timing.init(nullptr, nullptr, VideoStandard::Pal);
    GfxRig r;
    CHECK_EQ(r.get8(r.base(Base::Exec) + 530), 50u);         // VBlankFrequency
    CHECK_EQ(r.get16(r.base(Base::Graphics) + 206), 0x14u);  // DisplayFlags
    put_new_screen(r, kNewScreen, 0xFFFF, 0xFFFF, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    CHECK_EQ(r.get16(screen + sc_Width), 640u);
    CHECK_EQ(r.get16(screen + sc_Height), 512u);
    CHECK_EQ(r.intuition.screen_mode_id(screen), kModePalHiresLace);
    CHECK_EQ(r.display.mode_height, 512u);
    CHECK_EQ(g_video_timing.standard(), VideoStandard::Pal);

    const u32 planes = r.get32(screen + sc_BitMap + bm_Planes);
    send_screen_mode(r, kModePalHiresLace, 0xFFFF, 0xFFFF, 8, 1);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK_EQ(r.get32(screen + sc_BitMap + bm_Planes), planes);
    CHECK_EQ(r.get16(screen + sc_Height), 512u);

    send_screen_mode(r, kModeHighRes, 0xFFFF, 0xFFFF, 2);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK_EQ(r.get16(screen + sc_Height), 256u);
    CHECK_EQ(r.intuition.screen_mode_id(screen), 0x29000u);
    CHECK_EQ(r.display.mode_height, 256u);
    CHECK_EQ(g_video_timing.standard(), VideoStandard::Pal);

    constexpr u32 kRectAt = kData + 0x3900;
    r.cpu().a[0] = kModeHighRes;
    r.cpu().a[1] = kRectAt;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::QueryOverscan), 1u);
    CHECK_EQ(r.get16(kRectAt + 4), 639u);
    CHECK_EQ(r.get16(kRectAt + 6), 255u);
}

void open_workbench_keeps_the_screen_when_memory_runs_out() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    put_new_window(r, kNewWindow, 20, 30, 300, 200, 0, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    r.intuition.keep_through_workbench_reset(window);
    const u32 planes = r.get32(screen + sc_BitMap + bm_Planes);
    const u32 window_planes = r.get32(window_bitmap(r, window) + bm_Planes);

    // Room for small blocks stays, none for the planes of a larger screen.
    std::vector<u32> blocks;
    for (;;) {
        const u32 at = r.exec.raw_alloc(4096, MEMF_PUBLIC);
        if (at == 0) {
            break;
        }
        blocks.push_back(at);
    }
    CHECK(blocks.size() > 8);
    for (u32 i = 0; i < 8; ++i) {
        r.exec.raw_free(blocks[i], 4096);
    }
    send_screen_mode(r, kModePalHiresLace, 0xFFFF, 0xFFFF, 8);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK(logged("intuition: no memory for the Workbench screen mode"));
    CHECK_EQ(r.get16(screen + sc_Height), 400u);
    CHECK_EQ(r.get32(screen + sc_BitMap + bm_Planes), planes);
    CHECK_EQ(r.get32(window_bitmap(r, window) + bm_Planes), window_planes);
    CHECK_EQ(r.intuition.screen_mode_id(screen), kModeHiresLace);
    for (u32 i = 8; i < blocks.size(); ++i) {
        r.exec.raw_free(blocks[i], 4096);
    }
}

// The window chrome, the title bars and the gadgets of screens of one and
// four planes use the DrawInfo's pens, 0 to 3 by default, which a screen of
// one plane shows as 0 and 1; nothing is drawn in a pen above 3.
void shallow_screens_draw_the_chrome_in_the_classic_pens() {
    for (const u32 depth : {1u, 4u}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        CHECK_EQ(r.get16(r.get32(screen + sc_ViewPort + vp_ColorMap) + cm_Count), 32u);

        put_prop_info(r, kProp1, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 4);
        put_gadget(r, kGad1, 0, 20, 20, 12, 40, 0, 0, GTYP_PROPGADGET, kProp1);
        r.str(kWinTitle, "H");
        put_new_window(r, kNewWindow, 20, 20, 200, 100,
                       WFLG_ACTIVATE | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET, kWinTitle, 0, 0);
        r.put32(kNewWindow + nw_FirstGadget, kGad1);
        CHECK(open_win(r, kNewWindow) != 0);

        const u32 mask = (1u << depth) - 1;
        CHECK_EQ(screen_pixel(r, screen, 20, 20), 2u & mask);
        CHECK_EQ(screen_pixel(r, screen, 100, 25), 3u & mask);
        // The close glyph's dark and light edges, the face round it and
        // the light line of the groove that ends its cell.
        CHECK_EQ(screen_pixel(r, screen, 24, 27), 1u & mask);
        CHECK_EQ(screen_pixel(r, screen, 30, 27), 2u & mask);
        CHECK_EQ(screen_pixel(r, screen, 22, 27), 3u & mask);
        CHECK_EQ(screen_pixel(r, screen, 36, 27), 2u & mask);
        CHECK(highest_pen_on_screen(r, screen) <= 3u);
    }
}

void chrome_palette_follows_the_default_screen_pens() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);

    // Pen 2 is the default BARBLOCKPEN, the menu paper.
    u32 size = put_palette_pref(r, 2, 0xFFFF, 0, 0);
    set_iprefs(r, kIPrefs, size, 8);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kMenuPaperPen), 0xFF0000u);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kScreenBar3), chrome::screen_bar_rgb(0xFF0000, 3));

    // Pen 3 is the default FILLPEN, the active title bar.
    size = put_palette_pref(r, 3, 0, 0, 0xFFFF);
    set_iprefs(r, kIPrefs, size, 8);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kActiveBar0), 0x4D4DFFu);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kActiveBar7), 0x0000B3u);
}

// The top four pens of a screen of 16 colours or more take the colours of
// pens 4..7, the colours 4..7 of an eight-colour icon, and follow them when
// Palette prefs set them; a prefs entry for a top pen itself wins.
void top_pens_follow_pens_four_to_seven() {
    for (const u32 depth : {4u, 5u, 6u, 7u, 8u}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        r.intuition.set_default_screen(screen);
        const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
        const u32 first = (1u << depth) - chrome::kTopPens;

        const auto tops_match = [&](u32 skip) {
            for (u32 pen = 0; pen < chrome::kTopPens; ++pen) {
                if (pen != skip) {
                    CHECK_EQ(colormap_rgb24(r, map, first + pen),
                             colormap_rgb24(r, map, 4 + pen));
                }
            }
        };
        tops_match(chrome::kTopPens);
        // None of them is one of the four low pens.
        for (u32 pen = 0; pen < chrome::kTopPens; ++pen) {
            CHECK(colormap_rgb24(r, map, first + pen) != colormap_rgb24(r, map, pen));
        }

        const u32 colours[chrome::kTopPens] = {0x112233, 0x445566, 0x778899, 0xAABBCC};
        for (u32 pen = 0; pen < chrome::kTopPens; ++pen) {
            const u32 size = put_palette_pref(r, 4 + pen, (colours[pen] >> 8) & 0xFF00,
                                             colours[pen] & 0xFF00,
                                             (colours[pen] << 8) & 0xFF00);
            set_iprefs(r, kIPrefs, size, 8);
            tops_match(chrome::kTopPens);
            CHECK_EQ(colormap_rgb24(r, map, first + pen), colours[pen]);
        }
        // An entry for the first top pen itself keeps it apart from pen 4.
        const u32 size = put_palette_pref(r, first, 0x1100, 0x2200, 0x3300);
        set_iprefs(r, kIPrefs, size, 8);
        CHECK_EQ(colormap_rgb24(r, map, first), 0x112233u);
        const u32 again = put_palette_pref(r, 4, 0xFF00, 0, 0);
        set_iprefs(r, kIPrefs, again, 8);
        CHECK_EQ(colormap_rgb24(r, map, 4), 0xFF0000u);
        CHECK_EQ(colormap_rgb24(r, map, first), 0x112233u);
        tops_match(0);
    }
}

// The type 8 records of a 3.1 Palette editor that nobody edited, as IPrefs
// sends them: the eight colours it has without a prefs file.
u32 put_editor_palette(GfxRig& r) {
    const u32 colours[8] = {0xAAA, 0x000, 0xFFF, 0x68B, 0xE44, 0x5D5, 0x04D, 0xE90};
    u32 at = kIPrefs;
    for (u32 pen = 0; pen < 8; ++pen) {
        r.put16(at, pen);
        r.put16(at + 2, ((colours[pen] >> 8) & 0xF) * 0x1111);
        r.put16(at + 4, ((colours[pen] >> 4) & 0xF) * 0x1111);
        r.put16(at + 6, (colours[pen] & 0xF) * 0x1111);
        at += 8;
    }
    r.put16(at, 0xFFFF);
    return at + 2 - kIPrefs;
}

// The default screen has the editor's colours in pens 0..3, so using them
// changes nothing. No eight-colour icon is drawn for the editor's colours of
// pens 4..7, so those pens keep theirs; any other colour for one is taken.
void the_editor_palette_changes_no_colour_of_the_default_screen() {
    for (const u32 depth : {3u, 8u}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        r.intuition.set_default_screen(screen);
        const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
        const u32 pens = 1u << depth;
        u32 opened[256]{};
        for (u32 pen = 0; pen < pens; ++pen) {
            opened[pen] = colormap_rgb24(r, map, pen);
        }
        const auto unchanged = [&] {
            for (u32 pen = 0; pen < pens; ++pen) {
                CHECK_EQ(colormap_rgb24(r, map, pen), opened[pen]);
            }
        };

        set_iprefs(r, kIPrefs, put_editor_palette(r), 8);
        unchanged();

        const u32 size = put_palette_pref(r, 6, 0x1100, 0x2200, 0x3300);
        set_iprefs(r, kIPrefs, size, 8);
        CHECK_EQ(colormap_rgb24(r, map, 6), 0x112233u);
        if (depth == 8) {
            CHECK_EQ(colormap_rgb24(r, map, pens - 2), 0x112233u);
        }
        // Back to the editor's defaults.
        set_iprefs(r, kIPrefs, put_editor_palette(r), 8);
        unchanged();
    }
}

// Preferences hold the default screen's four colours and the pointer's, and
// follow the colours IPrefs sends.
void preferences_hold_the_default_and_the_iprefs_colours() {
    constexpr u32 kPrefsAt = kData + 0x3800;
    constexpr u32 kColor17 = 102;
    constexpr u32 kColor0 = 110;
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const auto read = [&](u32 lvo) {
        for (u32 i = 0; i < 232; ++i) {
            r.put8(kPrefsAt + i, 0x55);
        }
        r.cpu().a[0] = kPrefsAt;
        r.cpu().d[0] = 232;
        CHECK_EQ(r.result(Base::Intuition, lvo), kPrefsAt);
    };
    const auto defaults = [&] {
        const u32 colours[4] = {0x0AAA, 0x0000, 0x0FFF, 0x068B};
        for (u32 i = 0; i < 4; ++i) {
            CHECK_EQ(r.get16(kPrefsAt + kColor0 + i * 2), colours[i]);
        }
        CHECK_EQ(r.get16(kPrefsAt + kColor17), 0x0E44u);
        CHECK_EQ(r.get16(kPrefsAt + kColor17 + 2), 0x0000u);
        CHECK_EQ(r.get16(kPrefsAt + kColor17 + 4), 0x0EECu);
        // ViewInitX and ViewInitY, where InitView places a View.
        CHECK_EQ(r.get16(kPrefsAt + 120), 0x81u);
        CHECK_EQ(r.get16(kPrefsAt + 122), 0x2Cu);
    };
    read(intuition_lvo::GetDefPrefs);
    defaults();
    read(intuition_lvo::GetPrefs);
    defaults();

    set_iprefs(r, kIPrefs, put_palette_pref(r, 3, 0x1111, 0x2222, 0x3333), 8);
    set_iprefs(r, kIPrefs, put_palette_pref(r, 8, 0x4444, 0x5555, 0x6666), 8);
    read(intuition_lvo::GetPrefs);
    CHECK_EQ(r.get16(kPrefsAt + kColor0), 0x0AAAu);
    CHECK_EQ(r.get16(kPrefsAt + kColor0 + 6), 0x0123u);
    CHECK_EQ(r.get16(kPrefsAt + kColor17), 0x0456u);
    CHECK_EQ(r.get16(kPrefsAt + kColor17 + 4), 0x0EECu);
    read(intuition_lvo::GetDefPrefs);
    defaults();
}

void menu_strip_vectors_write_the_window_field() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    r.cpu().a[0] = window;
    r.cpu().a[1] = kMenu;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::SetMenuStrip), 1u);
    CHECK_EQ(r.get32(window + 28), kMenu);
    r.cpu().a[0] = window;
    r.cpu().a[1] = kMenu2;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ResetMenuStrip), 1u);
    CHECK_EQ(r.get32(window + 28), kMenu2);

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ClearMenuStrip), ExitReason::Halt);
    CHECK_EQ(r.get32(window + 28), 0u);

    r.cpu().a[0] = 0;
    r.cpu().a[1] = kMenu;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::SetMenuStrip), 0u);
}

void item_address_follows_the_menu_numbers() {
    GfxRig r;
    r.put32(kMenu + mu_NextMenu, kMenu2);
    r.put32(kMenu + mu_FirstItem, kItem0);
    r.put32(kMenu2 + mu_NextMenu, 0);
    r.put32(kMenu2 + mu_FirstItem, kItem2);
    r.put32(kItem0 + mi_NextItem, kItem1);
    r.put32(kItem0 + mi_SubItem, kSub0);
    r.put32(kItem1 + mi_NextItem, 0);
    r.put32(kItem1 + mi_SubItem, 0);
    r.put32(kItem2 + mi_NextItem, 0);
    r.put32(kItem2 + mi_SubItem, 0);
    r.put32(kSub0 + mi_NextItem, kSub1);
    r.put32(kSub0 + mi_SubItem, 0);
    r.put32(kSub1 + mi_NextItem, 0);
    r.put32(kSub1 + mi_SubItem, 0);

    r.cpu().a[0] = kMenu;
    r.cpu().d[0] = 0xFFFF;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), 0u);
    r.cpu().d[0] = 0xF800;  // menu 0, item 0, no subitem
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), kItem0);
    r.cpu().d[0] = 0xF820;  // menu 0, item 1
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), kItem1);
    r.cpu().d[0] = 0xF801;  // menu 1, item 0
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), kItem2);
    r.cpu().d[0] = 0x0000;  // menu 0, item 0, subitem 0
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), kSub0);
    r.cpu().d[0] = 0x0800;  // menu 0, item 0, subitem 1
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), kSub1);
    r.cpu().d[0] = 0x0020;  // subitem 0 of item 1, which has none
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), kItem1);
    r.cpu().d[0] = 0xF802;  // menu 2 does not exist
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), 0u);
    r.cpu().d[0] = 0xF8A0;  // item 5 does not exist
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), 0u);
    r.cpu().d[0] = 0x2800;  // subitem 5 does not exist
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), 0u);

    r.cpu().a[0] = 0;
    r.cpu().d[0] = 0xF800;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ItemAddress), 0u);
}

// OnMenu and OffMenu change the enable bit of what the number names.
void on_menu_and_off_menu_follow_the_menu_numbers() {
    GfxRig r;
    constexpr u32 kStrip = 28;  // wd_MenuStrip
    constexpr u32 kWindow = kNewWindow;
    r.put32(kWindow + kStrip, kMenu);
    r.put32(kMenu + mu_NextMenu, 0);
    r.put16(kMenu + mu_Flags, MENUENABLED);
    r.put32(kMenu + mu_FirstItem, kItem0);
    r.put32(kItem0 + mi_NextItem, 0);
    r.put16(kItem0 + mi_Flags, ITEMENABLED | ITEMTEXT);
    r.put32(kItem0 + mi_SubItem, kSub0);
    r.put32(kSub0 + mi_NextItem, 0);
    r.put16(kSub0 + mi_Flags, ITEMENABLED);
    r.put32(kSub0 + mi_SubItem, 0);
    const auto call = [&](u32 lvo, u32 number) {
        r.cpu().a[0] = kWindow;
        r.cpu().d[0] = number;
        CHECK_EQ(r.call(Base::Intuition, lvo), ExitReason::Halt);
    };

    call(intuition_lvo::OffMenu, 0xF800);  // item 0
    CHECK_EQ(r.get16(kItem0 + mi_Flags), static_cast<u32>(ITEMTEXT));
    CHECK_EQ(r.get16(kSub0 + mi_Flags), static_cast<u32>(ITEMENABLED));
    CHECK_EQ(r.get16(kMenu + mu_Flags), static_cast<u32>(MENUENABLED));
    call(intuition_lvo::OnMenu, 0xF800);
    CHECK_EQ(r.get16(kItem0 + mi_Flags), static_cast<u32>(ITEMENABLED | ITEMTEXT));
    call(intuition_lvo::OffMenu, 0x0000);  // subitem 0
    CHECK_EQ(r.get16(kSub0 + mi_Flags), 0u);
    call(intuition_lvo::OffMenu, 0xFFE0);  // the whole menu
    CHECK_EQ(r.get16(kMenu + mu_Flags), 0u);
    call(intuition_lvo::OnMenu, 0xFFE0);
    CHECK_EQ(r.get16(kMenu + mu_Flags), static_cast<u32>(MENUENABLED));
    r.put32(kItem0 + mi_SubItem, 0);
    call(intuition_lvo::OffMenu, 0x0000);  // subitem 0 of an item without one
    CHECK_EQ(r.get16(kItem0 + mi_Flags), static_cast<u32>(ITEMTEXT));
    call(intuition_lvo::OffMenu, 0xFFFF);  // names nothing
    CHECK_EQ(r.get16(kMenu + mu_Flags), static_cast<u32>(MENUENABLED));
}

void report_mouse_sets_the_window_flag() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const auto report = [&](u32 on) {
        r.cpu().a[0] = window;
        r.cpu().d[0] = on;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ReportMouse), ExitReason::Halt);
        return r.get32(window + wd_Flags) & WFLG_REPORTMOUSE;
    };
    CHECK_EQ(report(1), static_cast<u32>(WFLG_REPORTMOUSE));
    CHECK_EQ(report(0), 0u);
}

void put_menu(GfxRig& r, u32 at, u32 name, i32 left, u32 width, u16 flags, u32 first,
              u32 next) {
    r.put32(at + mu_NextMenu, next);
    r.put16(at + mu_LeftEdge, static_cast<u32>(left));
    r.put16(at + mu_TopEdge, 0);
    r.put16(at + mu_Width, width);
    r.put16(at + mu_Height, 9);
    r.put16(at + mu_Flags, flags);
    r.put32(at + mu_MenuName, name);
    r.put32(at + mu_FirstItem, first);
}

void put_item(GfxRig& r, u32 at, u32 fill, u32 text, i32 left, i32 top, i32 width, i32 height,
              u16 flags, u32 next, u32 sub, u32 mutual, u8 command) {
    if (fill != 0) {
        r.put16(fill + 4, 2);
        r.put16(fill + 6, 1);
        r.put32(fill + it_IText, text);
    }
    r.put32(at + mi_NextItem, next);
    r.put16(at + mi_LeftEdge, static_cast<u32>(left));
    r.put16(at + mi_TopEdge, static_cast<u32>(top));
    r.put16(at + mi_Width, static_cast<u32>(width));
    r.put16(at + mi_Height, static_cast<u32>(height));
    r.put16(at + mi_Flags, flags);
    r.put32(at + mi_MutualExclude, mutual);
    r.put32(at + mi_ItemFill, fill);
    r.put8(at + mi_Command, command);
    r.put32(at + mi_SubItem, sub);
    r.put16(at + mi_NextSelect, 0);
}

void put_two_title_strip(GfxRig& r) {
    r.str(kMenuFile, "File");
    r.str(kMenuEdit, "Edit");
    r.str(kTextA0, "Open");
    r.str(kTextA1, "Save");
    r.str(kTextA2, "Quit");
    r.str(kTextB0, "Paste");
    r.str(kTextB1, "Copy");
    r.str(kTextSub0, "One");
    r.str(kTextSub1, "Two");
    put_menu(r, kMenuA, kMenuFile, 0, 48, MENUENABLED, kItemA0, kMenuB);
    put_menu(r, kMenuB, kMenuEdit, 48, 48, MENUENABLED, kItemB0, 0);
    const u16 flags = ITEMTEXT | ITEMENABLED | HIGHCOMP;
    put_item(r, kItemA0, kFillA0, kTextA0, 0, 0, 68, 9, flags, kItemA1, 0, 0, 0);
    put_item(r, kItemA1, kFillA1, kTextA1, 0, 9, 68, 9, flags, kItemA2, 0, 0, 0);
    put_item(r, kItemA2, kFillA2, kTextA2, 0, 18, 68, 9, flags, 0, 0, 0, 0);
    put_item(r, kItemB0, kFillB0, kTextB0, 0, 0, 60, 9, flags, kItemB1, 0, 0, 0);
    put_item(r, kItemB1, kFillB1, kTextB1, 0, 9, 60, 9, flags, 0, 0, 0, 0);
}

u32 open_menu_window(GfxRig& r, u32 flags, u32 idcmp) {
    put_new_window(r, kNewWindow, 20, 30, 120, 80, flags, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, idcmp);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    return window;
}

void set_strip(GfxRig& r, u32 window, u32 strip) {
    r.cpu().a[0] = window;
    r.cpu().a[1] = strip;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::SetMenuStrip), 1u);
}

void lend_menus(GfxRig& r, u32 from, u32 to) {
    r.cpu().a[0] = from;
    r.cpu().a[1] = to;
    r.call(Base::Intuition, intuition_lvo::LendMenus);
}

void menu_press(GfxRig& r, i32 x, i32 y) {
    r.intuition.pointer_event(x, y, kMouseRight, kMouseRight, 0, false);
}

void menu_move(GfxRig& r, i32 x, i32 y) {
    r.intuition.pointer_event(x, y, 0, 0, 0, true);
}

void menu_release(GfxRig& r, i32 x, i32 y) {
    r.intuition.pointer_event(x, y, 0, 0, kMouseRight, false);
}

u32 window_message(GfxRig& r, u32 window) {
    return get_msg(r, r.get32(window + wd_UserPort));
}

void drain_port(GfxRig& r, u32 window) {
    for (u32 msg = window_message(r, window); msg != 0; msg = window_message(r, window)) {
        reply_msg(r, msg);
    }
}

// SA_LikeWorkbench takes mode, size and depth from the default screen,
// before the tags beside it, and as many planes as another mode shows.
void a_screen_opens_like_the_workbench() {
    GfxRig r;
    const u32 workbench = open_tags(r, 0, r.tags(kTagList, {{SA_DisplayID, display_modes::kHiresLace},
                                                            {SA_Depth, 3},
                                                            {TAG_DONE, 0}}));
    CHECK(workbench != 0);
    r.intuition.set_default_screen(workbench);
    const auto shape = [&r](u32 screen) {
        return std::vector<u32>{r.intuition.screen_mode_id(screen), r.get16(screen + sc_Width),
                                r.get16(screen + sc_Height),
                                r.get8(screen + sc_BitMap + bm_Depth)};
    };
    put_new_screen(r, kNewScreen, 320, 200, 1, 0, 1, 0);
    CHECK(shape(open_tags(r, kNewScreen, r.tags(kTagList, {{SA_LikeWorkbench, 1},
                                                           {TAG_DONE, 0}}))) == shape(workbench));
    const u32 low = open_tags(r, 0, r.tags(kTagList, {{SA_DisplayID, display_modes::kLores},
                                                      {SA_LikeWorkbench, 1},
                                                      {TAG_DONE, 0}}));
    CHECK(low != 0);
    CHECK_EQ(r.get16(low + sc_Width), 320u);
    CHECK_EQ(r.get8(low + sc_BitMap + bm_Depth), 3u);
    const u32 flat = open_tags(r, 0, r.tags(kTagList, {{SA_Depth, 2}, {SA_LikeWorkbench, 1},
                                                       {TAG_DONE, 0}}));
    CHECK_EQ(r.get8(flat + sc_BitMap + bm_Depth), 2u);
    CHECK_EQ(shape(open_tags(r, kNewScreen, r.tags(kTagList, {{SA_LikeWorkbench, 0},
                                                              {TAG_DONE, 0}})))[1],
             320u);
}

// A screen opened in a font of its own is laid out by it: the bar is
// WBorTop and the font high, sc_Font, the RastPort and the DrawInfo name
// the font, and a window on it gets a title bar of WBorTop + YSize + 1
// with buttons that fill it.
void screen_with_sa_font_sizes_its_bars_by_the_font() {
    GfxRig r;
    const u32 hasklig13 = font_address(r, 13);
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 tags = r.tags(kTagList, {{SA_Font, kBuffer}, {TAG_DONE, 0}});
    const u32 screen = open_tags(r, kNewScreen, tags);
    CHECK(screen != 0);
    CHECK_EQ(r.get8(screen + sc_WBorTop), 6u);
    CHECK_EQ(r.get8(screen + sc_BarHeight), 19u);
    const u32 attr = r.get32(screen + sc_Font);
    CHECK(attr != 0 && attr != kBuffer);
    CHECK(r.read_str(r.get32(attr + ta_Name)) == "hasklig.font");
    CHECK_EQ(r.get16(attr + ta_YSize), 13u);
    CHECK_EQ(r.get32(screen + sc_RastPort + rp_Font), hasklig13);
    CHECK_EQ(r.get16(screen + sc_RastPort + rp_TxHeight), 13u);
    CHECK_EQ(r.intuition.font_of_screen(screen), hasklig13);
    CHECK_EQ(r.get32(r.intuition.screen_draw_info(screen) + dri_Font), hasklig13);
    CHECK_EQ(r.get16(hasklig13 + tf_Accessors), 1u);
    CHECK_EQ(screen_pixel(r, screen, 300, 19), static_cast<u32>(chrome::kMenuLabelPen));
    CHECK(screen_pixel(r, screen, 300, 18) != static_cast<u32>(chrome::kMenuLabelPen));

    put_new_window(r, kNewWindow, 40, 60, 200, 100, WFLG_CLOSEGADGET | WFLG_DEPTHGADGET, 0,
                   screen, CUSTOMSCREEN);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_CLOSEWINDOW);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get8(window + wd_BorderTop), 20u);
    CHECK_EQ(r.get32(window + wd_IFont), hasklig13);
    CHECK_EQ(r.get32(r.get32(window + wd_RPort) + rp_Font), hasklig13);
    CHECK_EQ(r.get16(hasklig13 + tf_Accessors), 2u);
    CHECK_EQ(window_pixel(r, window, 100, 19), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(window_pixel(r, window, 100, 20), 0u);

    chrome::Metrics bar;
    bar.font_height = 13;
    const Rect close_box = chrome::close_button_box(bar);
    CHECK_EQ(close_box.y1 - close_box.y0 + 1, 16);
    CHECK_EQ(close_box.x1 - close_box.x0 + 1, 18);
    CHECK_EQ(close_box.y0 - 1, bar.bar_height() - 1 - close_box.y1);
    // The corner of the button a topaz bar's would not reach.
    const i32 x = 40 + close_box.x1 - 1;
    const i32 y = 60 + close_box.y1 - 1;
    r.intuition.pointer_event(x, y, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(x, y, 0, 0, kMouseLeft, false);
    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_CLOSEWINDOW);
    reply_msg(r, msg);

    r.intuition.close_window(window);
    CHECK_EQ(r.get16(hasklig13 + tf_Accessors), 1u);
    CHECK(r.intuition.close_screen(screen));
    CHECK_EQ(r.get16(hasklig13 + tf_Accessors), 0u);
}

// NewScreen.Font names the font as SA_Font does; a font not in memory
// leaves the screen in the default font.
void screen_takes_the_font_of_its_newscreen() {
    GfxRig r;
    const u32 hasklig11 = font_address(r, 11);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    r.put32(kNewScreen + ns_Font, kBuffer);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    CHECK_EQ(r.get8(screen + sc_BarHeight), 17u);
    CHECK_EQ(r.intuition.font_of_screen(screen), hasklig11);

    r.str(kBuffer + 0x40, "nowhere.font");
    const u32 other = open_new(r, kNewScreen);
    CHECK(other != 0);
    CHECK_EQ(r.get8(other + sc_BarHeight), 14u);
    CHECK_EQ(r.intuition.font_of_screen(other), r.graphics.topaz_font());
    CHECK(r.read_str(r.get32(r.get32(other + sc_Font) + ta_Name)) == "topaz.font");
}

// SA_SysFont 1 is the screen font of the preferences, which the windows
// use for their title bars but not in their RastPorts; SA_SysFont 0 is
// the default font.
void sa_sysfont_picks_the_screen_font_or_the_default_font() {
    GfxRig r;
    const u32 topaz = r.graphics.topaz_font();
    const u32 hasklig13 = font_address(r, 13);
    const u32 size = put_font_prefs(r, kIPrefs, "hasklig.font", 13, 1);
    set_iprefs(r, kIPrefs, size, 2);

    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 preferred =
        open_tags(r, kNewScreen, r.tags(kTagList, {{SA_SysFont, 1}, {TAG_DONE, 0}}));
    CHECK(preferred != 0);
    CHECK_EQ(r.get8(preferred + sc_BarHeight), 19u);
    CHECK_EQ(r.intuition.font_of_screen(preferred), hasklig13);
    put_new_window(r, kNewWindow, 40, 60, 200, 100, 0, 0, preferred, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get8(window + wd_BorderTop), 20u);
    CHECK_EQ(r.get32(window + wd_IFont), hasklig13);
    CHECK_EQ(r.get32(r.get32(window + wd_RPort) + rp_Font), topaz);

    const u32 fixed =
        open_tags(r, kNewScreen, r.tags(kTagList, {{SA_SysFont, 0}, {TAG_DONE, 0}}));
    CHECK(fixed != 0);
    CHECK_EQ(r.get8(fixed + sc_BarHeight), 14u);
    CHECK_EQ(r.intuition.font_of_screen(fixed), topaz);
}

// The default screen is in the screen font of the preferences: it takes a
// new one at once while the Workbench has no windows, moving a window out
// from under its higher bar, and otherwise when OpenWorkBench starts it
// over. A window keeps the title bar it opened with.
void default_screen_follows_the_screen_font_of_the_prefs() {
    GfxRig r;
    const u32 topaz = r.graphics.topaz_font();
    const u32 hasklig13 = font_address(r, 13);
    const u32 hasklig11 = font_address(r, 11);
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    CHECK_EQ(r.get8(screen + sc_BarHeight), 14u);
    const u32 attr = r.get32(screen + sc_Font);

    put_new_window(r, kNewWindow, 0, 15, 300, 100, 0, 0, screen, CUSTOMSCREEN);
    const u32 early = open_win(r, kNewWindow);
    CHECK(early != 0);
    CHECK_EQ(r.get16(early + wd_TopEdge), 15u);

    const u32 size = put_font_prefs(r, kIPrefs, "hasklig.font", 13, 1);
    set_iprefs(r, kIPrefs, size, 2);
    CHECK_EQ(r.get8(screen + sc_BarHeight), 19u);
    CHECK_EQ(r.get32(screen + sc_Font), attr);
    CHECK(r.read_str(r.get32(attr + ta_Name)) == "hasklig.font");
    CHECK_EQ(r.get16(attr + ta_YSize), 13u);
    CHECK_EQ(r.get32(r.intuition.screen_draw_info(screen) + dri_Font), hasklig13);
    CHECK_EQ(screen_pixel(r, screen, 400, 19), static_cast<u32>(chrome::kMenuLabelPen));
    CHECK_EQ(r.get16(early + wd_TopEdge), 19u);
    CHECK_EQ(r.get8(early + wd_BorderTop), 15u);
    CHECK_EQ(r.get32(early + wd_IFont), topaz);

    put_new_window(r, kNewWindow, 320, 60, 200, 100, WFLG_WBENCHWINDOW, 0, screen,
                   CUSTOMSCREEN);
    const u32 drawer = open_win(r, kNewWindow);
    CHECK(drawer != 0);
    CHECK_EQ(r.get8(drawer + wd_BorderTop), 20u);
    CHECK_EQ(r.get32(drawer + wd_IFont), hasklig13);
    CHECK_EQ(r.get32(r.get32(drawer + wd_RPort) + rp_Font), topaz);

    put_font_prefs(r, kIPrefs, "hasklig.font", 11, 1);
    set_iprefs(r, kIPrefs, size, 2);
    CHECK_EQ(r.get8(screen + sc_BarHeight), 19u);
    r.intuition.close_window(drawer);
    r.intuition.close_window(early);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::OpenWorkBench), screen);
    CHECK_EQ(r.get8(screen + sc_BarHeight), 17u);
    CHECK_EQ(r.intuition.font_of_screen(screen), hasklig11);
    CHECK_EQ(r.get16(hasklig13 + tf_Accessors), 0u);
    CHECK_EQ(screen_pixel(r, screen, 400, 17), static_cast<u32>(chrome::kMenuLabelPen));
    CHECK(screen_pixel(r, screen, 400, 19) != static_cast<u32>(chrome::kMenuLabelPen));
}

// The menu bar is as high as the screen's, the titles are drawn in the
// screen's font and the box of a title hangs below the higher bar.
void menu_bar_and_boxes_follow_the_screen_font() {
    GfxRig r;
    font_address(r, 13);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen =
        open_tags(r, kNewScreen, r.tags(kTagList, {{SA_Font, kBuffer}, {TAG_DONE, 0}}));
    CHECK(screen != 0);
    put_two_title_strip(r);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, kMenuIdcmp);
    set_strip(r, window, kMenuA);

    menu_press(r, 300, 50);
    CHECK_EQ(screen_pixel(r, screen, 300, 18), 2u);
    CHECK_EQ(screen_pixel(r, screen, 300, 19), 1u);
    // "File" stands on a baseline lower than topaz reaches.
    u32 inked = 0;
    for (i32 x = 12; x < 40; ++x) {
        inked += screen_pixel(r, screen, x, 12) == 1 ? 1 : 0;
    }
    CHECK(inked != 0);

    // The first item starts two rows into the box under the bar, so row
    // 35 is the second item's here and the third's under a topaz bar.
    menu_move(r, 60, 5);
    menu_move(r, 60, 35);
    menu_release(r, 60, 35);
    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MENUPICK);
    CHECK_EQ(r.get16(msg + im_Code), static_cast<u32>(1 | (1 << 5) | (31 << 11)));
    reply_msg(r, msg);
}

// A menu item's text is drawn in the styles its ITextFont asks for, its
// command key without them.
void menu_items_are_drawn_in_their_styles() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    r.str(kTitle, "HH");
    r.str(kTitle + 0x40, "topaz.font");
    const u32 attr = kBuffer;
    r.put32(attr, kTitle + 0x40);
    r.put16(attr + ta_YSize, 8);
    put_item(r, kItemA0, kFillA0, kTitle, 0, 0, 100, 12, ITEMTEXT | ITEMENABLED | COMMSEQ, 0, 0, 0,
             'H');
    r.put32(kFillA0 + 8, attr);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, kMenuIdcmp);
    set_strip(r, window, kMenuA);

    // The pixels of the open item's label and those of its command key.
    const auto drawn = [&](u32 style) {
        r.put8(attr + ta_Style, style);
        menu_press(r, 300, 50);
        menu_move(r, 20, 5);
        std::vector<u32> label;
        std::vector<u32> key;
        for (i32 y = 16; y < 30; ++y) {
            for (i32 x = 3; x < 100; ++x) {
                (x < 45 ? label : key).push_back(screen_pixel(r, screen, x, y));
            }
        }
        menu_release(r, 300, 50);
        reply_msg(r, window_message(r, window));
        return std::pair{label, key};
    };
    const auto plain = drawn(0);
    const auto ink = [](const std::vector<u32>& pixels) {
        std::map<u32, u32> pens;
        for (const u32 pen : pixels) {
            ++pens[pen];
        }
        u32 most = 0;
        for (const auto& [pen, count] : pens) {
            most = std::max(most, count);
        }
        return static_cast<u32>(pixels.size()) - most;
    };
    CHECK(ink(plain.first) != 0 && ink(plain.second) != 0);
    CHECK(drawn(0) == plain);
    for (const u32 style : {FSF_BOLD, FSF_ITALIC, FSF_UNDERLINED}) {
        const auto styled = drawn(style);
        CHECK(styled.first != plain.first);
        CHECK(styled.second == plain.second);
        if (style != FSF_ITALIC) {
            CHECK(ink(styled.first) > ink(plain.first));
        }
    }
}

void menu_right_press_opens_the_bar_and_the_second_item_picks() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, kMenuIdcmp);
    set_strip(r, window, kMenuA);

    const std::vector<u8> before = screen_planes(r, screen);
    const u32 under = screen_pixel(r, screen, 60, 40);
    menu_press(r, 30, 50);
    CHECK_EQ(window_message(r, window), 0u);
    CHECK_EQ(screen_pixel(r, screen, 300, 5), 2u);
    CHECK_EQ(screen_pixel(r, screen, 300, 14), 1u);
    CHECK(screen_planes(r, screen) != before);
    // No title opens until the pointer reaches one.
    CHECK_EQ(screen_pixel(r, screen, 60, 40), under);

    // The open title and the highlighted item are inverted: BARBLOCKPEN (2)
    // turns to BARDETAILPEN's (1) on two planes.
    menu_move(r, 60, 5);
    CHECK_EQ(screen_pixel(r, screen, 54, 5), 1u);
    CHECK_EQ(screen_pixel(r, screen, 100, 30), 2u);
    menu_move(r, 60, 30);
    CHECK_EQ(screen_pixel(r, screen, 100, 30), 1u);
    menu_release(r, 60, 30);

    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MENUPICK);
    CHECK_EQ(r.get16(msg + im_Code), static_cast<u32>(1 | (1 << 5) | (31 << 11)));
    CHECK_EQ(r.get32(msg + im_IDCMPWindow), window);
    reply_msg(r, msg);
    CHECK_EQ(window_message(r, window), 0u);
    CHECK(screen_planes(r, screen) == before);
}

// LendMenus gives the menu actions of one window the strip and the screen of
// another; without a second window its menu actions are its own again.
void a_window_lends_its_menu_actions_to_another() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    const u32 to = open_menu_window(r, 0, kMenuIdcmp);
    set_strip(r, to, kMenuA);
    const u32 from = open_menu_window(r, WFLG_ACTIVATE, kMenuIdcmp);

    const std::vector<u8> before = screen_planes(r, screen);
    menu_press(r, 30, 50);
    CHECK(screen_planes(r, screen) == before);
    menu_release(r, 30, 50);
    drain_port(r, to);
    drain_port(r, from);

    lend_menus(r, from, to);
    menu_press(r, 30, 50);
    CHECK_EQ(screen_pixel(r, screen, 300, 5), 2u);
    CHECK((r.get32(to + wd_Flags) & WFLG_MENUSTATE) != 0);
    CHECK((r.get32(from + wd_Flags) & WFLG_MENUSTATE) == 0);
    menu_move(r, 60, 5);
    menu_move(r, 60, 30);
    menu_release(r, 60, 30);

    const u32 msg = window_message(r, to);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MENUPICK);
    CHECK_EQ(r.get16(msg + im_Code), static_cast<u32>(1 | (1 << 5) | (31 << 11)));
    CHECK_EQ(r.get32(msg + im_IDCMPWindow), to);
    reply_msg(r, msg);
    CHECK_EQ(window_message(r, from), 0u);
    CHECK((r.get32(to + wd_Flags) & WFLG_MENUSTATE) == 0);
    CHECK(screen_planes(r, screen) == before);

    lend_menus(r, from, 0);
    menu_press(r, 30, 50);
    CHECK(screen_planes(r, screen) == before);
    menu_release(r, 30, 50);
    drain_port(r, to);
    drain_port(r, from);

    lend_menus(r, from, to);
    r.cpu().a[0] = to;
    r.call(Base::Intuition, intuition_lvo::CloseWindow);
    menu_press(r, 30, 50);
    CHECK(screen_planes(r, screen) == before);
    menu_release(r, 30, 50);
    drain_port(r, from);
}

// The menus a window lends open on the screen of the window that holds the
// strip, and the pointer stays with the screen the press began on.
void lent_menus_open_on_the_screen_of_their_window() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 first = open_new(r, kNewScreen);
    CHECK(first != 0);
    put_two_title_strip(r);
    put_new_window(r, kNewWindow, 20, 30, 120, 80, 0, 0, first, CUSTOMSCREEN);
    r.put32(kNewWindow + nw_IDCMPFlags, kMenuIdcmp);
    const u32 to = open_win(r, kNewWindow);
    CHECK(to != 0);
    set_strip(r, to, kMenuA);

    // Below the first, so both stay on the display and the press lands on
    // the second one while the menus open on the first.
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    r.put16(kNewScreen + ns_TopEdge, 100);
    const u32 second = open_new(r, kNewScreen);
    CHECK(second != 0);
    put_new_window(r, kNewWindow, 20, 10, 120, 80, WFLG_ACTIVATE, 0, second, CUSTOMSCREEN);
    r.put32(kNewWindow + nw_IDCMPFlags, kMenuIdcmp);
    const u32 from = open_win(r, kNewWindow);
    CHECK(from != 0);

    const std::vector<u8> first_before = screen_planes(r, first);
    const std::vector<u8> second_before = screen_planes(r, second);
    lend_menus(r, from, to);
    menu_press(r, 30, 150);
    CHECK(screen_planes(r, first) != first_before);
    CHECK(screen_planes(r, second) == second_before);
    menu_move(r, 60, 5);
    menu_move(r, 60, 30);
    menu_release(r, 60, 30);

    const u32 msg = window_message(r, to);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MENUPICK);
    CHECK_EQ(r.get32(msg + im_IDCMPWindow), to);
    reply_msg(r, msg);
    CHECK_EQ(window_message(r, from), 0u);
    CHECK(screen_planes(r, first) == first_before);
    CHECK(screen_planes(r, second) == second_before);
}

void menu_release_over_nothing_posts_menunull() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, kMenuIdcmp);
    set_strip(r, window, kMenuA);

    const std::vector<u8> before = screen_planes(r, screen);
    menu_press(r, 30, 50);
    CHECK_EQ(window_message(r, window), 0u);
    menu_release(r, 30, 50);

    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MENUPICK);
    CHECK_EQ(r.get16(msg + im_Code), static_cast<u32>(MENUNULL));
    reply_msg(r, msg);
    CHECK_EQ(window_message(r, window), 0u);
    CHECK(screen_planes(r, screen) == before);
}

void menu_disabled_item_posts_menunull() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    r.put16(kItemA1 + mi_Flags, ITEMTEXT | HIGHCOMP);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, IDCMP_MENUPICK);
    set_strip(r, window, kMenuA);

    menu_press(r, 30, 50);
    menu_move(r, 10, 5);
    menu_move(r, 10, 30);
    CHECK_EQ(screen_pixel(r, screen, 60, 30), 2u);
    menu_release(r, 10, 30);

    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MENUPICK);
    CHECK_EQ(r.get16(msg + im_Code), static_cast<u32>(MENUNULL));
    reply_msg(r, msg);
}

void menu_checkit_with_menutoggle_toggles_checked() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    const u16 flags = ITEMTEXT | ITEMENABLED | HIGHCOMP | CHECKIT | MENUTOGGLE;
    r.put16(kItemA0 + mi_Flags, flags);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, IDCMP_MENUPICK);
    set_strip(r, window, kMenuA);

    for (u32 pick = 0; pick < 2; ++pick) {
        menu_press(r, 10, 5);
        menu_move(r, 10, 21);
        menu_release(r, 10, 21);
        const u32 msg = window_message(r, window);
        CHECK(msg != 0);
        CHECK_EQ(r.get32(msg + im_Class), IDCMP_MENUPICK);
        CHECK_EQ(r.get16(msg + im_Code), static_cast<u32>(0xF800));
        reply_msg(r, msg);
        CHECK_EQ(r.get16(kItemA0 + mi_Flags),
                 static_cast<u32>(pick == 0 ? (flags | CHECKED) : flags));
        CHECK_EQ(r.get16(kItemA0 + mi_NextSelect), static_cast<u32>(MENUNULL));
    }
    CHECK_EQ(r.get16(kItemA0 + mi_Flags), static_cast<u32>(flags));
}

// Adds the gadget at the end of the window's list and draws it.
void add_and_refresh(GfxRig& r, u32 window, u32 gadget) {
    r.cpu().a[0] = window;
    r.cpu().a[1] = gadget;
    r.cpu().d[0] = 0xFFFF;
    r.cpu().d[1] = 1;
    r.cpu().a[2] = 0;
    CHECK(r.result(Base::Intuition, intuition_lvo::AddGList) != 0xFFFFFFFF);
    r.cpu().a[0] = gadget;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
}

void activate(GfxRig& r, u32 window, u32 gadget) {
    r.cpu().a[0] = gadget;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK(r.result(Base::Intuition, intuition_lvo::ActivateGadget) != 0);
    CHECK(r.intuition.gadget_has_keys());
}

// A strgclass gadget in the window, at its left and top, which ActivateGadget
// makes the one being edited. Its text box is pen 0 while it is not edited,
// pen 3 while it is.
u32 edited_strgclass_gadget(GfxRig& r, u32 window, i32 left, i32 top) {
    r.str(kBuffer, "strgclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList, {{GA_Left, static_cast<u32>(left)},
                                    {GA_Top, static_cast<u32>(top)},
                                    {GA_Width, 60},
                                    {GA_Height, 12},
                                    {STRINGA_Pens, 0x0001},
                                    {STRINGA_ActivePens, 0x0302},
                                    {TAG_DONE, 0}});
    const u32 gadget = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(gadget != 0);
    add_and_refresh(r, window, gadget);
    activate(r, window, gadget);
    return gadget;
}

// The right button pressed while a strgclass gadget is edited ends the
// editing and opens the menus.
void a_right_press_while_a_gadget_is_edited_opens_the_menus() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_two_title_strip(r);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, IDCMP_MENUPICK);
    set_strip(r, window, kMenuA);
    edited_strgclass_gadget(r, window, 10, 20);

    menu_press(r, 10, 5);
    CHECK(!r.intuition.gadget_has_keys());
    menu_move(r, 10, 21);
    menu_release(r, 10, 21);
    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MENUPICK);
    CHECK_EQ(r.get16(msg + im_Code), static_cast<u32>(0xF800));
    reply_msg(r, msg);
}

// A strgclass gadget that RemoveGList takes, or whose window closes, while
// it is edited is no longer edited: shown again, it is in its other pens.
void a_gadget_taken_away_while_edited_is_no_longer_edited() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 20, 30, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 gadget = edited_strgclass_gadget(r, window, 10, 20);
    CHECK_EQ(window_pixel(r, window, 60, 26), 3u);

    r.cpu().a[0] = window;
    r.cpu().a[1] = gadget;
    r.cpu().d[0] = 1;
    CHECK(r.result(Base::Intuition, intuition_lvo::RemoveGList) != 0xFFFFFFFF);
    CHECK(!r.intuition.gadget_has_keys());
    add_and_refresh(r, window, gadget);
    CHECK_EQ(window_pixel(r, window, 60, 26), 0u);

    activate(r, window, gadget);
    CHECK_EQ(window_pixel(r, window, 60, 26), 3u);
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    CHECK(!r.intuition.gadget_has_keys());
    const u32 next = open_win(r, kNewWindow);
    CHECK(next != 0);
    r.put32(gadget + gg_NextGadget, 0);
    add_and_refresh(r, next, gadget);
    CHECK_EQ(window_pixel(r, next, 60, 26), 0u);
}

// Another window made active, by ActivateWindow or as it opens, ends the
// editing of a gadget in the window active before: the keys go to the
// new one.
void another_active_window_ends_the_edited_gadget() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 20, 30, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 first = open_win(r, kNewWindow);
    put_new_window(r, kNewWindow, 300, 30, 200, 100, 0, 0, 0, 0);
    const u32 second = open_win(r, kNewWindow);
    CHECK(first != 0 && second != 0);
    const u32 gadget = edited_strgclass_gadget(r, first, 10, 20);
    r.cpu().a[0] = second;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ActivateWindow), ExitReason::Halt);
    CHECK(!r.intuition.gadget_has_keys());
    CHECK_EQ(window_pixel(r, first, 60, 26), 0u);

    activate(r, first, gadget);
    put_new_window(r, kNewWindow, 300, 200, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    CHECK(open_win(r, kNewWindow) != 0);
    CHECK(!r.intuition.gadget_has_keys());
}

void menu_mutual_exclude_clears_the_other_item() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    const u16 base = ITEMTEXT | ITEMENABLED | HIGHCOMP | CHECKIT;
    r.put16(kItemA0 + mi_Flags, base);
    r.put32(kItemA0 + mi_MutualExclude, 2);
    r.put16(kItemA1 + mi_Flags, base | CHECKED);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, IDCMP_MENUPICK);
    set_strip(r, window, kMenuA);

    menu_press(r, 30, 50);
    menu_move(r, 10, 5);
    menu_move(r, 10, 21);
    menu_release(r, 10, 21);

    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    reply_msg(r, msg);
    CHECK_EQ(r.get16(kItemA0 + mi_Flags), static_cast<u32>(base | CHECKED));
    CHECK_EQ(r.get16(kItemA1 + mi_Flags), static_cast<u32>(base));
}

void menu_subitem_pick_carries_the_subitem_number() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    put_item(r, kItemA0, kFillA0, kTextA0, 0, 0, 68, 9, ITEMTEXT | ITEMENABLED | HIGHCOMP,
             kItemA1, kSubItem0, 0, 0);
    put_item(r, kSubItem0, kFillSub0, kTextSub0, 0, 0, 40, 9, ITEMTEXT | ITEMENABLED, kSubItem1,
             0, 0, 0);
    put_item(r, kSubItem1, kFillSub1, kTextSub1, 0, 9, 40, 9, ITEMTEXT | ITEMENABLED, 0, 0, 0,
             0);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, IDCMP_MENUPICK);
    set_strip(r, window, kMenuA);

    menu_press(r, 30, 50);
    menu_move(r, 10, 5);
    menu_move(r, 10, 21);
    // Sideways through the paper and the shared border into the submenu.
    menu_move(r, 72, 21);
    menu_move(r, 90, 30);
    menu_release(r, 90, 30);

    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MENUPICK);
    CHECK_EQ(r.get16(msg + im_Code), static_cast<u32>(1 << 11));
    reply_msg(r, msg);
    CHECK_EQ(r.get16(kSubItem1 + mi_NextSelect), static_cast<u32>(MENUNULL));
}

void menu_moving_off_the_box_clears_the_item_but_keeps_the_title() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, IDCMP_MENUPICK);
    set_strip(r, window, kMenuA);

    menu_press(r, 10, 5);
    menu_move(r, 10, 21);
    CHECK_EQ(screen_pixel(r, screen, 60, 21), 1u);
    menu_move(r, 300, 200);
    CHECK_EQ(screen_pixel(r, screen, 60, 21), 2u);
    // Past the last title on the bar the open title stays open too.
    menu_move(r, 300, 5);
    CHECK_EQ(screen_pixel(r, screen, 60, 21), 2u);
    CHECK_EQ(screen_pixel(r, screen, 6, 5), 1u);
    menu_release(r, 300, 5);

    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    CHECK_EQ(r.get16(msg + im_Code), static_cast<u32>(MENUNULL));
    reply_msg(r, msg);
}

void menu_disabled_title_never_opens() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    r.put16(kMenuB + mu_Flags, 0);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, IDCMP_MENUPICK);
    set_strip(r, window, kMenuA);

    menu_press(r, 60, 5);
    CHECK_EQ(screen_pixel(r, screen, 54, 5), 2u);
    menu_move(r, 60, 21);
    menu_release(r, 60, 21);
    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    CHECK_EQ(r.get16(msg + im_Code), static_cast<u32>(MENUNULL));
    reply_msg(r, msg);
}

// On a screen of four colours a menu is drawn in the pens of the screen bar:
// BARBLOCKPEN paper in a frame of BARDETAILPEN, the highlighted item inverted,
// and nothing cast beside the box.
void classic_menu_boxes_are_framed_square_and_cast_no_shadow() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    fill_backdrop_rect(r, screen, 0, 15, 639, 399, 3);
    put_two_title_strip(r);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, IDCMP_MENUPICK);
    set_strip(r, window, kMenuA);
    const u32 beside = screen_pixel(r, screen, 79, 40);
    const u32 below = screen_pixel(r, screen, 60, 47);

    menu_press(r, 10, 5);
    menu_move(r, 10, 21);
    CHECK_EQ(screen_pixel(r, screen, 4, 30), 1u);
    CHECK_EQ(screen_pixel(r, screen, 5, 30), 2u);
    CHECK_EQ(screen_pixel(r, screen, 60, 21), 1u);
    CHECK_EQ(screen_pixel(r, screen, 79, 40), beside);
    CHECK_EQ(screen_pixel(r, screen, 60, 47), below);

    menu_release(r, 300, 200);
    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    reply_msg(r, msg);
}

void menu_on_a_chrome_screen_highlights_ghosts_and_restores() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    r.put16(kItemA1 + mi_Flags, ITEMTEXT | HIGHCOMP);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, IDCMP_MENUPICK);
    set_strip(r, window, kMenuA);
    const std::vector<u8> before = screen_planes(r, screen);
    const u32 shadowed = screen_pixel(r, screen, 79, 40);

    menu_press(r, 10, 5);
    menu_move(r, 10, 21);
    // The bar keeps the screen title bar's shading and label, and the
    // open title and the highlighted item get the active title bar's.
    CHECK_EQ(screen_pixel(r, screen, 300, 0), static_cast<u32>(chrome::kScreenBar0));
    CHECK_EQ(screen_pixel(r, screen, 300, 14), static_cast<u32>(chrome::kMenuLabelPen));
    const u32 title = screen_pixel(r, screen, 6, 7);
    CHECK(title >= chrome::kActiveBar0 && title <= chrome::kActiveBar7);
    const u32 lit = screen_pixel(r, screen, 9, 21);
    CHECK(lit >= chrome::kActiveBar0 && lit <= chrome::kActiveBar7);
    CHECK_EQ(screen_pixel(r, screen, 5, 30), static_cast<u32>(chrome::kMenuPaperPen));
    CHECK_EQ(screen_pixel(r, screen, 4, 30), static_cast<u32>(chrome::kFrameDark));
    // The disabled item's label is the ghost pen, never the label pen.
    u32 grey = 0;
    u32 dark = 0;
    for (i32 y = 26; y <= 34; ++y) {
        for (i32 x = 8; x <= 72; ++x) {
            const u32 pen = screen_pixel(r, screen, x, y);
            grey += pen == chrome::kMenuGhostPen ? 1 : 0;
            dark += pen == chrome::kMenuLabelPen ? 1 : 0;
        }
    }
    CHECK(grey > 0);
    CHECK_EQ(dark, 0u);
    // The box casts the window shadow.
    CHECK(screen_pixel(r, screen, 79, 40) != shadowed);

    menu_release(r, 300, 200);
    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    reply_msg(r, msg);
    CHECK(screen_planes(r, screen) == before);
}

// A menu on a 5, 6 or 7 plane screen has the modern look in the pens
// physical_pen gives the chrome there.
void menu_on_a_shallow_modern_screen_highlights_ghosts_and_restores() {
    for (const u32 depth : {5u, 6u, 7u}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        const auto pen = [depth](u32 logical) { return chrome_pen_on(logical, depth); };
        put_two_title_strip(r);
        r.put16(kItemA1 + mi_Flags, ITEMTEXT | HIGHCOMP);
        const u32 window = open_menu_window(r, WFLG_ACTIVATE, IDCMP_MENUPICK);
        set_strip(r, window, kMenuA);
        const std::vector<u8> before = screen_planes(r, screen);
        const u32 shadowed = screen_pixel(r, screen, 79, 40);

        menu_press(r, 10, 5);
        menu_move(r, 10, 21);
        CHECK_EQ(screen_pixel(r, screen, 300, 0), pen(chrome::kScreenBar0));
        CHECK_EQ(screen_pixel(r, screen, 300, 14), pen(chrome::kMenuLabelPen));
        const u32 title = screen_pixel(r, screen, 6, 7);
        CHECK(title >= pen(chrome::kActiveBar0) && title <= pen(chrome::kActiveBar7));
        const u32 lit = screen_pixel(r, screen, 9, 21);
        CHECK(lit >= pen(chrome::kActiveBar0) && lit <= pen(chrome::kActiveBar7));
        CHECK_EQ(screen_pixel(r, screen, 5, 30), pen(chrome::kMenuPaperPen));
        CHECK_EQ(screen_pixel(r, screen, 4, 30), pen(chrome::kFrameDark));
        // The disabled item's label is the ghost pen, never the label pen.
        u32 grey = 0;
        u32 dark = 0;
        for (i32 y = 26; y <= 34; ++y) {
            for (i32 x = 8; x <= 72; ++x) {
                const u32 at = screen_pixel(r, screen, x, y);
                grey += at == pen(chrome::kMenuGhostPen) ? 1 : 0;
                dark += at == pen(chrome::kMenuLabelPen) ? 1 : 0;
            }
        }
        CHECK(grey > 0);
        CHECK_EQ(dark, 0u);
        CHECK(screen_pixel(r, screen, 79, 40) != shadowed);

        menu_release(r, 300, 200);
        const u32 msg = window_message(r, window);
        CHECK(msg != 0);
        reply_msg(r, msg);
        CHECK(screen_planes(r, screen) == before);
    }
}

void menu_rmbtrap_window_still_gets_menudown_and_menuup() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    const u32 window =
        open_menu_window(r, WFLG_ACTIVATE | WFLG_RMBTRAP, IDCMP_MOUSEBUTTONS);
    set_strip(r, window, kMenuA);

    menu_press(r, 30, 50);
    menu_release(r, 30, 50);

    const u32 down = window_message(r, window);
    CHECK(down != 0);
    CHECK_EQ(r.get32(down + im_Class), IDCMP_MOUSEBUTTONS);
    CHECK_EQ(r.get16(down + im_Code), static_cast<u32>(MENUDOWN));
    reply_msg(r, down);
    const u32 up = window_message(r, window);
    CHECK(up != 0);
    CHECK_EQ(r.get16(up + im_Code), static_cast<u32>(MENUUP));
    reply_msg(r, up);
    CHECK_EQ(window_message(r, window), 0u);
}

void menu_mode_ends_without_a_pick_when_the_strip_or_window_goes() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, kMenuIdcmp);
    set_strip(r, window, kMenuA);
    const std::vector<u8> before = screen_planes(r, screen);

    menu_press(r, 30, 50);
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ClearMenuStrip), ExitReason::Halt);
    menu_release(r, 30, 50);
    const u32 up = window_message(r, window);
    CHECK(up != 0);
    CHECK_EQ(r.get16(up + im_Code), static_cast<u32>(MENUUP));
    reply_msg(r, up);
    CHECK_EQ(window_message(r, window), 0u);
    CHECK(screen_planes(r, screen) == before);

    set_strip(r, window, kMenuA);
    menu_press(r, 30, 50);
    CHECK_EQ(window_message(r, window), 0u);
    r.intuition.close_window(window);
    CHECK(!r.intuition.window_open(window));
}

// Raw key codes of the USA keymap, and qualifier bits.
constexpr u16 kQualLCommand = 0x0040;
constexpr u16 kQualRCommand = 0x0080;
constexpr u16 kKeyQ = 0x10;
constexpr u16 kKeyW = 0x11;
constexpr u16 kKeyO = 0x18;
constexpr u16 kKeyS = 0x21;
constexpr u16 kKeyZ = 0x31;
constexpr u16 kKeyC = 0x33;
constexpr u16 kQualRepeat = 0x0200;

constexpr u16 menu_number(u32 menu, u32 item, u32 sub = 31) {
    return static_cast<u16>(menu | (item << 5) | (sub << 11));
}

// The two title strip with command keys: Open O, Save S, Quit Q, Paste w and
// Copy C.
void put_command_strip(GfxRig& r) {
    put_two_title_strip(r);
    const std::pair<u32, u8> commands[] = {
        {kItemA0, 'O'}, {kItemA1, 'S'}, {kItemA2, 'Q'}, {kItemB0, 'w'}, {kItemB1, 'C'}};
    for (const auto& [item, command] : commands) {
        r.put16(item + mi_Flags, r.get16(item + mi_Flags) | COMMSEQ);
        r.put8(item + mi_Command, command);
    }
}

// A screen with an active window that has the command key strip.
struct CommandRig {
    GfxRig r;
    KeymapLibrary keymaps;
    u32 window = 0;

    explicit CommandRig(u32 idcmp = IDCMP_MENUPICK | IDCMP_RAWKEY, u32 flags = 0) {
        CHECK(keymaps.init(r.machine, r.exec));
        r.intuition.set_keymap_library(&keymaps);
        put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
        CHECK(open_new(r, kNewScreen) != 0);
        put_command_strip(r);
        window = open_menu_window(r, WFLG_ACTIVATE | flags, idcmp);
        set_strip(r, window, kMenuA);
    }

    void key(u16 code, u16 qualifier = kQualRCommand) { r.intuition.raw_key(code, qualifier); }

    // The next message's class and code, 0 and 0 when there is none.
    std::pair<u32, u32> next() {
        const u32 msg = window_message(r, window);
        if (msg == 0) {
            return {0, 0};
        }
        const std::pair<u32, u32> got{r.get32(msg + im_Class), r.get16(msg + im_Code)};
        reply_msg(r, msg);
        return got;
    }

    bool none() { return next() == std::pair<u32, u32>{0, 0}; }
    bool picked(u16 code) { return next() == std::pair<u32, u32>{IDCMP_MENUPICK, code}; }
    bool raw(u32 code) { return next() == std::pair<u32, u32>{IDCMP_RAWKEY, code}; }
};

void a_command_key_picks_its_item_and_the_key_goes_nowhere_else() {
    CommandRig c;
    CHECK(c.r.intuition.is_command_key(kKeyS, kQualRCommand));
    c.r.put16(kItemA1 + mi_NextSelect, 0x1234);
    c.key(kKeyS);
    CHECK(c.picked(menu_number(0, 1)));
    CHECK(c.none());
    CHECK_EQ(c.r.get16(kItemA1 + mi_NextSelect), static_cast<u32>(MENUNULL));
    // Its release is Intuition's as well.
    CHECK(c.r.intuition.is_command_key(kKeyS | kKeyUp, kQualRCommand));
    c.key(kKeyS | kKeyUp);
    CHECK(c.none());

    // Command keys know no case.
    c.key(kKeyC, kQualRCommand);
    CHECK(c.picked(menu_number(1, 1)));
    c.key(kKeyW, kQualRCommand | kQualLShift);
    CHECK(c.picked(menu_number(1, 0)));
    CHECK(c.none());
}

void a_command_key_needs_the_right_amiga_key_and_an_item() {
    CommandRig c;
    CHECK(!c.r.intuition.is_command_key(kKeyS, 0));
    CHECK(!c.r.intuition.is_command_key(kKeyS, kQualLCommand));
    CHECK(!c.r.intuition.is_command_key(kKeyZ, kQualRCommand));
    c.key(kKeyS, 0);
    CHECK(c.raw(kKeyS));
    c.key(kKeyS, kQualLCommand);
    CHECK(c.raw(kKeyS));
    c.key(kKeyZ);
    CHECK(c.raw(kKeyZ));
    c.key(kKeyZ | kKeyUp);
    CHECK(c.raw(kKeyZ | kKeyUp));
    CHECK(c.none());
    // An item that names a key without asking for it has none.
    c.r.put16(kItemA1 + mi_Flags, ITEMTEXT | ITEMENABLED | HIGHCOMP);
    c.key(kKeyS);
    CHECK(c.raw(kKeyS));
}

void a_command_key_does_not_repeat() {
    CommandRig c;
    c.key(kKeyS);
    CHECK(c.picked(menu_number(0, 1)));
    c.key(kKeyS, kQualRCommand | kQualRepeat);
    c.key(kKeyS, kQualRCommand | kQualRepeat);
    CHECK(c.none());
}

void a_command_key_is_no_vanilla_key() {
    CommandRig c(IDCMP_MENUPICK | IDCMP_VANILLAKEY);
    c.key(kKeyS);
    CHECK(c.picked(menu_number(0, 1)));
    CHECK(c.none());
}

void command_keys_pass_over_disabled_items_and_menus() {
    CommandRig c;
    c.r.put16(kItemA1 + mi_Flags, ITEMTEXT | HIGHCOMP | COMMSEQ);
    CHECK(!c.r.intuition.is_command_key(kKeyS, kQualRCommand));
    c.key(kKeyS);
    CHECK(c.raw(kKeyS));
    CHECK(c.none());

    c.r.put16(kMenuB + mu_Flags, 0);
    c.key(kKeyC);
    CHECK(c.raw(kKeyC));
    CHECK(c.none());
    c.r.put16(kMenuB + mu_Flags, MENUENABLED);
    c.key(kKeyC);
    CHECK(c.picked(menu_number(1, 1)));
}

void a_command_key_picks_a_subitem() {
    CommandRig c;
    const u16 flags = ITEMTEXT | ITEMENABLED | HIGHCOMP | COMMSEQ;
    put_item(c.r, kItemA0, kFillA0, kTextA0, 0, 0, 68, 9, flags, kItemA1, kSubItem0, 0, 'O');
    put_item(c.r, kSubItem0, kFillSub0, kTextSub0, 0, 0, 40, 9, flags, kSubItem1, 0, 0, 'Z');
    put_item(c.r, kSubItem1, kFillSub1, kTextSub1, 0, 9, 40, 9, flags, 0, 0, 0, 'W');
    c.key(kKeyZ);
    CHECK(c.picked(menu_number(0, 0, 0)));
    // The first item in the strip's order that has the key.
    c.key(kKeyW);
    CHECK(c.picked(menu_number(0, 0, 1)));
    CHECK_EQ(c.r.get16(kSubItem1 + mi_NextSelect), static_cast<u32>(MENUNULL));
    // An item that opens subitems is not picked itself.
    c.key(kKeyO);
    CHECK(c.raw(kKeyO));
    // A disabled item takes its subitems with it.
    c.r.put16(kItemA0 + mi_Flags, ITEMTEXT | HIGHCOMP);
    c.key(kKeyZ);
    CHECK(c.raw(kKeyZ));
    CHECK(c.none());
}

void a_command_key_honours_checkit_toggle_and_mutual_exclude() {
    CommandRig c;
    const u16 toggle = ITEMTEXT | ITEMENABLED | HIGHCOMP | COMMSEQ | CHECKIT | MENUTOGGLE;
    c.r.put16(kItemA0 + mi_Flags, toggle);
    c.key(kKeyO);
    CHECK(c.picked(menu_number(0, 0)));
    CHECK_EQ(c.r.get16(kItemA0 + mi_Flags), static_cast<u32>(toggle | CHECKED));
    c.key(kKeyO | kKeyUp);
    c.key(kKeyO);
    CHECK(c.picked(menu_number(0, 0)));
    CHECK_EQ(c.r.get16(kItemA0 + mi_Flags), static_cast<u32>(toggle));

    const u16 one_of = ITEMTEXT | ITEMENABLED | HIGHCOMP | COMMSEQ | CHECKIT;
    c.r.put16(kItemA1 + mi_Flags, one_of);
    c.r.put32(kItemA1 + mi_MutualExclude, 4);
    c.r.put16(kItemA2 + mi_Flags, one_of | CHECKED);
    c.r.put32(kItemA2 + mi_MutualExclude, 2);
    c.key(kKeyS);
    CHECK(c.picked(menu_number(0, 1)));
    CHECK_EQ(c.r.get16(kItemA1 + mi_Flags), static_cast<u32>(one_of | CHECKED));
    CHECK_EQ(c.r.get16(kItemA2 + mi_Flags), static_cast<u32>(one_of));
    c.key(kKeyQ);
    CHECK(c.picked(menu_number(0, 2)));
    CHECK_EQ(c.r.get16(kItemA1 + mi_Flags), static_cast<u32>(one_of));
    CHECK_EQ(c.r.get16(kItemA2 + mi_Flags), static_cast<u32>(one_of | CHECKED));
}

void rmbtrap_and_a_cleared_strip_leave_command_keys_to_the_window() {
    CommandRig trapped(IDCMP_MENUPICK | IDCMP_RAWKEY, WFLG_RMBTRAP);
    CHECK(!trapped.r.intuition.is_command_key(kKeyS, kQualRCommand));
    trapped.key(kKeyS);
    CHECK(trapped.raw(kKeyS));
    CHECK(trapped.none());

    CommandRig c;
    c.r.cpu().a[0] = c.window;
    CHECK_EQ(c.r.call(Base::Intuition, intuition_lvo::ClearMenuStrip), ExitReason::Halt);
    c.key(kKeyS);
    CHECK(c.raw(kKeyS));
}

// WFLG_MENUSTATE says that the window's menus are in use, and a key pressed
// meanwhile picks nothing.
void the_window_is_in_menu_state_while_its_menus_are_open() {
    CommandRig c;
    CHECK_EQ(c.r.get32(c.window + wd_Flags) & WFLG_MENUSTATE, 0u);
    menu_press(c.r, 30, 50);
    CHECK_EQ(c.r.get32(c.window + wd_Flags) & WFLG_MENUSTATE, WFLG_MENUSTATE);
    CHECK(!c.r.intuition.is_command_key(kKeyS, kQualRCommand));
    c.key(kKeyS);
    CHECK(c.raw(kKeyS));
    menu_release(c.r, 30, 50);
    CHECK_EQ(c.r.get32(c.window + wd_Flags) & WFLG_MENUSTATE, 0u);
    CHECK(c.picked(MENUNULL));
}

// The menu bar and an open menu's box are drawn over a drag box and the
// dragged images, which show again when menu mode ends.
void a_menu_opens_over_the_drag_box_and_images() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_two_title_strip(r);
    const u32 window = open_menu_window(r, WFLG_ACTIVATE, kMenuIdcmp);
    set_strip(r, window, kMenuA);
    const u32 solid = put_image(r, kData + 0x1100, 0, 0, 6, 4, 0, 0, 0, 3);

    r.intuition.set_drag_box(screen, Rect{0, 0, 639, 60});
    r.intuition.set_drag_images(screen, {{solid, 300, 3}});
    CHECK_EQ(screen_pixel(r, screen, 296, 0), 1u);
    CHECK_EQ(screen_pixel(r, screen, 302, 5), 3u);
    const std::vector<u8> dragged = screen_planes(r, screen);

    menu_press(r, 30, 50);
    CHECK_EQ(screen_pixel(r, screen, 296, 0), 2u);
    CHECK_EQ(screen_pixel(r, screen, 302, 5), 2u);
    // Below the bar the box still shows.
    CHECK_EQ(screen_pixel(r, screen, 0, 40), 1u);

    menu_release(r, 300, 200);
    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    reply_msg(r, msg);
    CHECK(screen_planes(r, screen) == dragged);
}

void open_window_logs_the_title() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.str(kWinTitle, "Clock");
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, kWinTitle, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK(logged("intuition: window Clock opened"));
}

void draw_image_reads_plane_pick_and_plane_on_off() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 100, 50, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 rp = screen + sc_RastPort;

    const u32 data = kData + 0x1800;
    r.put8(data, 0xA0);
    r.put8(data + 2, 0xC0);  // plane 1: rows are whole words
    const u32 two_planes = put_image(r, kData + 0x1000, 0, 0, 4, 1, 2, data, 3, 0);
    draw_image_at(r, rp, two_planes, 10, 10);
    CHECK_EQ(screen_pixel(r, screen, 10, 10), 3u);
    CHECK_EQ(screen_pixel(r, screen, 11, 10), 2u);
    CHECK_EQ(screen_pixel(r, screen, 12, 10), 1u);
    CHECK_EQ(screen_pixel(r, screen, 13, 10), 0u);

    r.put8(data, 0xA0);
    const u32 one_plane = put_image(r, kData + 0x1040, 0, 0, 4, 1, 1, data, 1, 2);
    draw_image_at(r, rp, one_plane, 10, 20);
    CHECK_EQ(screen_pixel(r, screen, 10, 20), 3u);
    CHECK_EQ(screen_pixel(r, screen, 11, 20), 2u);
    CHECK_EQ(screen_pixel(r, screen, 12, 20), 3u);
    CHECK_EQ(screen_pixel(r, screen, 13, 20), 2u);

    const u32 solid = put_image(r, kData + 0x1080, 0, 0, 3, 2, 0, 0, 0, 2);
    draw_image_at(r, rp, solid, 20, 10);
    for (i32 y = 10; y < 12; ++y) {
        for (i32 x = 20; x < 23; ++x) {
            CHECK_EQ(screen_pixel(r, screen, x, y), 2u);
        }
    }
}

void erase_image_clears_the_image_box() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 100, 50, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 rp = screen + sc_RastPort;
    // The pens of the RastPort are not what erasing draws with.
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 2;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetBPen), ExitReason::Halt);

    const u32 solid = put_image(r, kData + 0x1080, 0, 0, 12, 6, 0, 0, 0, 3);
    draw_image_at(r, rp, solid, 2, 2);
    CHECK_EQ(screen_pixel(r, screen, 5, 5), 3u);

    const u32 data = kData + 0x1800;
    r.put8(data, 0xFF);
    const u32 image = put_image(r, kData + 0x1000, 1, 2, 4, 2, 1, data, 1, 0);
    erase_image_at(r, rp, image, 4, 3);
    for (i32 y = 5; y < 7; ++y) {
        for (i32 x = 5; x < 9; ++x) {
            CHECK_EQ(screen_pixel(r, screen, x, y), 0u);
        }
    }
    CHECK_EQ(screen_pixel(r, screen, 9, 5), 3u);
    CHECK_EQ(screen_pixel(r, screen, 4, 5), 3u);
    CHECK_EQ(screen_pixel(r, screen, 5, 4), 3u);
    CHECK_EQ(screen_pixel(r, screen, 5, 7), 3u);
}

// PointInImage asks the box of the image alone: the images chained after it
// are not looked at, and a BOOPSI image answers for itself.
void point_in_image_tests_the_box_of_the_image() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 100, 50, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);

    const u32 next = put_image(r, kData + 0x1400, 100, 100, 10, 10, 1, 0, 0, 0);
    const u32 image = put_image(r, kData + 0x1000, 3, 2, 10, 5, 1, 0, 1, 0, next);

    const auto hit = [&r](u32 at, i32 x, i32 y) {
        r.cpu().a[0] = at;
        r.cpu().d[0] = (static_cast<u32>(static_cast<i16>(x)) << 16) |
                       static_cast<u32>(static_cast<i16>(y));
        return r.result(Base::Intuition, intuition_lvo::PointInImage);
    };

    CHECK_EQ(hit(image, 3, 2), 1u);
    CHECK_EQ(hit(image, 12, 6), 1u);
    CHECK_EQ(hit(image, 13, 6), 0u);
    CHECK_EQ(hit(image, 12, 7), 0u);
    CHECK_EQ(hit(image, 2, 2), 0u);
    // The chained image at 100,100 is not part of this one's box.
    CHECK_EQ(hit(image, 105, 105), 0u);
    CHECK_EQ(hit(0, 3, 2), 1u);

    // A BOOPSI image is asked with IM_HITTEST, from its own top left corner.
    r.str(kTitle, "imageclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kTitle;
    r.cpu().a[2] = r.tags(kTagList, {{IA_Left, 3}, {IA_Top, 2}, {IA_Width, 10},
                                     {IA_Height, 5}, {TAG_DONE, 0}});
    const u32 custom = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(custom != 0);
    CHECK_EQ(hit(custom, 3, 2), 1u);
    CHECK_EQ(hit(custom, 12, 6), 1u);
    CHECK_EQ(hit(custom, 13, 6), 0u);
    CHECK_EQ(hit(custom, 2, 2), 0u);
}

void draw_image_takes_word_offsets_and_follows_the_chain() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 100, 50, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 rp = screen + sc_RastPort;

    // Two images in a chain, each at its own LeftEdge and TopEdge.
    const u32 second = put_image(r, kData + 0x1040, 6, 3, 2, 1, 0, 0, 0, 2);
    const u32 first = put_image(r, kData + 0x1000, 1, 1, 2, 1, 0, 0, 0, 1, second);
    // What a caller leaves in the high halves of D0 and D1 does not count.
    r.cpu().a[0] = rp;
    r.cpu().a[1] = first;
    r.cpu().d[0] = 0xABCD0000u | 10;
    r.cpu().d[1] = 0x7FFF0000u | 20;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DrawImage), ExitReason::Halt);
    CHECK_EQ(screen_pixel(r, screen, 10, 21), 0u);
    CHECK_EQ(screen_pixel(r, screen, 11, 21), 1u);
    CHECK_EQ(screen_pixel(r, screen, 12, 21), 1u);
    CHECK_EQ(screen_pixel(r, screen, 13, 21), 0u);
    CHECK_EQ(screen_pixel(r, screen, 16, 23), 2u);
    CHECK_EQ(screen_pixel(r, screen, 17, 23), 2u);
    CHECK_EQ(screen_pixel(r, screen, 18, 23), 0u);

    // A negative WORD offset moves the image left and up.
    r.cpu().a[0] = rp;
    r.cpu().a[1] = second;
    r.cpu().d[0] = 0x0000FFFCu;  // -4
    r.cpu().d[1] = 0x0001FFFEu;  // -2
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DrawImage), ExitReason::Halt);
    CHECK_EQ(screen_pixel(r, screen, 2, 1), 2u);
    CHECK_EQ(screen_pixel(r, screen, 3, 1), 2u);
    // Beside the image the screen bar shows, BARBLOCKPEN (2).
    CHECK_EQ(screen_pixel(r, screen, 4, 1), 2u);

    r.cpu().a[0] = rp;
    r.cpu().a[1] = first;
    r.cpu().d[0] = 0x12340000u | 10;
    r.cpu().d[1] = 0xFFFF0000u | 20;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::EraseImage), ExitReason::Halt);
    CHECK_EQ(screen_pixel(r, screen, 11, 21), 0u);
    CHECK_EQ(screen_pixel(r, screen, 12, 21), 0u);
    CHECK_EQ(screen_pixel(r, screen, 16, 23), 0u);
    CHECK_EQ(screen_pixel(r, screen, 17, 23), 0u);
}

void draw_image_leaves_out_what_it_cannot_draw() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 100, 50, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 rp = screen + sc_RastPort;
    const u32 data = kData + 0x1800;
    for (u32 i = 0; i < 8; ++i) {
        r.put8(data + i, 0xFF);
    }
    // A chain that loops, images of no size and of too many planes: the
    // call returns and only the drawable image shows.
    const u32 empty = put_image(r, kData + 0x1000, 0, 0, 0, 4, 1, data, 1, 0);
    const u32 negative = put_image(r, kData + 0x1040, 0, 0, 0xFFF0, 4, 1, data, 1, 0);
    const u32 deep = put_image(r, kData + 0x1080, 0, 0, 4, 1, 9, data, 1, 0);
    const u32 good = put_image(r, kData + 0x10C0, 20, 0, 4, 1, 1, data, 1, 0);
    r.put32(empty + img_NextImage, negative);
    r.put32(negative + img_NextImage, deep);
    r.put32(deep + img_NextImage, good);
    r.put32(good + img_NextImage, empty);
    // What the images leave out shows the screen bar, BARBLOCKPEN (2).
    draw_image_at(r, rp, empty, 10, 10);
    for (i32 x = 8; x < 20; ++x) {
        CHECK_EQ(screen_pixel(r, screen, x, 10), 2u);
    }
    for (i32 x = 30; x < 34; ++x) {
        CHECK_EQ(screen_pixel(r, screen, x, 10), 1u);
    }
    CHECK_EQ(screen_pixel(r, screen, 34, 10), 2u);

    // PlanePick asks for a second plane the image's Depth does not have:
    // that bit of the pen stays clear.
    const u32 shallow = put_image(r, kData + 0x1100, 0, 0, 4, 1, 1, data, 3, 0);
    draw_image_at(r, rp, shallow, 40, 10);
    CHECK_EQ(screen_pixel(r, screen, 40, 10), 1u);

    // An image wholly outside the bitmap draws nothing.
    draw_image_at(r, rp, good, 200, 10);
    draw_image_at(r, rp, good, 10, 200);
    draw_image_at(r, rp, good, -100, -100);
    CHECK_EQ(screen_pixel(r, screen, 99, 10), 2u);
    draw_image_at(r, 0, good, 10, 10);
    draw_image_at(r, rp, 0, 10, 10);
}

void draw_image_clips_at_the_window_edge() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 200, 100, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 20, 20, 40, 30, WFLG_BORDERLESS | WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);

    const u32 data = kData + 0x1800;
    for (u32 i = 0; i < 3; ++i) {
        r.put8(data + i, 0xFF);
    }
    const u32 image = put_image(r, kData + 0x1000, 0, 0, 8, 2, 1, data, 1, 0);
    draw_image_at(r, rp, image, 36, 10);
    for (i32 x = 36; x < 40; ++x) {
        CHECK_EQ(window_pixel(r, window, x, 10), 1u);
    }
    CHECK_EQ(window_pixel(r, window, 35, 10), 0u);
    CHECK_EQ(screen_pixel(r, screen, 60, 30), 0u);

    // Two columns left of the window: the image's second row lands on
    // row 5, its last six columns inside, and nothing beyond its width.
    CHECK_EQ(window_pixel(r, window, 6, 5), 0u);
    draw_image_at(r, rp, image, -2, 4);
    CHECK_EQ(window_pixel(r, window, 2, 5), 1u);
    CHECK_EQ(window_pixel(r, window, 5, 5), 1u);
    CHECK_EQ(window_pixel(r, window, 6, 5), 0u);
}

void draw_image_complemented_inverts_the_pens_in_the_image_planes() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 100, 50, 3, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 rp = screen + sc_RastPort;

    // A four-pixel image of two planes in pens 0, 1, 2 and 3, on a cleared
    // row and on a row of pen 5: what lay under the image makes no
    // difference, and on eight colours it keeps to its own four pens,
    // 0 and 3 swapped and 1 and 2, as on a screen of two planes.
    r.graphics.set_pens(rp, 0, 0, JAM1);
    r.graphics.rect_fill(rp, 10, 10, 13, 10);
    r.graphics.set_pens(rp, 5, 0, JAM1);
    r.graphics.rect_fill(rp, 10, 12, 13, 12);
    const u32 data = kData + 0x1800;
    r.put16(data, 0x5000);      // plane 0: 0101
    r.put16(data + 2, 0x3000);  // plane 1: 0011
    const u32 image = put_image(r, kData + 0x1000, 0, 0, 4, 1, 2, data, 3, 0);
    for (i32 y : {10, 12}) {
        r.intuition.draw_image_complemented(rp, image, 10, y);
        CHECK_EQ(screen_pixel(r, screen, 10, y), 3u);
        CHECK_EQ(screen_pixel(r, screen, 11, y), 2u);
        CHECK_EQ(screen_pixel(r, screen, 12, y), 1u);
        CHECK_EQ(screen_pixel(r, screen, 13, y), 0u);
    }

    // The same image drawn plainly writes its own pens.
    r.intuition.draw_image(rp, image, 10, 10);
    for (u32 x = 0; x < 4; ++x) {
        CHECK_EQ(screen_pixel(r, screen, 10 + static_cast<i32>(x), 10), x);
    }

    // An image of one plane is complemented in the first two, as on a
    // screen of four colours.
    r.put8(data + 0x40, 0xA0);
    const u32 flat = put_image(r, kData + 0x1080, 0, 0, 4, 1, 1, data + 0x40, 1, 0);
    r.intuition.draw_image_complemented(rp, flat, 10, 14);
    CHECK_EQ(screen_pixel(r, screen, 10, 14), 2u);
    CHECK_EQ(screen_pixel(r, screen, 11, 14), 3u);

    // An image without data is its PlaneOnOff pen, complemented in the two
    // low planes.
    const u32 solid = put_image(r, kData + 0x1100, 0, 0, 4, 1, 0, 0, 0, 1);
    r.intuition.draw_image_complemented(rp, solid, 20, 10);
    CHECK_EQ(screen_pixel(r, screen, 20, 10), 2u);
    CHECK_EQ(screen_pixel(r, screen, 23, 10), 2u);
}

}

namespace {

void put_easy(GfxRig& r, u32 at, u32 flags, u32 title, u32 text, u32 gadgets) {
    r.put32(at + es_StructSize, EasyStruct_SIZEOF);
    r.put32(at + es_Flags, flags);
    r.put32(at + es_Title, title);
    r.put32(at + es_TextFormat, text);
    r.put32(at + es_GadgetFormat, gadgets);
}

u32 build_requester(GfxRig& r, u32 window, u32 easy, u32 idcmp, u32 args) {
    r.cpu().a[0] = window;
    r.cpu().a[1] = easy;
    r.cpu().d[0] = idcmp;
    r.cpu().a[3] = args;
    return r.result(Base::Intuition, intuition_lvo::BuildEasyRequestArgs);
}

i32 handle_requester(GfxRig& r, u32 window, u32 idcmp_ptr, bool wait) {
    r.cpu().a[0] = window;
    r.cpu().a[1] = idcmp_ptr;
    r.cpu().d[0] = wait ? 1 : 0;
    return static_cast<i32>(r.result(Base::Intuition, intuition_lvo::SysReqHandler));
}

void free_requester(GfxRig& r, u32 window) {
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::FreeSysRequest), ExitReason::Halt);
}

i32 easy_request(GfxRig& r, u32 window, u32 easy, u32 idcmp_ptr, u32 args) {
    r.cpu().a[0] = window;
    r.cpu().a[1] = easy;
    r.cpu().a[2] = idcmp_ptr;
    r.cpu().a[3] = args;
    return static_cast<i32>(r.result(Base::Intuition, intuition_lvo::EasyRequestArgs));
}

void click_requester_button(GfxRig& r, u32 window, u32 index) {
    const Rect box = IntuitionTest::button(r.intuition, window, index);
    CHECK(box.x1 >= box.x0 && box.y1 >= box.y0);
    const i32 left = static_cast<i16>(r.get16(window + wd_LeftEdge));
    const i32 top = static_cast<i16>(r.get16(window + wd_TopEdge));
    const i32 x = left + (box.x0 + box.x1) / 2;
    const i32 y = top + (box.y0 + box.y1) / 2;
    press(r, x, y);
    release(r, x, y);
}

std::vector<u32> requester_button_pixels(GfxRig& r, u32 window, u32 index) {
    const Rect box = IntuitionTest::button(r.intuition, window, index);
    std::vector<u32> pixels;
    for (i32 y = box.y0; y <= box.y1; ++y) {
        for (i32 x = box.x0; x <= box.x1; ++x) {
            pixels.push_back(window_pixel(r, window, x, y));
        }
    }
    return pixels;
}

u32 open_requester_screen(GfxRig& r) {
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    return screen;
}

void requester_builds_on_the_default_screen_with_its_title_and_buttons() {
    GfxRig r;
    const u32 screen = open_requester_screen(r);
    r.str(kEasyTitle, "Q");
    r.str(kEasyText, "first line\nsecond line");
    r.str(kEasyGadgets, "Yes|Maybe|No");
    put_easy(r, kEasy, 0, kEasyTitle, kEasyText, kEasyGadgets);
    const u32 window = build_requester(r, 0, kEasy, 0, 0);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_WScreen), screen);
    CHECK(r.read_str(r.get32(window + wd_Title)) == "Q");
    CHECK(r.get32(window + wd_Title) != kEasyTitle);
    CHECK_EQ(IntuitionTest::button_count(r.intuition, window), 3u);
    CHECK(IntuitionTest::label(r.intuition, window, 0) == "Yes");
    CHECK(IntuitionTest::label(r.intuition, window, 1) == "Maybe");
    CHECK(IntuitionTest::label(r.intuition, window, 2) == "No");
    CHECK_EQ(r.get32(window + wd_Flags),
             static_cast<u32>(WFLG_DRAGBAR | WFLG_DEPTHGADGET | WFLG_ACTIVATE | WFLG_RMBTRAP |
                              WFLG_WINDOWACTIVE | WFLG_VISITOR));
    CHECK_EQ(r.get32(window + wd_IDCMPFlags), static_cast<u32>(IDCMP_MOUSEBUTTONS));
    const i32 left = static_cast<i16>(r.get16(window + wd_LeftEdge));
    const i32 top = static_cast<i16>(r.get16(window + wd_TopEdge));
    const i32 width = static_cast<i32>(r.get16(window + wd_Width));
    const i32 height = static_cast<i32>(r.get16(window + wd_Height));
    CHECK_EQ(left, (640 - width) / 2);
    CHECK_EQ(top, (400 - height) / 2);
    CHECK(logged("intuition: requester Q opened"));

    free_requester(r, window);
    CHECK(!r.intuition.window_open(window));
    CHECK_EQ(IntuitionTest::button_count(r.intuition, window), 0u);
    CHECK_EQ(r.get32(screen + sc_FirstWindow), 0u);
}

// A requester's text and labels are in the font of its screen's titles,
// and its boxes sized by it: topaz 8 with cells of 8, then hasklig 13
// with cells of 7.
void requester_is_laid_out_in_the_font_of_its_screen() {
    GfxRig r;
    const u32 screen = open_requester_screen(r);
    r.str(kEasyTitle, "Q");
    r.str(kEasyText, "first line\nsecond line");
    r.str(kEasyGadgets, "Yes|Maybe|No");
    put_easy(r, kEasy, 0, kEasyTitle, kEasyText, kEasyGadgets);
    // Three buttons as wide as "Maybe" and its padding with two gaps, the
    // margins and the borders; two lines, a gap and a button high.
    const u32 plain = build_requester(r, 0, kEasy, 0, 0);
    CHECK(plain != 0);
    CHECK_EQ(r.get16(plain + wd_Width), 3u * (5 * 8 + 12) + 2 * 8 + 2 * 8 + 4);
    CHECK_EQ(r.get16(plain + wd_Height), (2u * 8 + 16) + 8 + (8 + 6) + 2 * 8 + 15 + 2);
    free_requester(r, plain);

    const u32 size = put_font_prefs(r, kIPrefs, "hasklig.font", 13, 1);
    set_iprefs(r, kIPrefs, size, 2);
    CHECK_EQ(r.get8(screen + sc_BarHeight), 19u);
    const u32 window = build_requester(r, 0, kEasy, 0, 0);
    CHECK(window != 0);
    CHECK_EQ(r.get16(window + wd_Width), 3u * (5 * 7 + 12) + 2 * 8 + 2 * 8 + 4);
    CHECK_EQ(r.get16(window + wd_Height), (2u * 13 + 16) + 8 + (13 + 6) + 2 * 8 + 20 + 2);
    free_requester(r, window);
}

void requester_handler_without_input_returns_minus_two() {
    GfxRig r;
    open_requester_screen(r);
    r.str(kEasyText, "body");
    r.str(kEasyGadgets, "Ok");
    put_easy(r, kEasy, 0, 0, kEasyText, kEasyGadgets);
    const u32 window = build_requester(r, 0, kEasy, 0, 0);
    CHECK(window != 0);
    CHECK_EQ(handle_requester(r, window, 0, false), -2);
    free_requester(r, window);
}

void requester_buttons_answer_with_their_numbers() {
    GfxRig r;
    open_requester_screen(r);
    r.str(kEasyText, "one line");
    r.str(kEasyGadgets, "Yes|Maybe|No");
    put_easy(r, kEasy, 0, 0, kEasyText, kEasyGadgets);
    const u32 window = build_requester(r, 0, kEasy, 0, 0);
    CHECK(window != 0);

    const i32 expected[3] = {1, 2, 0};
    for (u32 i = 0; i < 3; ++i) {
        click_requester_button(r, window, i);
        CHECK_EQ(handle_requester(r, window, 0, false), expected[i]);
    }
    free_requester(r, window);

    // One button is the rightmost and answers 0.
    r.str(kEasyGadgets, "Ok");
    put_easy(r, kEasy, 0, 0, kEasyText, kEasyGadgets);
    const u32 single = build_requester(r, 0, kEasy, 0, 0);
    CHECK(single != 0);
    click_requester_button(r, single, 0);
    CHECK_EQ(handle_requester(r, single, 0, false), 0);
    free_requester(r, single);
}

void requester_release_outside_raises_the_button_again() {
    GfxRig r;
    open_requester_screen(r);
    r.str(kEasyText, "body");
    r.str(kEasyGadgets, "Ok");
    put_easy(r, kEasy, 0, 0, kEasyText, kEasyGadgets);
    const u32 window = build_requester(r, 0, kEasy, 0, 0);
    CHECK(window != 0);
    const std::vector<u32> raised = requester_button_pixels(r, window, 0);
    const Rect box = IntuitionTest::button(r.intuition, window, 0);
    const i32 left = static_cast<i16>(r.get16(window + wd_LeftEdge));
    const i32 top = static_cast<i16>(r.get16(window + wd_TopEdge));
    press(r, left + (box.x0 + box.x1) / 2, top + (box.y0 + box.y1) / 2);
    CHECK_EQ(handle_requester(r, window, 0, false), -2);
    CHECK(requester_button_pixels(r, window, 0) != raised);

    release(r, 1, 1);
    CHECK_EQ(handle_requester(r, window, 0, false), -2);
    CHECK(requester_button_pixels(r, window, 0) == raised);
    free_requester(r, window);
}

// The buttons of a requester on a 5, 6 or 7 plane screen are raised in the
// modern look's pens.
void requester_buttons_on_a_shallow_modern_screen_use_the_mapped_pens() {
    for (const u32 depth : {5u, 6u, 7u}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        r.intuition.set_default_screen(screen);
        r.str(kEasyText, "body");
        r.str(kEasyGadgets, "Ok");
        put_easy(r, kEasy, 0, 0, kEasyText, kEasyGadgets);
        const u32 window = build_requester(r, 0, kEasy, 0, 0);
        CHECK(window != 0);
        const Rect box = IntuitionTest::button(r.intuition, window, 0);
        const auto pen = [depth](u32 logical) { return chrome_pen_on(logical, depth); };
        CHECK_EQ(window_pixel(r, window, box.x0, box.y0), pen(chrome::kFrameLight));
        CHECK_EQ(window_pixel(r, window, box.x1, box.y1), pen(chrome::kFrameDark));
        CHECK_EQ(window_pixel(r, window, box.x0 + 2, box.y0 + 2), pen(chrome::kInactiveBar0));
        free_requester(r, window);
    }
}

void requester_caller_idcmp_class_returns_minus_one() {
    GfxRig r;
    open_requester_screen(r);
    r.str(kEasyTitle, "Keys");
    r.str(kEasyText, "press a key");
    r.str(kEasyGadgets, "Cancel");
    put_easy(r, kEasy, 0, kEasyTitle, kEasyText, kEasyGadgets);
    const u32 window = build_requester(r, 0, kEasy, IDCMP_RAWKEY, 0);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);
    CHECK(port != 0);
    r.put32(kEasyMessage + mn_ReplyPort, 0);
    r.put32(kEasyMessage + im_Class, IDCMP_RAWKEY);
    r.put16(kEasyMessage + im_Code, 0x20);
    r.put16(kEasyMessage + im_MouseX, 0);
    r.put16(kEasyMessage + im_MouseY, 0);
    CHECK(r.exec.post_message(port, kEasyMessage));

    CHECK_EQ(handle_requester(r, window, kIdcmpOut, false), -1);
    CHECK_EQ(r.get32(kIdcmpOut), static_cast<u32>(IDCMP_RAWKEY));
    CHECK_EQ(r.exec.get_message(port), 0u);
    CHECK_EQ(r.get8(kEasyMessage + LN_TYPE), static_cast<u32>(NT_FREEMSG));
    free_requester(r, window);
}

void requester_title_falls_back_to_the_window_then_the_system() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.str(kWinTitle, "Ref");
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, kWinTitle, 0, 0);
    const u32 reference = open_win(r, kNewWindow);
    CHECK(reference != 0);
    r.str(kEasyText, "body");
    r.str(kEasyGadgets, "Ok");
    put_easy(r, kEasy, 0, 0, kEasyText, kEasyGadgets);

    u32 window = build_requester(r, reference, kEasy, 0, 0);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_WScreen), screen);
    CHECK(r.read_str(r.get32(window + wd_Title)) == "Ref");
    free_requester(r, window);

    r.intuition.set_default_screen(screen);
    window = build_requester(r, 0, kEasy, 0, 0);
    CHECK(window != 0);
    CHECK(r.read_str(r.get32(window + wd_Title)) == "System Request");
    free_requester(r, window);
}

void requester_formats_text_then_gadgets_from_one_stream() {
    GfxRig r;
    open_requester_screen(r);
    r.str(kEasyText, "%s has %ld");
    r.str(kEasyGadgets, "%s|Cancel");
    r.str(kEasyArg0, "Adam");
    r.str(kEasyArg2, "Save");
    r.put32(kEasyArgs, kEasyArg0);
    r.put32(kEasyArgs + 4, 42);
    r.put32(kEasyArgs + 8, kEasyArg2);
    put_easy(r, kEasy, 0, 0, kEasyText, kEasyGadgets);
    const u32 window = build_requester(r, 0, kEasy, 0, kEasyArgs);
    CHECK(window != 0);
    CHECK_EQ(IntuitionTest::button_count(r.intuition, window), 2u);
    CHECK(IntuitionTest::label(r.intuition, window, 0) == "Save");
    CHECK(IntuitionTest::label(r.intuition, window, 1) == "Cancel");
    free_requester(r, window);
}

// A patch on RawDoFmt, as locale.library's, formats both texts, the second
// from where it left the stream.
void requester_text_goes_through_a_patched_raw_do_fmt() {
    GfxRig r;
    open_requester_screen(r);
    r.mark_formatted_text();
    r.str(kEasyText, "%ld bytes");
    r.str(kEasyGadgets, "%s|Cancel");
    r.str(kEasyArg2, "Save");
    r.put32(kEasyArgs, 42);
    r.put32(kEasyArgs + 4, kEasyArg2);
    put_easy(r, kEasy, 0, 0, kEasyText, kEasyGadgets);
    const u32 window = build_requester(r, 0, kEasy, 0, kEasyArgs);
    CHECK(window != 0);
    CHECK(IntuitionTest::label(r.intuition, window, 0) == "=Save");
    CHECK(IntuitionTest::label(r.intuition, window, 1) == "Cancel");
    free_requester(r, window);
}

void free_sys_request_ignores_zero_and_one() {
    GfxRig r;
    r.cpu().a[0] = 0;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::FreeSysRequest), ExitReason::Halt);
    r.cpu().a[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::FreeSysRequest), ExitReason::Halt);
}

void more_than_eight_requesters_are_kept_at_once() {
    GfxRig r;
    open_requester_screen(r);
    r.str(kEasyText, "body");
    r.str(kEasyGadgets, "Ok");
    put_easy(r, kEasy, 0, 0, kEasyText, kEasyGadgets);
    std::vector<u32> windows;
    for (u32 i = 0; i < 10; ++i) {
        windows.push_back(build_requester(r, 0, kEasy, 0, 0));
        CHECK(windows.back() != 0);
    }
    for (u32 window : windows) {
        CHECK_EQ(IntuitionTest::button_count(r.intuition, window), 1u);
    }
    for (u32 window : windows) {
        free_requester(r, window);
        CHECK_EQ(IntuitionTest::button_count(r.intuition, window), 0u);
    }
    CHECK_EQ(IntuitionTest::requester_window(r.intuition), 0u);
}

void ignore_gadget_hook(void*, u32, u32) {}

void making_intuition_again_clears_everything_it_kept() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    std::vector<u32> screens;
    for (u32 i = 0; i < 6; ++i) {
        screens.push_back(open_new(r, kNewScreen));
        CHECK(screens.back() != 0);
    }
    put_new_window(r, kNewWindow, 0, 0, 32, 32, 0, 0, 0, 0);
    std::vector<u32> windows;
    for (u32 i = 0; i < 19; ++i) {
        windows.push_back(open_win(r, kNewWindow));
        CHECK(windows.back() != 0);
    }
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    windows.push_back(open_win(r, kNewWindow));
    CHECK(windows.back() != 0);
    r.intuition.pointer_event(10, 30, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.set_gadget_hook(kData + 0x400, ignore_gadget_hook, nullptr);
    r.str(kEasyText, "body");
    r.str(kEasyGadgets, "Ok");
    put_easy(r, kEasy, 0, 0, kEasyText, kEasyGadgets);
    CHECK(build_requester(r, 0, kEasy, 0, 0) != 0);
    CHECK(IntuitionTest::requester_window(r.intuition) != 0);
    CHECK(r.intuition.active_window() != 0);
    // The screens and their records, the 21 windows and theirs, a queued
    // message, the requester and the gadget hook.
    CHECK(IntuitionTest::records_kept(r.intuition) >= 6u + 6u + 21u + 21u + 1u + 1u + 1u);

    CHECK(r.intuition.init(r.machine, r.exec, r.graphics, r.display));
    CHECK_EQ(IntuitionTest::records_kept(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), 0u);
    CHECK_EQ(r.display.front_screen, 0u);
    CHECK_EQ(r.intuition.active_window(), 0u);
    for (u32 window : windows) {
        CHECK(!r.intuition.window_open(window));
    }

    const u32 screen = r.intuition.open_screen(kNewScreen, 0);
    CHECK(screen != 0);
    const u32 window = r.intuition.open_window(kNewWindow, 0);
    CHECK(window != 0);
    CHECK(r.intuition.window_open(window));
    CHECK_EQ(IntuitionTest::records_kept(r.intuition), 4u);
}

u64 requester_clock(void*) { return 0; }

struct RequesterClick {
    GfxRig* rig;
    bool clicked = false;
};

bool click_the_requester(void* ctx) {
    RequesterClick& click = *static_cast<RequesterClick*>(ctx);
    if (click.clicked) {
        return true;
    }
    const u32 window = IntuitionTest::requester_window(click.rig->intuition);
    if (window == 0) {
        return true;
    }
    const Rect box = IntuitionTest::button(click.rig->intuition, window, 0);
    if (box.x1 < box.x0) {
        return false;
    }
    const i32 left = static_cast<i16>(click.rig->get16(window + wd_LeftEdge));
    const i32 top = static_cast<i16>(click.rig->get16(window + wd_TopEdge));
    const i32 x = left + (box.x0 + box.x1) / 2;
    const i32 y = top + (box.y0 + box.y1) / 2;
    click.rig->intuition.pointer_event(x, y, kMouseLeft, kMouseLeft, 0, false);
    click.rig->intuition.pointer_event(x, y, 0, 0, kMouseLeft, false);
    click.clicked = true;
    return true;
}

void requester_memory_comes_back_after_easy_request() {
    GfxRig r;
    open_requester_screen(r);
    r.str(kEasyTitle, "Easy");
    r.str(kEasyText, "Hi");
    r.str(kEasyGadgets, "Ok");
    put_easy(r, kEasy, 0, kEasyTitle, kEasyText, kEasyGadgets);
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(kEasyTask + i, 0);
    }
    r.put8(kEasyTask + LN_TYPE, NT_TASK);
    r.put32(kEasyTask + TC_SIGALLOC, 0x0000FFFF);
    r.exec.set_this_task(kEasyTask);
    TaskHost host{};
    host.now_us = requester_clock;
    r.exec.set_task_host(host);
    RequesterClick click{&r};
    r.exec.set_idle_hook(IdleHook{click_the_requester, &click});

    r.cpu().d[0] = 0;
    const u32 before = avail_mem(r);
    CHECK_EQ(easy_request(r, 0, kEasy, 0, 0), 0);
    r.cpu().d[0] = 0;
    CHECK_EQ(avail_mem(r), before);
    CHECK(click.clicked);
    CHECK_EQ(IntuitionTest::requester_window(r.intuition), 0u);
}

struct RequesterKey {
    GfxRig* rig;
    bool posted = false;
};

bool press_a_key_at_the_requester(void* ctx) {
    RequesterKey& key = *static_cast<RequesterKey*>(ctx);
    if (key.posted) {
        return true;
    }
    const u32 window = IntuitionTest::requester_window(key.rig->intuition);
    if (window == 0) {
        return true;
    }
    const u32 port = key.rig->get32(window + wd_UserPort);
    key.rig->put32(kEasyMessage + mn_ReplyPort, 0);
    key.rig->put32(kEasyMessage + im_Class, IDCMP_RAWKEY);
    key.rig->put16(kEasyMessage + im_Code, 0x20);
    key.posted = key.rig->exec.post_message(port, kEasyMessage);
    return true;
}

// EasyRequestArgs ends on the IDCMP classes *IDCMP_ptr holds on entry and
// writes the class that ended it back there; es_Flags plays no part.
void easy_request_ends_on_the_classes_its_idcmp_pointer_holds() {
    GfxRig r;
    open_requester_screen(r);
    r.str(kEasyTitle, "Keys");
    r.str(kEasyText, "press a key");
    r.str(kEasyGadgets, "Cancel");
    put_easy(r, kEasy, 0, kEasyTitle, kEasyText, kEasyGadgets);
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(kEasyTask + i, 0);
    }
    r.put8(kEasyTask + LN_TYPE, NT_TASK);
    r.put32(kEasyTask + TC_SIGALLOC, 0x0000FFFF);
    r.exec.set_this_task(kEasyTask);
    TaskHost host{};
    host.now_us = requester_clock;
    r.exec.set_task_host(host);
    RequesterKey key{&r};
    r.exec.set_idle_hook(IdleHook{press_a_key_at_the_requester, &key});

    r.put32(kIdcmpOut, IDCMP_RAWKEY);
    CHECK_EQ(easy_request(r, 0, kEasy, kIdcmpOut, 0), -1);
    CHECK(key.posted);
    CHECK_EQ(r.get32(kIdcmpOut), static_cast<u32>(IDCMP_RAWKEY));
    CHECK_EQ(IntuitionTest::requester_window(r.intuition), 0u);
}

u32 display_alert(GfxRig& r, u32 number, u32 text, u32 height) {
    r.cpu().d[0] = number;
    r.cpu().a[0] = text;
    r.cpu().d[1] = height;
    return r.result(Base::Intuition, intuition_lvo::DisplayAlert);
}

// Two lines: "Hi" at x 16 on baseline 15, then "Second" at x 300 on
// baseline 30. The second starts at an odd address.
void put_alert_text(GfxRig& r) {
    const u8 bytes[] = {0, 16, 15, 'H', 'i', 0, 1,
                        1, 0x2C, 30, 'S', 'e', 'c', 'o', 'n', 'd', 0, 0};
    for (u32 i = 0; i < sizeof bytes; ++i) {
        r.put8(kAlertText + i, bytes[i]);
    }
}

void become_alert_task(GfxRig& r) {
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(kEasyTask + i, 0);
    }
    r.put8(kEasyTask + LN_TYPE, NT_TASK);
    r.put32(kEasyTask + TC_SIGALLOC, 0x0000FFFF);
    r.exec.set_this_task(kEasyTask);
    TaskHost host{};
    host.now_us = requester_clock;
    r.exec.set_task_host(host);
}

// Answers the alert from the idle hook while its task waits: with a press
// of the button, or with no button by ending the task. Notes what it saw.
struct AlertAnswer {
    GfxRig* rig;
    u8 button = kMouseLeft;
    u32 seen = 0;
    u32 colour = 0;
    u32 calls = 0;
};

bool answer_the_alert(void* ctx) {
    AlertAnswer& a = *static_cast<AlertAnswer*>(ctx);
    ++a.calls;
    const u32 alert = IntuitionTest::alert_screen(a.rig->intuition);
    if (alert == 0 || a.seen != 0) {
        return true;
    }
    a.seen = alert;
    const u32 map = a.rig->get32(alert + sc_ViewPort + vp_ColorMap);
    a.colour = a.rig->get16(a.rig->get32(map + cm_ColorTable) + 2);
    if (a.button == 0) {
        IntuitionTest::end_task(a.rig->intuition, kEasyTask);
        return true;
    }
    a.rig->intuition.pointer_event(320, 100, a.button, a.button, 0, false);
    a.rig->intuition.pointer_event(320, 100, 0, 0, a.button, false);
    return true;
}

bool any_pen(GfxRig& r, u32 screen, i32 x0, i32 y0, i32 x1, i32 y1, u32 pen) {
    for (i32 y = y0; y <= y1; ++y) {
        for (i32 x = x0; x <= x1; ++x) {
            if (screen_pixel(r, screen, x, y) == pen) {
                return true;
            }
        }
    }
    return false;
}

// 1. A recovery alert shows alone in amber and waits: the left button
// answers TRUE, the right FALSE. Its screen goes, the screen before is in
// front again, and no memory stays behind.
void a_recovery_alert_answers_with_the_button_pressed() {
    GfxRig r;
    const u32 before = open_requester_screen(r);
    put_alert_text(r);
    become_alert_task(r);
    const u32 free_before = avail_mem(r);
    AlertAnswer left{&r, kMouseLeft};
    r.exec.set_idle_hook(IdleHook{answer_the_alert, &left});
    CHECK_EQ(display_alert(r, 0, kAlertText, 40), 1u);
    CHECK(left.seen != 0 && left.seen != before);
    CHECK_EQ(left.colour, 0xFA0u);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), before);
    r.cpu().d[0] = 0;
    CHECK_EQ(avail_mem(r), free_before);

    AlertAnswer right{&r, kMouseRight};
    r.exec.set_idle_hook(IdleHook{answer_the_alert, &right});
    CHECK_EQ(display_alert(r, 0x12345678, kAlertText, 40), 0u);
    CHECK(right.seen != 0);
    CHECK_EQ(r.intuition.front_screen(), before);
}

// 2. A dead-end alert returns FALSE at once and stays, red and black,
// with its text in topaz 8 inside a frame, taking all input until a button
// answers it. The release of that button goes nowhere.
void a_dead_end_alert_returns_at_once_and_takes_the_input() {
    GfxRig r;
    const u32 before = open_requester_screen(r);
    put_new_window(r, kNewWindow, 100, 100, 200, 100, WFLG_ACTIVATE, 0, before, CUSTOMSCREEN);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS | IDCMP_RAWKEY);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    put_alert_text(r);
    CHECK_EQ(display_alert(r, DEADEND_ALERT, kAlertText, 40), 0u);
    const u32 alert = IntuitionTest::alert_screen(r.intuition);
    CHECK(alert != 0);
    CHECK_EQ(r.intuition.front_screen(), alert);
    // The colours, the frame and the two lines.
    r.cpu().a[0] = r.get32(alert + sc_ViewPort + vp_ColorMap);
    r.cpu().d[0] = 1;
    CHECK_EQ(r.result(Base::Graphics, graphics_lvo::GetRGB4), 0xF00u);
    r.cpu().a[0] = r.get32(alert + sc_ViewPort + vp_ColorMap);
    r.cpu().d[0] = 0;
    CHECK_EQ(r.result(Base::Graphics, graphics_lvo::GetRGB4), 0u);
    CHECK_EQ(screen_pixel(r, alert, 1, 20), 1u);
    CHECK_EQ(screen_pixel(r, alert, 638, 20), 1u);
    CHECK_EQ(screen_pixel(r, alert, 320, 0), 1u);
    CHECK_EQ(screen_pixel(r, alert, 320, 39), 1u);
    CHECK_EQ(screen_pixel(r, alert, 320, 20), 0u);
    CHECK_EQ(screen_pixel(r, alert, 320, 100), 0u);
    CHECK(any_pen(r, alert, 16, 9, 31, 16, 1));
    CHECK(any_pen(r, alert, 300, 24, 347, 31, 1));
    // Keys, moves and presses of no answering button go nowhere.
    r.intuition.raw_key(0x20, 0);
    r.intuition.pointer_event(150, 150, 0, 0, 0, true);
    CHECK(queued_classes(r, window).empty());
    // The left button answers; its release goes nowhere either.
    press(r, 150, 150);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), before);
    release(r, 150, 150);
    CHECK(queued_classes(r, window).empty());
    // Then input flows again.
    press(r, 150, 150);
    release(r, 150, 150);
    CHECK(queued_classes(r, window) ==
          std::vector<u32>({IDCMP_MOUSEBUTTONS, IDCMP_MOUSEBUTTONS}));
}

u64 g_alert_now = 0;
u64 alert_clock(void*) { return g_alert_now; }

u32 timed_alert(GfxRig& r, u32 number, u32 frames) {
    r.cpu().d[0] = number;
    r.cpu().a[0] = kAlertText;
    r.cpu().d[1] = 40;
    r.cpu().a[1] = frames;
    return r.result(Base::Intuition, intuition_lvo::TimedDisplayAlert);
}

// Notes the alert screen once and moves the clock on, so that a timed
// alert runs out of time while nobody answers it.
struct AlertWatch {
    GfxRig* rig;
    u32 seen = 0;
};

bool watch_the_alert(void* ctx) {
    AlertWatch& w = *static_cast<AlertWatch*>(ctx);
    if (w.seen == 0) {
        w.seen = IntuitionTest::alert_screen(w.rig->intuition);
    }
    g_alert_now += 100000;
    return true;
}

// A timed alert comes down by itself when its time is up and answers
// FALSE, a dead end as much as a recovery one. With no time it shows
// nothing, and answered before its time a recovery one answers TRUE.
void a_timed_alert_comes_down_by_itself() {
    GfxRig r;
    const u32 before = open_requester_screen(r);
    put_alert_text(r);
    become_alert_task(r);
    TaskHost host{};
    host.now_us = alert_clock;
    r.exec.set_task_host(host);

    g_alert_now = 1000000;
    AlertWatch watch{&r};
    r.exec.set_idle_hook(IdleHook{watch_the_alert, &watch});
    CHECK_EQ(timed_alert(r, 0, 100), 0u);
    CHECK(watch.seen != 0 && watch.seen != before);
    CHECK(g_alert_now >= 3000000 && g_alert_now < 3300000);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), before);

    // A dead end waits for its time as well, and still answers FALSE.
    g_alert_now = 1000000;
    AlertWatch dead{&r};
    r.exec.set_idle_hook(IdleHook{watch_the_alert, &dead});
    CHECK_EQ(timed_alert(r, DEADEND_ALERT, 100), 0u);
    CHECK(dead.seen != 0 && dead.seen != before);
    CHECK(g_alert_now >= 3000000 && g_alert_now < 3300000);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), before);

    // No time at all shows nothing and answers FALSE at once.
    g_alert_now = 1000000;
    AlertWatch none{&r};
    r.exec.set_idle_hook(IdleHook{watch_the_alert, &none});
    CHECK_EQ(timed_alert(r, 0, 0), 0u);
    CHECK_EQ(none.seen, 0u);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), before);

    // Answered before its time, a recovery one answers TRUE.
    g_alert_now = 1000000;
    AlertAnswer left{&r, kMouseLeft};
    r.exec.set_idle_hook(IdleHook{answer_the_alert, &left});
    CHECK_EQ(timed_alert(r, 0, 1000), 1u);
    CHECK(left.seen != 0);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), before);

    // A dead end never answers TRUE, whatever its time.
    g_alert_now = 1000000;
    AlertAnswer dead_left{&r, kMouseLeft};
    r.exec.set_idle_hook(IdleHook{answer_the_alert, &dead_left});
    CHECK_EQ(timed_alert(r, DEADEND_ALERT, 1000), 0u);
    CHECK(dead_left.seen != 0);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), before);
}

// On a PAL machine an alert's High Res screen is the PAL monitor's and as
// tall as its 256 lines.
void an_alert_on_a_pal_machine_has_the_pal_lines() {
    g_video_timing.init(nullptr, nullptr, VideoStandard::Pal);
    GfxRig r;
    (void)open_requester_screen(r);
    put_alert_text(r);
    CHECK_EQ(display_alert(r, DEADEND_ALERT, kAlertText, 40), 0u);
    const u32 alert = IntuitionTest::alert_screen(r.intuition);
    CHECK(alert != 0);
    CHECK_EQ(r.get16(alert + sc_Height), 256u);
    CHECK_EQ(r.intuition.screen_mode_id(alert), 0x29000u);
    CHECK_EQ(r.display.mode_height, 256u);
}

// 3. Alerts block each other out, and a recovery alert is refused while
// its task holds IntuitionBase's lock: both return FALSE without waiting.
void an_alert_is_refused_while_it_could_not_be_answered() {
    GfxRig r;
    const u32 before = open_requester_screen(r);
    put_alert_text(r);
    CHECK_EQ(display_alert(r, DEADEND_ALERT, kAlertText, 40), 0u);
    const u32 alert = IntuitionTest::alert_screen(r.intuition);
    CHECK(alert != 0);
    become_alert_task(r);
    AlertAnswer none{&r, kMouseLeft};
    r.exec.set_idle_hook(IdleHook{answer_the_alert, &none});
    CHECK_EQ(display_alert(r, 0, kAlertText, 40), 0u);
    CHECK_EQ(none.calls, 0u);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), alert);
    press(r, 10, 10);
    release(r, 10, 10);
    CHECK_EQ(r.intuition.front_screen(), before);

    r.cpu().d[0] = 0;
    const u32 lock = r.result(Base::Intuition, intuition_lvo::LockIBase);
    CHECK_EQ(display_alert(r, 0, kAlertText, 40), 0u);
    CHECK_EQ(none.calls, 0u);
    CHECK_EQ(r.intuition.front_screen(), before);
    r.cpu().a[0] = lock;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::UnlockIBase), ExitReason::Halt);
}

// 4. While an alert is up it stays in front: a screen asked to the front
// waits until the alert is gone, and one opened meanwhile goes behind.
void an_alert_stays_in_front_until_it_is_answered() {
    GfxRig r;
    const u32 first = open_requester_screen(r);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 second = open_new(r, kNewScreen);
    CHECK(first != 0 && second != 0);
    put_alert_text(r);
    CHECK_EQ(display_alert(r, DEADEND_ALERT, kAlertText, 40), 0u);
    const u32 alert = IntuitionTest::alert_screen(r.intuition);
    r.cpu().a[0] = first;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ScreenToFront), ExitReason::Halt);
    CHECK_EQ(r.intuition.front_screen(), alert);
    const u32 third = open_new(r, kNewScreen);
    CHECK(third != 0);
    CHECK_EQ(r.intuition.front_screen(), alert);
    press(r, 10, 10);
    release(r, 10, 10);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), first);
}

// 5. An alert ends FALSE when its waiting task ends or when its screen is
// closed by anyone, and input flows again.
void an_alert_goes_with_its_task_or_its_screen() {
    GfxRig r;
    const u32 before = open_requester_screen(r);
    put_alert_text(r);
    become_alert_task(r);
    AlertAnswer ended{&r, 0};
    r.exec.set_idle_hook(IdleHook{answer_the_alert, &ended});
    CHECK_EQ(display_alert(r, 0, kAlertText, 40), 0u);
    CHECK(ended.seen != 0);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    // The screen goes once input runs the close.
    r.intuition.pointer_event(10, 10, 0, 0, 0, true);
    CHECK_EQ(r.intuition.front_screen(), before);

    CHECK_EQ(display_alert(r, DEADEND_ALERT, kAlertText, 40), 0u);
    const u32 alert = IntuitionTest::alert_screen(r.intuition);
    CHECK(alert != 0);
    r.cpu().a[0] = alert;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), before);
}

// 6. While an alert is up a window that names no screen opens on the screen
// below it, so the alert's screen can close when it is answered.
void a_window_naming_no_screen_opens_below_the_alert() {
    GfxRig r;
    const u32 before = open_requester_screen(r);
    put_alert_text(r);
    CHECK_EQ(display_alert(r, DEADEND_ALERT, kAlertText, 40), 0u);
    const u32 alert = IntuitionTest::alert_screen(r.intuition);
    CHECK(alert != 0);
    put_new_window(r, kNewWindow, 100, 100, 200, 100, 0, 0, 0, 1);  // WBENCHSCREEN
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_WScreen), before);
    press(r, 150, 150);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), before);
    CHECK_EQ(r.get32(window + wd_WScreen), before);
}

// 10. An answered alert's screen with a window on it closes once the window
// has gone.
void an_answered_alert_screen_closes_with_its_last_window() {
    GfxRig r;
    const u32 before = open_requester_screen(r);
    put_alert_text(r);
    CHECK_EQ(display_alert(r, DEADEND_ALERT, kAlertText, 40), 0u);
    const u32 alert = IntuitionTest::alert_screen(r.intuition);
    put_new_window(r, kNewWindow, 10, 50, 100, 50, 0, 0, alert, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    press(r, 300, 150);
    release(r, 300, 150);
    CHECK_EQ(r.intuition.front_screen(), alert);
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    r.intuition.pointer_event(10, 10, 0, 0, 0, true);
    CHECK_EQ(r.intuition.front_screen(), before);
}

// 7. A recovery alert is refused while its task holds a screen's layer lock,
// which the input task needs to answer it.
void an_alert_is_refused_while_its_task_holds_a_layer_lock() {
    GfxRig r;
    const u32 before = open_requester_screen(r);
    put_alert_text(r);
    become_alert_task(r);
    AlertAnswer none{&r, kMouseLeft};
    r.exec.set_idle_hook(IdleHook{answer_the_alert, &none});
    r.cpu().a[0] = before + sc_LayerInfo + li_Lock;
    CHECK_EQ(r.call(Base::Exec, exec_lvo::ObtainSemaphore), ExitReason::Halt);
    CHECK_EQ(display_alert(r, 0, kAlertText, 40), 0u);
    CHECK_EQ(none.calls, 0u);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(r.intuition.front_screen(), before);
    r.cpu().a[0] = before + sc_LayerInfo + li_Lock;
    CHECK_EQ(r.call(Base::Exec, exec_lvo::ReleaseSemaphore), ExitReason::Halt);
}

// 8. The release of the press that answered an alert goes nowhere, even when
// another alert is up by then.
void the_release_that_follows_an_answer_goes_nowhere_under_a_new_alert() {
    GfxRig r;
    const u32 before = open_requester_screen(r);
    put_new_window(r, kNewWindow, 100, 100, 200, 100, WFLG_ACTIVATE, 0, before, CUSTOMSCREEN);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_MOUSEBUTTONS);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    put_alert_text(r);
    CHECK_EQ(display_alert(r, DEADEND_ALERT, kAlertText, 40), 0u);
    r.intuition.pointer_event(150, 150, kMouseLeft, kMouseLeft, 0, false);
    CHECK_EQ(IntuitionTest::alert_screen(r.intuition), 0u);
    CHECK_EQ(display_alert(r, DEADEND_ALERT, kAlertText, 40), 0u);
    CHECK(IntuitionTest::alert_screen(r.intuition) != 0);
    r.intuition.pointer_event(150, 150, 0, 0, kMouseLeft, false);
    CHECK(queued_classes(r, window).empty());
    // With that alert closed unanswered, a whole click reaches the window.
    r.cpu().a[0] = IntuitionTest::alert_screen(r.intuition);
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    press(r, 150, 150);
    release(r, 150, 150);
    CHECK(queued_classes(r, window) ==
          std::vector<u32>({IDCMP_MOUSEBUTTONS, IDCMP_MOUSEBUTTONS}));
}

// 9. The title bar covers the rows above the first row below it, where a
// window placed under the bar starts.
void the_title_bar_leaves_the_row_a_window_below_it_starts_on() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 bar = screen_pixel(r, screen, 400, 4);
    open_covering_backdrop(r, screen, IDCMP_MOUSEBUTTONS);
    const i32 below = r.get8(screen + sc_BarHeight);
    CHECK_EQ(screen_pixel(r, screen, 400, below - 1), bar);
    CHECK_EQ(screen_pixel(r, screen, 400, below), 3u);
}

void put_auto_itext(GfxRig& r, u32 at, i32 left, i32 top, u32 text, u32 next = 0) {
    r.put16(at + it_LeftEdge, static_cast<u32>(left));
    r.put16(at + it_TopEdge, static_cast<u32>(top));
    r.put32(at + it_IText, text);
    r.put32(at + it_NextText, next);
}

void put_auto_request_texts(GfxRig& r) {
    r.str(kAutoBodyText0, "first line");
    r.str(kAutoBodyText1, "second line");
    r.str(kAutoPosText, "Retry");
    r.str(kAutoNegText, "Cancel");
    put_auto_itext(r, kAutoBody0, 0, 0, kAutoBodyText0, kAutoBody1);
    put_auto_itext(r, kAutoBody1, 0, 10, kAutoBodyText1);
    put_auto_itext(r, kAutoPos, 0, 0, kAutoPosText);
    put_auto_itext(r, kAutoNeg, 0, 0, kAutoNegText);
}

void prepare_auto_request(GfxRig& r) {
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(kEasyTask + i, 0);
    }
    r.put8(kEasyTask + LN_TYPE, NT_TASK);
    r.put32(kEasyTask + TC_SIGALLOC, 0x0000FFFF);
    r.exec.set_this_task(kEasyTask);
    TaskHost host{};
    host.now_us = requester_clock;
    r.exec.set_task_host(host);
}

u32 call_auto_request(GfxRig& r, u32 window, u32 body, u32 pos, u32 neg, u32 pos_flags,
                      u32 neg_flags, u32 width, u32 height) {
    r.cpu().a[0] = window;
    r.cpu().a[1] = body;
    r.cpu().a[2] = pos;
    r.cpu().a[3] = neg;
    r.cpu().d[0] = pos_flags;
    r.cpu().d[1] = neg_flags;
    r.cpu().d[2] = width;
    r.cpu().d[3] = height;
    return r.result(Base::Intuition, intuition_lvo::AutoRequest);
}

u32 call_build_sys_request(GfxRig& r, u32 pos, u32 width, u32 height) {
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kAutoBody0;
    r.cpu().a[2] = pos;
    r.cpu().a[3] = kAutoNeg;
    r.cpu().d[0] = 0;
    r.cpu().d[1] = width;
    r.cpu().d[2] = height;
    return r.result(Base::Intuition, intuition_lvo::BuildSysRequest);
}

// BuildSysRequest shows the requester at once and leaves it to SysReqHandler
// and FreeSysRequest; the texts, not the width and height, give its size.
void build_sys_request_returns_a_requester_to_handle() {
    GfxRig r;
    open_requester_screen(r);
    put_auto_request_texts(r);

    const u32 window = call_build_sys_request(r, kAutoPos, 320, 80);
    CHECK(window != 0);
    CHECK_EQ(IntuitionTest::button_count(r.intuition, window), 2u);
    CHECK(IntuitionTest::label(r.intuition, window, 0) == "Retry");
    CHECK(IntuitionTest::label(r.intuition, window, 1) == "Cancel");
    CHECK_EQ(handle_requester(r, window, 0, false), -2);
    click_requester_button(r, window, 0);
    CHECK_EQ(handle_requester(r, window, 0, false), 1);
    click_requester_button(r, window, 1);
    CHECK_EQ(handle_requester(r, window, 0, false), 0);
    const i32 width = static_cast<i16>(r.get16(window + wd_Width));
    const i32 height = static_cast<i16>(r.get16(window + wd_Height));
    CHECK(width > 0 && height > 0);
    free_requester(r, window);
    CHECK(!r.intuition.window_open(window));

    // A smaller width and height give the same requester: the texts decide.
    const u32 other = call_build_sys_request(r, kAutoPos, 100, 30);
    CHECK(other != 0);
    CHECK_EQ(static_cast<i16>(r.get16(other + wd_Width)), width);
    CHECK_EQ(static_cast<i16>(r.get16(other + wd_Height)), height);
    free_requester(r, other);

    // Without a positive text the negative alone answers 0.
    const u32 alone = call_build_sys_request(r, 0, 320, 80);
    CHECK(alone != 0);
    CHECK_EQ(IntuitionTest::button_count(r.intuition, alone), 1u);
    CHECK(IntuitionTest::label(r.intuition, alone, 0) == "Cancel");
    click_requester_button(r, alone, 0);
    CHECK_EQ(handle_requester(r, alone, 0, false), 0);
    free_requester(r, alone);
    CHECK(!r.intuition.window_open(alone));
}

struct AutoClick {
    GfxRig* rig;
    u32 button = 0;
    bool clicked = false;
    u32 window = 0;
    u32 screen = 0;
    u32 buttons = 0;
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;
    std::string title{};
};

bool click_auto_request(void* ctx) {
    AutoClick& click = *static_cast<AutoClick*>(ctx);
    if (click.clicked) {
        return true;
    }
    if (click.window == 0) {
        click.window = IntuitionTest::requester_window(click.rig->intuition);
        if (click.window == 0) {
            return true;
        }
        const u32 window = click.window;
        click.screen = click.rig->get32(window + wd_WScreen);
        click.buttons = IntuitionTest::button_count(click.rig->intuition, window);
        click.title = click.rig->read_str(click.rig->get32(window + wd_Title));
        click.left = static_cast<i16>(click.rig->get16(window + wd_LeftEdge));
        click.top = static_cast<i16>(click.rig->get16(window + wd_TopEdge));
        click.width = static_cast<i16>(click.rig->get16(window + wd_Width));
        click.height = static_cast<i16>(click.rig->get16(window + wd_Height));
    }
    const Rect box = IntuitionTest::button(click.rig->intuition, click.window, click.button);
    CHECK(box.x1 >= box.x0 && box.y1 >= box.y0);
    const i32 x = click.left + (box.x0 + box.x1) / 2;
    const i32 y = click.top + (box.y0 + box.y1) / 2;
    click.rig->intuition.pointer_event(x, y, kMouseLeft, kMouseLeft, 0, false);
    click.rig->intuition.pointer_event(x, y, 0, 0, kMouseLeft, false);
    click.clicked = true;
    return true;
}

void auto_request_answers_with_the_button_that_was_chosen() {
    for (u32 button = 0; button < 2; ++button) {
        GfxRig r;
        open_requester_screen(r);
        put_auto_request_texts(r);
        prepare_auto_request(r);
        AutoClick click{&r, button};
        r.exec.set_idle_hook(IdleHook{click_auto_request, &click});
        CHECK_EQ(call_auto_request(r, 0, kAutoBody0, kAutoPos, kAutoNeg, 0, 0, 0, 0),
                 button == 0 ? 1u : 0u);
        CHECK(click.clicked);
        CHECK_EQ(click.buttons, 2u);
        CHECK_EQ(IntuitionTest::requester_window(r.intuition), 0u);
    }
}

void auto_request_without_a_positive_button_only_has_the_negative() {
    GfxRig r;
    open_requester_screen(r);
    r.str(kAutoBodyText0, "body");
    r.str(kAutoNegText, "Cancel");
    put_auto_itext(r, kAutoBody0, 0, 0, kAutoBodyText0);
    put_auto_itext(r, kAutoNeg, 0, 0, kAutoNegText);
    prepare_auto_request(r);
    AutoClick click{&r, 0};
    r.exec.set_idle_hook(IdleHook{click_auto_request, &click});
    CHECK_EQ(call_auto_request(r, 0, kAutoBody0, 0, kAutoNeg, 0, 0, 0, 0), 0u);
    CHECK(click.clicked);
    CHECK_EQ(click.buttons, 1u);
}

void auto_request_uses_the_windows_screen_and_the_default_one() {
    {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        r.str(kWinTitle, "Ref");
        put_new_window(r, kNewWindow, 50, 60, 100, 60, 0, kWinTitle, screen, CUSTOMSCREEN);
        const u32 reference = open_win(r, kNewWindow);
        CHECK(reference != 0);
        put_auto_request_texts(r);
        prepare_auto_request(r);
        AutoClick on_window{&r, 0};
        r.exec.set_idle_hook(IdleHook{click_auto_request, &on_window});
        CHECK_EQ(call_auto_request(r, reference, kAutoBody0, kAutoPos, kAutoNeg, 0, 0, 0, 0),
                 1u);
        CHECK_EQ(on_window.screen, screen);
        CHECK(on_window.title == "Ref");
        CHECK_EQ(on_window.left, (640 - on_window.width) / 2);
        CHECK_EQ(on_window.top, (400 - on_window.height) / 2);
    }
    {
        GfxRig r;
        const u32 screen = open_requester_screen(r);
        put_auto_request_texts(r);
        prepare_auto_request(r);
        AutoClick on_default{&r, 0};
        r.exec.set_idle_hook(IdleHook{click_auto_request, &on_default});
        CHECK_EQ(call_auto_request(r, 0, kAutoBody0, kAutoPos, kAutoNeg, 0, 0, 0, 0), 1u);
        CHECK_EQ(on_default.screen, screen);
        CHECK(on_default.title == "System Request");
        CHECK_EQ(on_default.left, (640 - on_default.width) / 2);
        CHECK_EQ(on_default.top, (400 - on_default.height) / 2);
    }
}

struct AutoFlag {
    GfxRig* rig;
    u32 idcmp_class;
    bool posted = false;
};

bool post_auto_request_class(void* ctx) {
    AutoFlag& flag = *static_cast<AutoFlag*>(ctx);
    if (flag.posted) {
        return true;
    }
    const u32 window = IntuitionTest::requester_window(flag.rig->intuition);
    if (window == 0) {
        return true;
    }
    const u32 port = flag.rig->get32(window + wd_UserPort);
    flag.rig->put32(kEasyMessage + mn_ReplyPort, 0);
    flag.rig->put32(kEasyMessage + im_Class, flag.idcmp_class);
    flag.rig->put16(kEasyMessage + im_Code, 0);
    flag.rig->put16(kEasyMessage + im_MouseX, 0);
    flag.rig->put16(kEasyMessage + im_MouseY, 0);
    flag.posted = flag.rig->exec.post_message(port, kEasyMessage);
    return true;
}

void auto_request_answers_by_the_flag_class_that_came() {
    for (u32 positive = 0; positive < 2; ++positive) {
        GfxRig r;
        open_requester_screen(r);
        put_auto_request_texts(r);
        prepare_auto_request(r);
        AutoFlag flag{&r, IDCMP_RAWKEY};
        r.exec.set_idle_hook(IdleHook{post_auto_request_class, &flag});
        const u32 pos_flags = positive != 0 ? IDCMP_RAWKEY : 0;
        const u32 neg_flags = positive != 0 ? 0 : IDCMP_RAWKEY;
        CHECK_EQ(
            call_auto_request(r, 0, kAutoBody0, kAutoPos, kAutoNeg, pos_flags, neg_flags, 0, 0),
            positive);
        CHECK(flag.posted);
        CHECK_EQ(IntuitionTest::requester_window(r.intuition), 0u);
    }
}

}


// A gadgetclass subclass dispatcher in 68000 code, at kData + 0x1C00: hit
// on GM_HITTEST, counts GM_RENDER at kData + 0x1F00, stays active on
// GM_GOACTIVE, ends a release (code 0xE8) in GM_HANDLEINPUT with
// GMR_NOREUSE | GMR_VERIFY and termination 7, and stays active on other
// input. Any other method goes to the superclass, as DoSuperMethod does.
constexpr u32 kDispatcher = kData + 0x1C00;
constexpr u32 kRenders = kData + 0x1F00;

void put_dispatcher(GfxRig& r) {
    const u16 code[] = {
        0x2011,                          // move.l (a1),d0
        0x0C80, 0x0000, 0x0000, 0x6604,  // cmpi.l #GM_HITTEST,d0; bne.s
        0x7004, 0x4E75,                  // moveq #GMR_GADGETHIT,d0; rts
        0x0C80, 0x0000, 0x0001, 0x660A,  // cmpi.l #GM_RENDER,d0; bne.s
        0x52B9, static_cast<u16>(kRenders >> 16), static_cast<u16>(kRenders),  // addq.l #1
        0x7000, 0x4E75,                  // moveq #0,d0; rts
        0x0C80, 0x0000, 0x0002, 0x6604,  // cmpi.l #GM_GOACTIVE,d0; bne.s
        0x7000, 0x4E75,                  // moveq #GMR_MEACTIVE,d0; rts
        0x0C80, 0x0000, 0x0003, 0x661C,  // cmpi.l #GM_HANDLEINPUT,d0; bne.s
        0x2069, 0x0008,                  // movea.l 8(a1),a0: the event
        0x0C68, 0x00E8, 0x0006,          // cmpi.w #0xE8,6(a0): a release?
        0x6704,                          // beq.s end
        0x7000, 0x4E75,                  // moveq #GMR_MEACTIVE,d0; rts
        0x2069, 0x000C,                  // movea.l 12(a1),a0: the termination
        0x7007, 0x2080,                  // moveq #7,d0; move.l d0,(a0)
        0x700A, 0x4E75,                  // moveq #NOREUSE|VERIFY,d0; rts
        0x2068, 0x0018,                  // movea.l cl_Super(a0),a0
        0x2F28, 0x0008, 0x4E75,          // move.l h_Entry(a0),-(sp); rts
    };
    for (u32 i = 0; i < sizeof code / sizeof code[0]; ++i) {
        r.put16(kDispatcher + i * 2, code[i]);
    }
    r.put32(kRenders, 0);
    r.jit.flush();
}

void boopsi_system_classes_and_gadget_objects() {
    GfxRig r;
    hombre::Boopsi& bo = r.intuition.boopsi();
    const u32 root = bo.find_class_named("rootclass");
    const u32 gadget_class = bo.find_class_named("gadgetclass");
    CHECK(root != 0 && gadget_class != 0 && bo.find_class_named("imageclass") != 0);
    CHECK_EQ(r.get32(gadget_class + cl_Super), root);
    CHECK_EQ(r.get16(gadget_class + cl_InstOffset), 0u);
    CHECK_EQ(r.get16(gadget_class + cl_InstSize), ExtGadget_SIZEOF);
    const u32 before = r.exec.free_bytes();

    // NewObjectA by public name: the GA_ tags fill the Gadget.
    const u32 previous = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    r.str(kTitle, "gadgetclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kTitle;
    r.cpu().a[2] = r.tags(kTagList, {{GA_Left, 10}, {GA_Top, 20}, {GA_Width, 30},
                                      {GA_Height, 40}, {GA_ID, 7}, {GA_RelVerify, 1},
                                      {GA_UserData, 99}, {GA_Previous, previous},
                                      {TAG_DONE, 0}});
    const u32 g = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(g != 0);
    CHECK_EQ(r.get16(g + gg_GadgetType), GTYP_CUSTOMGADGET);
    CHECK_EQ(r.get16(g + gg_LeftEdge), 10u);
    CHECK_EQ(r.get16(g + gg_TopEdge), 20u);
    CHECK_EQ(r.get16(g + gg_Width), 30u);
    CHECK_EQ(r.get16(g + gg_Height), 40u);
    CHECK_EQ(r.get16(g + gg_GadgetID), 7u);
    CHECK_EQ(r.get16(g + gg_Activation) & GACT_RELVERIFY, GACT_RELVERIFY);
    CHECK_EQ(r.get32(g + gg_UserData), 99u);
    CHECK_EQ(r.get32(previous + gg_NextGadget), g);
    CHECK_EQ(bo.class_of(g), gadget_class);
    CHECK_EQ(r.get32(gadget_class + cl_ObjectCount), 1u);

    // GetAttr and SetAttrsA.
    r.cpu().d[0] = GA_Left;
    r.cpu().a[0] = g;
    r.cpu().a[1] = kBuffer;
    CHECK(r.result(Base::Intuition, intuition_lvo::GetAttr) != 0);
    CHECK_EQ(r.get32(kBuffer), 10u);
    r.cpu().a[0] = g;
    r.cpu().a[1] = r.tags(kTagList, {{GA_Disabled, 1}, {GA_Left, 12}, {TAG_DONE, 0}});
    CHECK(r.result(Base::Intuition, intuition_lvo::SetAttrsA) != 0);
    CHECK_EQ(r.get16(g + gg_Flags) & GFLG_DISABLED, GFLG_DISABLED);
    CHECK_EQ(r.get16(g + gg_LeftEdge), 12u);

    // DisposeObject gives its memory back.
    r.cpu().a[0] = g;
    r.call(Base::Intuition, intuition_lvo::DisposeObject);
    CHECK_EQ(r.get32(gadget_class + cl_ObjectCount), 0u);
    r.exec.raw_free(previous, Gadget_SIZEOF);
    CHECK_EQ(r.exec.free_bytes(), before);

    // An unknown class makes no object.
    r.str(kTitle, "noclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kTitle;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::NewObjectA), 0u);
}

void a_class_in_68000_code_reaches_its_superclass() {
    GfxRig r;
    put_dispatcher(r);
    hombre::Boopsi& bo = r.intuition.boopsi();
    r.str(kTitle, "testgclass");
    r.str(kTitle + 0x20, "gadgetclass");
    r.cpu().a[0] = kTitle;
    r.cpu().a[1] = kTitle + 0x20;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 8;
    r.cpu().d[1] = 0;
    const u32 cl = r.result(Base::Intuition, intuition_lvo::MakeClass);
    CHECK(cl != 0);
    CHECK_EQ(r.get16(cl + cl_InstOffset), ExtGadget_SIZEOF);
    CHECK_EQ(r.get16(cl + cl_InstSize), 8u);
    r.put32(cl + h_Entry, kDispatcher);
    CHECK_EQ(bo.find_class_named("testgclass"), 0u);
    r.cpu().a[0] = cl;
    r.call(Base::Intuition, intuition_lvo::AddClass);
    CHECK_EQ(bo.find_class_named("testgclass"), cl);

    // OM_NEW passes through the 68000 dispatcher to gadgetclass.
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kTitle;
    r.cpu().a[2] = r.tags(kTagList, {{GA_Width, 16}, {TAG_DONE, 0}});
    const u32 g = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(g != 0);
    CHECK_EQ(bo.class_of(g), cl);
    CHECK_EQ(r.get16(g + gg_GadgetType), GTYP_CUSTOMGADGET);
    CHECK_EQ(r.get16(g + gg_Width), 16u);

    // A class with objects or subclasses stays.
    r.cpu().a[0] = cl;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::FreeClass), 0u);
    r.cpu().a[0] = g;
    r.call(Base::Intuition, intuition_lvo::DisposeObject);
    r.cpu().a[0] = cl;
    r.call(Base::Intuition, intuition_lvo::RemoveClass);
    CHECK_EQ(bo.find_class_named("testgclass"), 0u);
    r.cpu().a[0] = cl;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::FreeClass), 1u);
}

// A custom gadget made by hand, not by NewObject, names a Hook in its
// MutualExclude field, and the hook draws it.
void a_custom_gadget_with_a_hook_is_drawn_by_the_hook() {
    GfxRig r;
    put_dispatcher(r);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 120, 0, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);

    constexpr u32 kHook = kData + 0x1B00;
    for (u32 i = 0; i < 20; ++i) {
        r.put8(kHook + i, 0);
    }
    r.put32(kHook + h_Entry, kDispatcher);
    put_gadget(r, kGad1, 0, 20, 20, 12, 8, 0, GACT_RELVERIFY, GTYP_CUSTOMGADGET, 0);
    r.put32(kGad1 + gg_MutualExclude, kHook);

    r.cpu().a[0] = window;
    r.cpu().a[1] = kGad1;
    r.cpu().d[0] = 0xFFFF;
    r.cpu().d[1] = 1;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::AddGList), 0u);
    r.put32(kRenders, 0);
    r.cpu().a[0] = kGad1;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
    CHECK_EQ(r.get32(kRenders), 1u);
}

void a_boopsi_gadget_draws_itself_and_takes_the_click() {
    GfxRig r;
    put_dispatcher(r);
    hombre::Boopsi& bo = r.intuition.boopsi();
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 cl = bo.make_class(0, 0, bo.gadget_class(), 0, 0);
    r.put32(cl + h_Entry, kDispatcher);
    const u32 tags = r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 20}, {GA_Width, 40},
                                       {GA_Height, 14}, {GA_RelVerify, 1}, {GA_Immediate, 1},
                                       {TAG_DONE, 0}});
    const u32 g = bo.new_object(cl, 0, tags);
    CHECK(g != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP | IDCMP_GADGETDOWN);
    r.put32(kNewWindow + nw_FirstGadget, g);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);
    // Drawn with the window.
    CHECK(r.get32(kRenders) >= 1u);

    // The press: GM_HITTEST, GM_GOACTIVE and GADGETDOWN; the release:
    // GM_HANDLEINPUT ends with GADGETUP carrying the termination.
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETDOWN);
    CHECK_EQ(r.get32(msg + im_IAddress), g);
    reply_msg(r, msg);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETUP);
    CHECK_EQ(r.get16(msg + im_Code), 7u);
    CHECK_EQ(r.get32(msg + im_IAddress), g);
    reply_msg(r, msg);

    // A press beside it reaches no gadget.
    r.intuition.pointer_event(150, 120, 1, 1, 0, true);
    r.intuition.pointer_event(150, 120, 0, 0, 1, false);
    CHECK_EQ(get_msg(r, port), 0u);

    r.cpu().a[0] = window;
    r.call(Base::Intuition, intuition_lvo::CloseWindow);
    bo.dispose_object(g);
    CHECK(bo.free_class(cl));
}

// A gadget removed while the pointer holds it is let go: its release
// reaches no one, as the gadget's memory may be in use again.
void removing_the_active_custom_gadget_ends_its_input() {
    GfxRig r;
    put_dispatcher(r);
    hombre::Boopsi& bo = r.intuition.boopsi();
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 cl = bo.make_class(0, 0, bo.gadget_class(), 0, 0);
    r.put32(cl + h_Entry, kDispatcher);
    const u32 tags = r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 20}, {GA_Width, 40},
                                       {GA_Height, 14}, {GA_RelVerify, 1}, {GA_Immediate, 1},
                                       {TAG_DONE, 0}});
    const u32 g = bo.new_object(cl, 0, tags);
    CHECK(g != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP | IDCMP_GADGETDOWN);
    r.put32(kNewWindow + nw_FirstGadget, g);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    const u32 down = get_msg(r, port);
    CHECK(down != 0);
    reply_msg(r, down);

    r.cpu().a[0] = window;
    r.cpu().a[1] = g;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::RemoveGList), 0u);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    CHECK_EQ(get_msg(r, port), 0u);

    r.cpu().a[0] = window;
    r.call(Base::Intuition, intuition_lvo::CloseWindow);
    bo.dispose_object(g);
    CHECK(bo.free_class(cl));
}

// DTM_CLEARSELECTED from datatypes is outside the OM_ group and takes the
// GadgetInfo as the second long word, where the class reads it before it
// sends a GM_RENDER.
void do_gadget_method_gives_every_method_its_gadget_info() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 cl = bo.find_class_named("gadgetclass");
    const u32 gadget = bo.new_object(cl, 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    CHECK(gadget != 0);

    constexpr u32 kDtmClearSelected = 0x606;
    constexpr u32 kMessage = kData + 0x2600;
    const auto call = [&](u32 method) {
        for (u32 i = 0; i < 4; ++i) {
            r.put32(kMessage + i * 4, 0);
        }
        r.put32(kMessage, method);
        r.cpu().a[0] = gadget;
        r.cpu().a[1] = window;
        r.cpu().a[2] = 0;
        r.cpu().a[3] = kMessage;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DoGadgetMethodA), ExitReason::Halt);
    };

    call(kDtmClearSelected);
    CHECK(r.get32(kMessage + 4) != 0);
    CHECK_EQ(r.get32(kMessage + 8), 0u);
    call(GM_RENDER);
    CHECK(r.get32(kMessage + 4) != 0);
    CHECK_EQ(r.get32(kMessage + 8), 0u);
    call(OM_SET);
    CHECK_EQ(r.get32(kMessage + 4), 0u);
    CHECK(r.get32(kMessage + 8) != 0);
    call(OM_UPDATE);
    CHECK_EQ(r.get32(kMessage + 4), 0u);
    CHECK(r.get32(kMessage + 8) != 0);

    bo.dispose_object(gadget);
}

// The month in Time preferences sets JAM1 for its days and never puts it
// back, and the program then relies on the window's JAM2.
void a_gadgets_rastport_is_not_the_windows() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 window_rp = r.get32(window + wd_RPort);
    r.put8(window_rp + rp_FgPen, 3);
    r.put8(window_rp + rp_DrawMode, JAM2);
    r.intuition.free_gadget_info(r.intuition.make_gadget_info(window));
    const u32 before = r.exec.free_bytes();

    const u32 info = r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    r.cpu().a[0] = info;
    const u32 rp = r.result(Base::Intuition, intuition_lvo::ObtainGIRPort);
    CHECK(rp != 0 && rp != window_rp);
    CHECK_EQ(r.get32(rp + rp_Layer), r.get32(window_rp + rp_Layer));
    CHECK_EQ(r.get32(rp + rp_BitMap), r.get32(window_rp + rp_BitMap));
    CHECK_EQ(r.get32(rp + rp_Font), r.get32(window_rp + rp_Font));
    CHECK_EQ(r.get8(rp + rp_DrawMode), JAM2);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = JAM1;
    r.call(Base::Graphics, graphics_lvo::SetDrMd);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 2;
    r.call(Base::Graphics, graphics_lvo::SetAPen);
    r.cpu().a[0] = rp;
    r.call(Base::Intuition, intuition_lvo::ReleaseGIRPort);
    CHECK_EQ(r.get8(window_rp + rp_DrawMode), JAM2);
    CHECK_EQ(r.get8(window_rp + rp_FgPen), 3u);
    r.intuition.free_gadget_info(info);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void a_boopsi_notify_posts_idcmpupdate() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_IDCMPUPDATE);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    const u32 source = GA_Dummy + 0x200;
    const u32 renamed = GA_Dummy + 0x201;
    const u32 map = r.tags(kTagList, {{source, renamed}, {TAG_DONE, 0}});
    const u32 cl = bo.find_class_named("gadgetclass");
    const u32 g = bo.new_object(cl, 0,
                                r.tags(kTagList + 0x40,
                                       {{GA_ID, 42}, {ICA_TARGET, ICTARGET_IDCMP},
                                        {ICA_MAP, map}, {TAG_DONE, 0}}));
    CHECK(g != 0);
    CHECK_EQ(r.get16(g + gg_GadgetID), 42u);

    // OM_GET answers the notification attributes.
    CHECK(bo.get_attr(ICA_TARGET, g, kBuffer) != 0);
    CHECK_EQ(r.get32(kBuffer), ICTARGET_IDCMP);
    CHECK(bo.get_attr(ICA_MAP, g, kBuffer) != 0);
    CHECK_EQ(r.get32(kBuffer), map);

    // The screen's DrawInfo, made on its first use, stays: count from after.
    const u32 info = r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    const u32 before = r.exec.free_bytes();
    const u32 attrs = r.tags(kTagList + 0x80, {{source, 7}, {TAG_DONE, 0}});
    const u32 notify[] = {OM_NOTIFY, attrs, info, 0};
    bo.send(bo.class_of(g), g, notify, 4);

    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_IDCMPUPDATE);
    CHECK_EQ(r.get16(msg + im_Code), 0u);
    const u32 list = r.get32(msg + im_IAddress);
    CHECK(list != 0);
    CHECK_EQ(r.get32(list), renamed);
    CHECK_EQ(r.get32(list + 4), 7u);
    CHECK_EQ(r.get32(list + 8), GA_ID);
    CHECK_EQ(r.get32(list + 12), 42u);
    CHECK_EQ(r.get32(list + 16), TAG_DONE);
    reply_msg(r, msg);
    CHECK_EQ(r.exec.free_bytes(), before);
    r.intuition.free_gadget_info(info);

    bo.dispose_object(g);
}

void a_boopsi_notify_without_idcmpupdate_is_dropped() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    const u32 cl = bo.find_class_named("gadgetclass");
    const u32 g = bo.new_object(
        cl, 0, r.tags(kTagList, {{ICA_TARGET, ICTARGET_IDCMP}, {TAG_DONE, 0}}));
    CHECK(g != 0);

    // The screen's DrawInfo, made on its first use, stays: make it first.
    r.cpu().a[0] = r.get32(window + wd_WScreen);
    CHECK(r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo) != 0);
    const u32 before = r.exec.free_bytes();
    const u32 info = r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    const u32 attrs = r.tags(kTagList + 0x40, {{GA_Width, 9}, {TAG_DONE, 0}});
    const u32 notify[] = {OM_NOTIFY, attrs, info, 0};
    bo.send(bo.class_of(g), g, notify, 4);
    r.intuition.free_gadget_info(info);

    CHECK_EQ(get_msg(r, port), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);

    bo.dispose_object(g);
}

void a_boopsi_notify_chains_through_an_object_target() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_IDCMPUPDATE);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);

    const u32 cl = bo.find_class_named("gadgetclass");
    const u32 target = bo.new_object(
        cl, 0, r.tags(kTagList, {{ICA_TARGET, ICTARGET_IDCMP}, {TAG_DONE, 0}}));
    CHECK(target != 0);
    const u32 source = GA_Dummy + 0x200;
    const u32 map = r.tags(kTagList + 0x40, {{source, GA_Width}, {TAG_DONE, 0}});
    const u32 changed = bo.new_object(
        cl, 0, r.tags(kTagList + 0x80,
                      {{GA_ID, 42}, {ICA_TARGET, target}, {ICA_MAP, map}, {TAG_DONE, 0}}));
    CHECK(changed != 0);
    CHECK_EQ(r.get16(target + gg_Width), 0u);

    // The screen's DrawInfo, made on its first use, stays: make it first.
    r.cpu().a[0] = r.get32(window + wd_WScreen);
    CHECK(r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo) != 0);
    const u32 before = r.exec.free_bytes();
    const u32 info = r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    const u32 attrs = r.tags(kTagList + 0xC0, {{source, 7}, {TAG_DONE, 0}});
    const u32 notify[] = {OM_NOTIFY, attrs, info, 0};
    bo.send(bo.class_of(changed), changed, notify, 4);
    r.intuition.free_gadget_info(info);

    // The target took the OM_UPDATE as an attribute change.
    CHECK_EQ(r.get16(target + gg_Width), 7u);

    // And passed it on to the window as an IDCMPUPDATE.
    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_IDCMPUPDATE);
    const u32 list = r.get32(msg + im_IAddress);
    CHECK(list != 0);
    CHECK_EQ(r.get32(list), GA_Width);
    CHECK_EQ(r.get32(list + 4), 7u);
    CHECK_EQ(r.get32(list + 8), GA_ID);
    CHECK_EQ(r.get32(list + 12), 42u);
    CHECK_EQ(r.get32(list + 16), TAG_DONE);
    reply_msg(r, msg);
    CHECK_EQ(r.exec.free_bytes(), before);

    bo.dispose_object(changed);
    bo.dispose_object(target);
}

void sysiclass_sizes_and_lifecycle() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 sysi = bo.find_class_named("sysiclass");
    const u32 image_class = bo.find_class_named("imageclass");
    CHECK(sysi != 0 && image_class != 0);
    CHECK_EQ(r.get32(sysi + cl_Super), image_class);
    const u32 before = r.exec.free_bytes();
    r.str(kTitle, "sysiclass");

    // CLOSEIMAGE at the default MEDRES size.
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kTitle;
    r.cpu().a[2] = r.tags(kTagList, {{SYSIA_Which, CLOSEIMAGE}, {TAG_DONE, 0}});
    const u32 close = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(close != 0);
    CHECK_EQ(r.get16(close + img_Width), 20u);
    CHECK_EQ(r.get16(close + img_Height), 11u);
    r.cpu().a[0] = close;
    r.call(Base::Intuition, intuition_lvo::DisposeObject);

    // A reference font of 8 sets the height of AMIGAKEY to 8 and of the
    // others to 11.
    r.put16(kBuffer + 20, 8);
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kTitle;
    r.cpu().a[2] = r.tags(kTagList, {{SYSIA_Which, AMIGAKEY},
                                    {SYSIA_ReferenceFont, kBuffer}, {TAG_DONE, 0}});
    const u32 amiga = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(amiga != 0);
    CHECK_EQ(r.get16(amiga + img_Width), 23u);
    CHECK_EQ(r.get16(amiga + img_Height), 8u);

    r.cpu().a[0] = 0;
    r.cpu().a[1] = kTitle;
    r.cpu().a[2] = r.tags(kTagList, {{SYSIA_Which, DEPTHIMAGE},
                                    {SYSIA_ReferenceFont, kBuffer}, {TAG_DONE, 0}});
    const u32 depth = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(depth != 0);
    CHECK_EQ(r.get16(depth + img_Width), 23u);
    CHECK_EQ(r.get16(depth + img_Height), 11u);

    // The size gadget and the arrows keep the size of the borders they sit
    // in whatever the reference font.
    r.put16(kBuffer + 20, 15);
    struct BorderSized {
        u32 which;
        u32 height;
    };
    const BorderSized border_sized[] = {
        {SIZEIMAGE, 14}, {UPIMAGE, 11}, {DOWNIMAGE, 11}, {LEFTIMAGE, 14}, {RIGHTIMAGE, 14}};
    for (const BorderSized& sized : border_sized) {
        r.cpu().a[0] = 0;
        r.cpu().a[1] = kTitle;
        r.cpu().a[2] = r.tags(kTagList, {{SYSIA_Which, sized.which},
                                        {SYSIA_ReferenceFont, kBuffer}, {TAG_DONE, 0}});
        const u32 image = r.result(Base::Intuition, intuition_lvo::NewObjectA);
        CHECK(image != 0);
        CHECK_EQ(r.get16(image + img_Height), sized.height);
        r.cpu().a[0] = image;
        r.call(Base::Intuition, intuition_lvo::DisposeObject);
    }

    r.cpu().a[0] = amiga;
    r.call(Base::Intuition, intuition_lvo::DisposeObject);
    r.cpu().a[0] = depth;
    r.call(Base::Intuition, intuition_lvo::DisposeObject);

    // An unknown Which makes no object and leaves none behind.
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kTitle;
    r.cpu().a[2] = r.tags(kTagList, {{SYSIA_Which, 0x7FFF}, {TAG_DONE, 0}});
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::NewObjectA), 0u);
    CHECK_EQ(r.get32(sysi + cl_ObjectCount), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void draw_image_state_draws_a_sysiclass_image() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 sysi = bo.find_class_named("sysiclass");
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    const u32 image = bo.new_object(
        sysi, 0, r.tags(kTagList, {{SYSIA_Which, CLOSEIMAGE}, {TAG_DONE, 0}}));
    CHECK(image != 0);
    const i32 left = 30;
    const i32 top = 20;
    const i32 right = left + 19;
    const i32 bottom = top + 10;
    const u32 bitmap = r.get32(rp + rp_BitMap);
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    const u32 rows = r.get16(bitmap + bm_Rows);

    const std::vector<u8> before = window_planes(r, window);
    draw_image_state_at(r, rp, image, left, top, IDS_NORMAL);
    const std::vector<u8> normal = window_planes(r, window);
    CHECK(normal != before);
    CHECK(changed_only_inside(before, normal, bpr, rows, left, top, right, bottom));

    draw_image_state_at(r, rp, image, left, top, IDS_SELECTED);
    const std::vector<u8> selected = window_planes(r, window);
    CHECK(selected != normal);
    CHECK(changed_only_inside(before, selected, bpr, rows, left, top, right, bottom));

    // The caller's pens and draw mode survive the image.
    r.put8(rp + rp_FgPen, 3);
    r.put8(rp + rp_BgPen, 2);
    r.put8(rp + rp_DrawMode, JAM2);
    draw_image_state_at(r, rp, image, left, top, IDS_NORMAL);
    CHECK_EQ(r.get8(rp + rp_FgPen), 3u);
    CHECK_EQ(r.get8(rp + rp_BgPen), 2u);
    CHECK_EQ(r.get8(rp + rp_DrawMode), static_cast<u32>(JAM2));

    bo.dispose_object(image);
}

// frameiclass, which amigaguide.datatype makes by name: a bevelled box,
// light on top and left unless recessed or selected, its inside filled
// unless IA_EdgesOnly; IM_FRAMEBOX puts a frame around a box.
void frameiclass_draws_a_bevel_and_frames_a_box() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 frame_class = bo.find_class_named("frameiclass");
    CHECK(frame_class != 0);
    CHECK_EQ(r.get32(frame_class + cl_Super), bo.find_class_named("imageclass"));
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    // The pens of no DrawInfo.
    const u32 shine = 2;
    const u32 shadow = 1;
    const u32 fill = 3;
    const u32 background = 0;
    const i32 left = 40;
    const i32 top = 30;
    // The screen makes its DrawInfo once, for the first image drawn.
    r.cpu().a[0] = r.get32(window + wd_WScreen);
    CHECK(r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo) != 0);
    const u32 before = r.exec.free_bytes();
    const auto pixel = [&r, window, left, top](i32 x, i32 y) {
        return window_pixel(r, window, left + x, top + y);
    };

    r.str(kTitle, "frameiclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kTitle;
    r.cpu().a[2] = r.tags(kTagList, {{IA_Width, 30}, {IA_Height, 12}, {TAG_DONE, 0}});
    const u32 frame = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(frame != 0);
    CHECK_EQ(r.get16(frame + img_Width), 30u);
    CHECK_EQ(r.get16(frame + img_Height), 12u);

    draw_image_state_at(r, rp, frame, left, top, IDS_SELECTED);
    CHECK_EQ(pixel(0, 0), shadow);
    CHECK_EQ(pixel(0, 10), shadow);
    // Where light and dark meet the frame leaves the corner alone.
    CHECK_EQ(pixel(0, 11), background);
    CHECK_EQ(pixel(29, 0), background);
    CHECK_EQ(pixel(29, 11), shine);
    CHECK_EQ(pixel(29, 1), shine);
    CHECK_EQ(pixel(15, 6), fill);

    draw_image_state_at(r, rp, frame, left, top, IDS_NORMAL);
    CHECK_EQ(pixel(0, 0), shine);
    CHECK_EQ(pixel(15, 0), shine);
    CHECK_EQ(pixel(0, 6), shine);
    CHECK_EQ(pixel(29, 6), shadow);
    CHECK_EQ(pixel(15, 11), shadow);
    CHECK_EQ(pixel(1, 1), background);
    CHECK_EQ(pixel(15, 6), background);
    // Nothing outside the box.
    CHECK_EQ(pixel(-1, -1), background);
    CHECK_EQ(pixel(30, 12), background);

    // Recessed, and only the edges: the inside keeps what was there.
    draw_image_state_at(r, rp, frame, left, top, IDS_SELECTED);
    const u32 set[] = {OM_SET, r.tags(kTagList, {{IA_Recessed, 1}, {IA_EdgesOnly, 1},
                                                  {TAG_DONE, 0}}), 0};
    bo.send(bo.class_of(frame), frame, set, 3);
    draw_image_state_at(r, rp, frame, left, top, IDS_NORMAL);
    CHECK_EQ(pixel(0, 0), shadow);
    CHECK_EQ(pixel(29, 11), shine);
    CHECK_EQ(pixel(15, 6), fill);

    // A box of 20 by 8 at 10,10 gets a frame of its edges and a pixel of
    // space around it; FRAMEF_SPECIFY keeps the frame's own size and
    // centres the box in it.
    r.put16(kBuffer + 0, 10);
    r.put16(kBuffer + 2, 10);
    r.put16(kBuffer + 4, 20);
    r.put16(kBuffer + 6, 8);
    const u32 framebox[] = {IM_FRAMEBOX, kBuffer, kBuffer + 8, 0, 0};
    CHECK_EQ(bo.send(bo.class_of(frame), frame, framebox, 5), 1u);
    CHECK_EQ(r.get16(kBuffer + 8), 8u);
    CHECK_EQ(r.get16(kBuffer + 10), 8u);
    CHECK_EQ(r.get16(kBuffer + 12), 24u);
    CHECK_EQ(r.get16(kBuffer + 14), 12u);
    r.put16(kBuffer + 12, 40);
    r.put16(kBuffer + 14, 20);
    const u32 specify[] = {IM_FRAMEBOX, kBuffer, kBuffer + 8, 0, FRAMEF_SPECIFY};
    CHECK_EQ(bo.send(bo.class_of(frame), frame, specify, 5), 1u);
    CHECK_EQ(r.get16(kBuffer + 8), 0u);
    CHECK_EQ(r.get16(kBuffer + 10), 4u);
    CHECK_EQ(r.get16(kBuffer + 12), 40u);
    CHECK_EQ(r.get16(kBuffer + 14), 20u);
    bo.dispose_object(frame);

    // A button frame has sides two pixels wide, and as much space inside.
    const u32 button = bo.new_object(
        frame_class, 0,
        r.tags(kTagList, {{IA_FrameType, FRAME_BUTTON}, {IA_Width, 30}, {IA_Height, 12},
                          {TAG_DONE, 0}}));
    CHECK(button != 0);
    CHECK(bo.get_attr(IA_FrameType, button, kBuffer + 16) != 0);
    CHECK_EQ(r.get32(kBuffer + 16), FRAME_BUTTON);
    draw_image_state_at(r, rp, button, left, top, IDS_NORMAL);
    CHECK_EQ(pixel(1, 6), shine);
    CHECK_EQ(pixel(28, 6), shadow);
    CHECK_EQ(pixel(2, 6), background);
    r.put16(kBuffer + 12, 0);
    const u32 button_box[] = {IM_FRAMEBOX, kBuffer, kBuffer + 8, 0, 0};
    CHECK_EQ(bo.send(bo.class_of(button), button, button_box, 5), 1u);
    CHECK_EQ(r.get16(kBuffer + 8), 6u);
    CHECK_EQ(r.get16(kBuffer + 12), 28u);
    bo.dispose_object(button);

    CHECK_EQ(r.get32(frame_class + cl_ObjectCount), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
}

// A program that draws a window frame of its own lays the border images
// over the frame's lines, so each image has to carry the stretch it covers:
// light along its top and left, dark along its bottom and right.
void border_images_carry_the_frame_lines_they_cover() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 sysi = bo.find_class_named("sysiclass");
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    // The pens of no DrawInfo.
    const u32 shine = 2;
    const u32 shadow = 1;
    const u32 fill = 3;
    const u32 background = 0;
    const i32 left = 40;
    const i32 top = 30;
    // True when every pixel from (x0, y0) to (x1, y1) of the image has pen.
    const auto all = [&r, window, left, top](i32 x0, i32 y0, i32 x1, i32 y1, u32 pen) {
        for (i32 y = y0; y <= y1; ++y) {
            for (i32 x = x0; x <= x1; ++x) {
                if (window_pixel(r, window, left + x, top + y) != pen) {
                    return false;
                }
            }
        }
        return true;
    };
    const auto draw = [&r, &bo, sysi, rp, left, top](u32 which, u32 state) {
        const u32 image =
            bo.new_object(sysi, 0, r.tags(kTagList, {{SYSIA_Which, which}, {TAG_DONE, 0}}));
        CHECK(image != 0);
        draw_image_state_at(r, rp, image, left, top, state);
        bo.dispose_object(image);
    };

    // An arrow of the right border, 14 by 11: the sunken box's light line
    // down its left, the window's dark edge down its right.
    for (const u32 which : {UPIMAGE, DOWNIMAGE}) {
        draw(which, IDS_NORMAL);
        CHECK(all(0, 0, 0, 10, shine));
        CHECK(all(0, 0, 12, 0, shine));
        CHECK(all(13, 0, 13, 10, shadow));
        CHECK(all(1, 10, 13, 10, shadow));
        CHECK_EQ(window_pixel(r, window, left + 1, top + 1), fill);
    }
    // In an inactive window the lines stay and the face is the background.
    draw(UPIMAGE, IDS_INACTIVENORMAL);
    CHECK(all(0, 0, 0, 10, shine));
    CHECK(all(13, 0, 13, 10, shadow));
    CHECK_EQ(window_pixel(r, window, left + 1, top + 1), background);

    // The size gadget, 14 by 14, in the window's corner: both of the
    // window's dark edges run through it.
    draw(SIZEIMAGE, IDS_NORMAL);
    CHECK(all(0, 0, 0, 12, shine));
    CHECK(all(0, 0, 12, 0, shine));
    CHECK(all(13, 0, 13, 13, shadow));
    CHECK(all(0, 13, 13, 13, shadow));

    // An arrow of the bottom border, 16 by 14: light along its top, the
    // window's dark edge along its bottom.
    for (const u32 which : {LEFTIMAGE, RIGHTIMAGE}) {
        draw(which, IDS_NORMAL);
        CHECK(all(0, 0, 15, 0, shine));
        CHECK(all(0, 0, 0, 12, shine));
        CHECK(all(0, 13, 15, 13, shadow));
        CHECK(all(15, 1, 15, 13, shadow));
    }

    // The close gadget, 20 by 11, is a raised button: the window's light
    // edges along its top and left, the title bar's dark line along its
    // bottom and a dark edge on its right, before the light line that
    // starts the title.
    draw(CLOSEIMAGE, IDS_NORMAL);
    CHECK(all(0, 0, 19, 0, shine));
    CHECK(all(0, 0, 0, 10, shine));
    CHECK(all(1, 10, 19, 10, shadow));
    CHECK(all(18, 1, 18, 10, shadow));
    CHECK(all(19, 0, 19, 9, shine));
    // Its glyph is a square of 7 by 5 etched into the face: dark along the
    // top and left, light along the bottom and right, the face inside and
    // around it.
    const auto close_glyph = [&all, shine, shadow](u32 face) {
        return all(6, 3, 11, 3, shadow) && all(6, 3, 6, 7, shadow) &&
               all(12, 3, 12, 7, shine) && all(7, 7, 12, 7, shine) && all(7, 4, 11, 6, face) &&
               all(1, 1, 5, 9, face) && all(13, 1, 17, 9, face) && all(6, 1, 12, 2, face) &&
               all(6, 8, 12, 9, face);
    };
    CHECK(close_glyph(fill));
    // Held down its edges swap their pens; the title's light line and the
    // glyph stay.
    draw(CLOSEIMAGE, IDS_SELECTED);
    CHECK(all(0, 0, 18, 0, shadow));
    CHECK(all(0, 0, 0, 10, shadow));
    CHECK(all(1, 10, 17, 10, shine));
    CHECK(all(18, 1, 18, 10, shine));
    CHECK(all(19, 0, 19, 9, shine));
    CHECK_EQ(window_pixel(r, window, left + 19, top + 10), shadow);
    CHECK(close_glyph(fill));
    // In an inactive window the face is the background.
    draw(CLOSEIMAGE, IDS_INACTIVENORMAL);
    CHECK(all(18, 1, 18, 10, shadow));
    CHECK(close_glyph(background));

    // The depth and zoom gadgets, 23 by 11, start with the dark line that
    // ends the gadget on their left, and a raised button follows. Only the
    // depth gadget's right edge is the window's, dark to the top. Held
    // down, the button's edges swap their pens and the first line stays.
    for (const u32 which : {ZOOMIMAGE, DEPTHIMAGE}) {
        draw(which, IDS_NORMAL);
        CHECK(all(0, 0, 21, 0, shine));
        CHECK(all(0, 1, 0, 10, shadow));
        CHECK(all(1, 1, 1, 9, shine));
        CHECK(all(0, 10, 22, 10, shadow));
        CHECK(all(22, 1, 22, 10, shadow));
        CHECK_EQ(window_pixel(r, window, left + 22, top), which == DEPTHIMAGE ? shadow : shine);
        CHECK(all(2, 1, 7, 9, fill));
        CHECK(all(15, 1, 21, 9, fill));
        draw(which, IDS_SELECTED);
        CHECK(all(1, 0, 21, 0, shadow));
        CHECK(all(0, 1, 0, 10, shadow));
        CHECK(all(1, 1, 1, 9, shadow));
        CHECK(all(2, 10, 21, 10, shine));
        CHECK(all(22, 1, 22, 10, shine));
    }
    // The zoom glyph is a square of 7 by 7 etched like the close gadget's,
    // with a small light sheet outlined in the dark pen in its top left
    // corner.
    for (const u32 state : {IDS_NORMAL, IDS_INACTIVENORMAL}) {
        const u32 face = state == IDS_NORMAL ? fill : background;
        draw(ZOOMIMAGE, state);
        CHECK(all(8, 2, 13, 2, shadow));
        CHECK(all(8, 2, 8, 8, shadow));
        CHECK(all(14, 2, 14, 8, shine));
        CHECK(all(9, 8, 14, 8, shine));
        CHECK(all(11, 2, 11, 5, shadow));
        CHECK(all(8, 5, 11, 5, shadow));
        CHECK(all(9, 3, 10, 4, shine));
        CHECK(all(12, 3, 13, 7, face));
        CHECK(all(9, 6, 13, 7, face));
    }
    // The depth glyph is two sheets of 5 by 5 on the face: a dark outline
    // at the back and a light one in front, lower and to the right, which
    // covers the corner of the first.
    for (const u32 state : {IDS_NORMAL, IDS_INACTIVENORMAL}) {
        const u32 face = state == IDS_NORMAL ? fill : background;
        draw(DEPTHIMAGE, state);
        CHECK(all(8, 2, 12, 2, shadow));
        CHECK(all(8, 2, 8, 6, shadow));
        CHECK(all(12, 2, 12, 3, shadow));
        CHECK(all(8, 6, 9, 6, shadow));
        CHECK(all(9, 3, 11, 3, face));
        CHECK(all(9, 4, 9, 5, face));
        CHECK(all(10, 4, 14, 4, shine));
        CHECK(all(10, 8, 14, 8, shine));
        CHECK(all(10, 4, 10, 8, shine));
        CHECK(all(14, 4, 14, 8, shine));
        CHECK(all(11, 5, 13, 7, face));
        CHECK(all(13, 2, 14, 3, face));
        CHECK(all(8, 7, 9, 8, face));
    }

    // The screen's depth gadget takes the screen bar's pens: a line of the
    // detail pen down its left and the bar's trim line along its bottom.
    // Its sheets are both outlined in the detail pen: a background one
    // behind a light one.
    const u32 bar_detail = 1;
    const u32 bar_block = 2;
    const u32 bar_trim = 1;
    draw(SDEPTHIMAGE, IDS_NORMAL);
    CHECK(all(0, 0, 0, 10, bar_detail));
    CHECK(all(0, 10, 22, 10, bar_trim));
    CHECK(all(1, 0, 22, 0, bar_block));
    CHECK(all(8, 1, 12, 1, bar_detail));
    CHECK(all(9, 2, 11, 2, background));
    CHECK(all(10, 3, 14, 3, bar_detail));
    CHECK(all(10, 7, 14, 7, bar_detail));
    CHECK(all(11, 4, 13, 6, shine));
}

// An IntuiText is measured and printed in the font its ITextFont names:
// hasklig 13, with cells of 7. Without one IntuiTextLength measures the
// default font and PrintIText draws in the RastPort's.
void intuitext_is_measured_and_printed_in_its_font() {
    GfxRig r;
    const u32 hasklig13 = font_address(r, 13);
    const u32 baseline = r.get16(hasklig13 + tf_Baseline);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 it = kBuffer + 0x100;
    r.str(kTitle, "Hello");
    r.put8(it, 1);
    r.put8(it + 1, 0);
    r.put8(it + 2, JAM1);
    r.put16(it + 4, 0);
    r.put16(it + 6, 0);
    r.put32(it + 8, kBuffer);
    r.put32(it + 12, kTitle);
    r.put32(it + 16, 0);
    r.cpu().a[0] = it;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::IntuiTextLength), 35u);

    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const auto inked = [&](i32 x0, i32 y0, i32 x1, i32 y1) {
        u32 count = 0;
        for (i32 y = y0; y <= y1; ++y) {
            for (i32 x = x0; x <= x1; ++x) {
                count += window_pixel(r, window, x, y) == 1 ? 1 : 0;
            }
        }
        return count;
    };
    const auto print = [&](i32 left, i32 top) {
        r.cpu().a[0] = r.get32(window + wd_RPort);
        r.cpu().a[1] = it;
        r.cpu().d[0] = static_cast<u32>(left);
        r.cpu().d[1] = static_cast<u32>(top);
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::PrintIText), ExitReason::Halt);
    };
    // The letters stand on the font's baseline, below topaz's eight rows.
    print(10, 30);
    CHECK(inked(10, 30 + static_cast<i32>(baseline), 44, 30 + static_cast<i32>(baseline)) != 0);
    CHECK_EQ(inked(45, 30, 60, 42), 0u);
    CHECK(baseline > 7);

    // No font of its own: the RastPort's topaz, and the default font's
    // width.
    r.put32(it + 8, 0);
    print(10, 60);
    CHECK(inked(10, 60, 49, 67) != 0);
    CHECK_EQ(inked(10, 68, 60, 72), 0u);
    r.cpu().a[0] = it;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::IntuiTextLength), 40u);
    const u32 size = put_font_prefs(r, kIPrefs, "hasklig.font", 13, 0);
    set_iprefs(r, kIPrefs, size, 2);
    r.cpu().a[0] = it;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::IntuiTextLength), 35u);
}

// An IntuiText whose ITextFont asks for styles the font lacks is drawn in
// them, and in no style of the RastPort's; one that names no font is drawn
// in the RastPort's styles. As on AmigaOS 3.1, the RastPort's stay as they
// were, and italics lean the top row three pixels over the last.
void intuitext_is_printed_in_its_styles() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    const u32 it = kBuffer + 0x100;
    r.str(kTitle, "H");
    r.str(kTitle + 0x40, "topaz.font");
    r.put32(kBuffer, kTitle + 0x40);
    r.put16(kBuffer + ta_YSize, 8);
    r.put8(it, 1);
    r.put8(it + 1, 0);
    r.put8(it + 2, JAM1);
    r.put16(it + 4, 0);
    r.put16(it + 6, 0);
    r.put32(it + 12, kTitle);
    r.put32(it + 16, 0);
    i32 top = 24;
    struct Row {
        i32 first = 0;
        i32 count = 0;
    };
    const auto row_of = [&](i32 y) {
        Row row;
        for (i32 x = 39; x >= 10; --x) {
            if (window_pixel(r, window, x, y) == 1) {
                row.first = x;
                ++row.count;
            }
        }
        return row;
    };
    struct Look {
        i32 lean;
        i32 ink;
        bool underlined;
    };
    const auto look = [&](bool own_font, u32 own, u32 rastports) {
        r.put32(it + 8, own_font ? kBuffer : 0);
        r.put8(kBuffer + ta_Style, own);
        r.put8(rp + rp_AlgoStyle, rastports);
        r.cpu().a[0] = rp;
        r.cpu().a[1] = it;
        r.cpu().d[0] = 20;
        r.cpu().d[1] = static_cast<u32>(top);
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::PrintIText), ExitReason::Halt);
        CHECK_EQ(r.get8(rp + rp_AlgoStyle), rastports);
        const Look seen{row_of(top).first - row_of(top + 6).first, row_of(top).count,
                        row_of(top + 7).count != 0};
        top += 9;
        return seen;
    };
    const Look plain = look(true, 0, 0);
    CHECK_EQ(plain.lean, 0);
    CHECK(plain.ink != 0);
    CHECK(!plain.underlined);
    CHECK_EQ(look(true, FSF_ITALIC, 0).lean, 3);
    CHECK(look(true, FSF_BOLD, 0).ink > plain.ink);
    CHECK(look(true, FSF_UNDERLINED, 0).underlined);
    const Look bold = look(true, FSF_BOLD, FSF_ITALIC);
    CHECK_EQ(bold.lean, 0);
    CHECK(bold.ink > plain.ink);
    CHECK_EQ(look(true, 0, FSF_ITALIC).lean, 0);
    CHECK_EQ(look(false, 0, FSF_ITALIC).lean, 3);
}

// However many Borders, IntuiTexts or Images a program chains, all are
// drawn, and a chain that loops back ends.
void long_chains_are_drawn_to_their_end() {
    constexpr u32 kLinks = 100;
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 300, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const auto draw = [&](u32 lvo, u32 first, u32 top) {
        r.cpu().a[0] = r.get32(window + wd_RPort);
        r.cpu().a[1] = first;
        r.cpu().d[0] = 20;
        r.cpu().d[1] = top;
        CHECK_EQ(r.call(Base::Intuition, lvo), ExitReason::Halt);
    };
    const auto marks = [&](i32 y) {
        u32 count = 0;
        for (u32 i = 0; i < kLinks; ++i) {
            count += window_pixel(r, window, 20 + 2 * static_cast<i32>(i), y) == 1 ? 1 : 0;
        }
        return count;
    };
    constexpr u32 kLinkBytes = 20;
    const u32 links = r.exec.raw_alloc(kLinks * kLinkBytes, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(links != 0);
    const u32 points = kBuffer;
    r.put32(points, 0);
    for (const bool looped : {false, true}) {
        const i32 y = looped ? 50 : 20;
        const auto next_of = [&](u32 i) {
            return i + 1 < kLinks ? links + (i + 1) * kLinkBytes : (looped ? links : 0);
        };
        for (u32 i = 0; i < kLinks; ++i) {
            const u32 at = links + i * kLinkBytes;
            r.put16(at, 2 * i);
            r.put16(at + 2, 0);
            r.put8(at + 4, 1);
            r.put8(at + 5, 0);
            r.put8(at + 6, JAM1);
            r.put8(at + 7, 1);
            r.put32(at + 8, points);
            r.put32(at + 12, next_of(i));
        }
        draw(intuition_lvo::DrawBorder, links, static_cast<u32>(y));
        CHECK_EQ(marks(y), kLinks);
        for (u32 i = 0; i < kLinks; ++i) {
            put_image(r, links + i * kLinkBytes, 2 * static_cast<i32>(i), 0, 1, 1, 0, 0, 0, 1,
                      next_of(i));
        }
        draw(intuition_lvo::DrawImage, links, static_cast<u32>(y + 5));
        CHECK_EQ(marks(y + 5), kLinks);
        r.str(kTitle, "|");
        for (u32 i = 0; i < kLinks; ++i) {
            const u32 at = links + i * kLinkBytes;
            r.put32(at, 0x01000000);
            r.put16(at + 4, 2 * i);
            r.put16(at + 6, 0);
            r.put32(at + 8, 0);
            r.put32(at + 12, kTitle);
            r.put32(at + 16, next_of(i));
        }
        draw(intuition_lvo::PrintIText, links, static_cast<u32>(y + 10));
        bool last_drawn = false;
        for (u32 x = 0; x < 8; ++x) {
            const i32 at = static_cast<i32>(20 + 2 * (kLinks - 1) + x);
            last_drawn = last_drawn || window_pixel(r, window, at, y + 12) == 1;
        }
        CHECK(last_drawn);
    }
}

// PrintIText and DrawBorder leave the RastPort's pens and draw mode as they
// were. Text moves the pen past its end, a border not at all.
void intuitext_and_borders_leave_the_pens() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    const u32 it = kBuffer;
    r.str(kTitle, "Text");
    put_auto_itext(r, it, 6, 3, kTitle);
    r.put8(it, 1);
    r.put8(it + 2, JAM1);
    const u32 border = kBuffer + 0x40;
    const u32 points = kBuffer + 0x60;
    r.put32(points, 0);
    r.put16(points + 4, 20);
    r.put16(points + 6, 10);
    r.put32(border, 0);
    r.put8(border + 4, 1);
    r.put8(border + 5, 0);
    r.put8(border + 6, JAM1);
    r.put8(border + 7, 2);
    r.put32(border + 8, points);
    r.put32(border + 12, 0);
    const auto draw = [&](u32 lvo, u32 what) {
        r.put8(rp + rp_FgPen, 3);
        r.put8(rp + rp_BgPen, 2);
        r.put8(rp + rp_DrawMode, COMPLEMENT);
        r.put16(rp + rp_cp_x, 77);
        r.put16(rp + rp_cp_y, 17);
        r.cpu().a[0] = rp;
        r.cpu().a[1] = what;
        r.cpu().d[0] = 24;
        r.cpu().d[1] = 34;
        r.call(Base::Intuition, lvo);
        CHECK_EQ(r.get8(rp + rp_FgPen), 3u);
        CHECK_EQ(r.get8(rp + rp_BgPen), 2u);
        CHECK_EQ(r.get8(rp + rp_DrawMode), COMPLEMENT);
    };
    draw(intuition_lvo::PrintIText, it);
    CHECK_EQ(r.get16(rp + rp_cp_x), 24u + 6 + 4 * 8);
    CHECK_EQ(r.get16(rp + rp_cp_y), 34u + 3 + 6);
    draw(intuition_lvo::DrawBorder, border);
    CHECK_EQ(window_pixel(r, window, 24, 34), 1u);
    CHECK_EQ(window_pixel(r, window, 44, 44), 1u);
    CHECK_EQ(r.get16(rp + rp_cp_x), 77u);
    CHECK_EQ(r.get16(rp + rp_cp_y), 17u);
}

void intuitext_borders_and_blocking_requests() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    // IntuiTextLength: 8 pixels a character of topaz.
    const u32 it = kBuffer;
    r.str(kTitle, "Hello");
    r.put32(it + 12, kTitle);
    r.put32(it + 16, 0);
    r.cpu().a[0] = it;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::IntuiTextLength), 40u);

    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gad, 0, 20, 20, 40, 14, GFLG_GADGHCOMP, GACT_RELVERIFY, GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    const u32 port = r.get32(window + wd_UserPort);
    const u32 rp = r.get32(window + wd_RPort);

    // DrawBorder: a line of pen 1 through two points.
    const u32 border = kBuffer + 0x40;
    const u32 points = kBuffer + 0x60;
    r.put16(points, 10);
    r.put16(points + 2, 60);
    r.put16(points + 4, 20);
    r.put16(points + 6, 60);
    r.put16(border, 0);
    r.put16(border + 2, 0);
    r.put8(border + 4, 1);
    r.put8(border + 5, 0);
    r.put8(border + 6, JAM1);
    r.put8(border + 7, 2);
    r.put32(border + 8, points);
    r.put32(border + 12, 0);
    r.cpu().a[0] = rp;
    r.cpu().a[1] = border;
    r.cpu().d[0] = 2;
    r.cpu().d[1] = 3;
    r.call(Base::Intuition, intuition_lvo::DrawBorder);
    CHECK_EQ(window_pixel(r, window, 12, 63), 1u);
    CHECK_EQ(window_pixel(r, window, 22, 63), 1u);
    CHECK_EQ(window_pixel(r, window, 23, 63), 0u);

    // InitRequester clears it; Request blocks the window's gadgets until
    // EndRequest.
    const u32 req = kBuffer + 0x100;
    for (u32 i = 0; i < 112; ++i) {
        r.put8(req + i, 0xAA);
    }
    r.cpu().a[0] = req;
    r.call(Base::Intuition, intuition_lvo::InitRequester);
    CHECK_EQ(r.get32(req), 0u);
    CHECK_EQ(r.get32(req + 108), 0u);
    r.cpu().a[0] = req;
    r.cpu().a[1] = window;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::Request), 1u);
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    CHECK_EQ(get_msg(r, port), 0u);
    r.cpu().a[0] = req;
    r.cpu().a[1] = window;
    r.call(Base::Intuition, intuition_lvo::EndRequest);
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETUP);
    reply_msg(r, msg);
}

// A string gadget places its cursor by the widths of its font: the one of
// its StringExtend, or the font its window's titles are in. Here both are
// hasklig 13, whose cells are 7 wide where topaz's are 8.
void a_string_gadget_measures_its_own_font() {
    GfxRig r;
    const u32 hasklig13 = font_address(r, 13);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 si = r.exec.raw_alloc(StringInfo_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 extend = r.exec.raw_alloc(StringExtend_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 buffer = r.exec.raw_alloc(40, MEMF_PUBLIC | MEMF_CLEAR);
    r.str(buffer, "abcdef");
    r.put32(extend + sex_Font, hasklig13);
    r.put32(si + si_Buffer, buffer);
    r.put16(si + si_MaxChars, 40);
    r.put16(si + si_NumChars, 6);
    r.put32(si + si_Extension, extend);
    put_gadget(r, gad, 0, 20, 20, 120, 14, GFLG_GADGHCOMP | GFLG_STRINGEXTEND, GACT_RELVERIFY,
               GTYP_STRGADGET, 0);
    r.put32(gad + gg_SpecialInfo, si);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);

    // Two pixels into the fourth cell of seven, which is the third of eight.
    r.intuition.pointer_event(50 + 20 + 3 * 7 + 2, 50 + 24, 1, 1, 0, true);
    r.intuition.pointer_event(50 + 20 + 3 * 7 + 2, 50 + 24, 0, 0, 1, false);
    CHECK(r.intuition.string_active());
    CHECK_EQ(r.get16(si + si_BufferPos), 3u);
    // The cursor is that cell complemented, the font high.
    CHECK_EQ(window_pixel(r, window, 20 + 3 * 7, 20), 3u);
    CHECK_EQ(window_pixel(r, window, 20 + 3 * 7 + 6, 32), 3u);
    CHECK_EQ(window_pixel(r, window, 20 + 4 * 7, 20), 0u);
    r.intuition.string_key('\r');

    // In a box four cells wide the cursor after the text leaves room for
    // the last three characters.
    r.put16(gad + gg_Width, 28);
    r.put16(si + si_BufferPos, 6);
    r.cpu().a[0] = gad;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ActivateGadget), 1u);
    CHECK_EQ(r.get16(si + si_DispPos), 3u);
    r.intuition.string_key('\r');
    r.intuition.close_window(window);

    // Without a StringExtend the font is the one of the window's titles.
    r.put16(gad + gg_Flags, GFLG_GADGHCOMP);
    r.put16(gad + gg_Width, 120);
    r.put16(si + si_DispPos, 0);
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    r.put32(kNewScreen + ns_Font, kBuffer);
    CHECK(open_new(r, kNewScreen) != 0);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 other = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(other != 0);
    r.intuition.pointer_event(50 + 20 + 3 * 7 + 2, 50 + 24, 1, 1, 0, true);
    r.intuition.pointer_event(50 + 20 + 3 * 7 + 2, 50 + 24, 0, 0, 1, false);
    CHECK_EQ(r.get16(si + si_BufferPos), 3u);
}

void a_string_gadget_is_edited_from_the_keyboard() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    // A string gadget of 40 characters at most, holding "ab".
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 si = r.exec.raw_alloc(StringInfo_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 buffer = r.exec.raw_alloc(40, MEMF_PUBLIC | MEMF_CLEAR);
    r.str(buffer, "ab");
    r.put32(si + si_Buffer, buffer);
    r.put16(si + si_MaxChars, 40);
    r.put16(si + si_NumChars, 2);
    put_gadget(r, gad, 0, 20, 20, 120, 10, GFLG_GADGHCOMP, GACT_RELVERIFY, GTYP_STRGADGET, 0);
    r.put32(gad + gg_SpecialInfo, si);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    const u32 port = r.get32(window + wd_UserPort);
    CHECK(!r.intuition.string_active());

    // A click after the text puts the cursor at its end; typing goes in
    // there, Backspace and the cursor keys edit it.
    r.intuition.pointer_event(50 + 20 + 100, 50 + 24, 1, 1, 0, true);
    r.intuition.pointer_event(50 + 20 + 100, 50 + 24, 0, 0, 1, false);
    CHECK(r.intuition.string_active());
    CHECK_EQ(r.get16(si + si_BufferPos), 2u);
    for (const u8 key : {u8('c'), u8(0x08), u8('d'), u8(0x9B), u8('D'), u8(0x9B), u8('D'),
                         u8('X'), u8(0x7F)}) {
        r.intuition.string_key(key);
    }
    CHECK(r.read_str(buffer) == "aXd");
    CHECK_EQ(r.get16(si + si_NumChars), 3u);
    // Backspace takes nothing at the start of the text.
    for (const u8 key : {u8(0x9B), u8('D'), u8(0x9B), u8('D'), u8(0x08)}) {
        r.intuition.string_key(key);
    }
    CHECK(r.read_str(buffer) == "aXd");
    CHECK_EQ(r.get16(si + si_BufferPos), 0u);
    CHECK_EQ(get_msg(r, port), 0u);
    // Return ends it with GADGETUP of code 0.
    r.intuition.string_key('\n');
    CHECK(!r.intuition.string_active());
    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETUP);
    CHECK_EQ(r.get16(msg + im_Code), 0u);
    CHECK_EQ(r.get32(msg + im_IAddress), gad);
    reply_msg(r, msg);

    // ActivateGadget starts the editing again; Return ends it with GADGETUP.
    r.cpu().a[0] = gad;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ActivateGadget), 1u);
    CHECK(r.intuition.string_active());
    r.intuition.string_key('\r');
    CHECK(!r.intuition.string_active());
    const u32 ended = get_msg(r, port);
    CHECK(ended != 0);
    CHECK_EQ(r.get32(ended + im_Class), IDCMP_GADGETUP);
    CHECK_EQ(r.get16(ended + im_Code), 0u);
    CHECK_EQ(r.get32(ended + im_IAddress), gad);
    reply_msg(r, ended);
    // Tab does nothing without GFLG_TABCYCLE. With it Tab with Shift, which
    // types CSI Z, ends the editing as Tab does.
    r.cpu().a[0] = gad;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ActivateGadget), 1u);
    r.intuition.string_key('\t');
    CHECK(r.intuition.string_active());
    CHECK_EQ(get_msg(r, port), 0u);
    r.put16(gad + gg_Flags, GFLG_GADGHCOMP | GFLG_TABCYCLE);
    r.intuition.string_key(0x9B);
    r.intuition.string_key('Z');
    CHECK(!r.intuition.string_active());
    const u32 tabbed = get_msg(r, port);
    CHECK(tabbed != 0);
    CHECK_EQ(r.get32(tabbed + im_Class), IDCMP_GADGETUP);
    CHECK_EQ(r.get16(tabbed + im_Code), 0x09u);
    reply_msg(r, tabbed);
    // Typing is not taken past MaxChars - 1.
    r.cpu().a[0] = gad;
    r.cpu().a[1] = window;
    r.call(Base::Intuition, intuition_lvo::ActivateGadget);
    for (u32 i = 0; i < 50; ++i) {
        r.intuition.string_key('z');
    }
    CHECK_EQ(r.get16(si + si_NumChars), 39u);
    // A press elsewhere ends it.
    r.intuition.pointer_event(200, 130, 1, 1, 0, true);
    r.intuition.pointer_event(200, 130, 0, 0, 1, false);
    CHECK(!r.intuition.string_active());

    // DoubleClick: within 1.02 seconds.
    r.cpu().d[0] = 10;
    r.cpu().d[1] = 500000;
    r.cpu().d[2] = 11;
    r.cpu().d[3] = 520000;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::DoubleClick), 1u);
    r.cpu().d[0] = 10;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = 11;
    r.cpu().d[3] = 20001;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::DoubleClick), 0u);

    // The double-click time follows SetPrefs: 0.3 seconds makes half a
    // second too long.
    constexpr u32 kPrefsAt = kData + 0x3800;
    for (u32 i = 0; i < 232; ++i) {
        r.put8(kPrefsAt + i, 0);
    }
    static u64 repeat_delay = 0;
    static u64 repeat_period = 0;
    r.intuition.set_key_repeat_hook([](u64 delay_us, u64 period_us) {
        repeat_delay = delay_us;
        repeat_period = period_us;
    });
    r.put32(kPrefsAt + 20, 0);
    r.put32(kPrefsAt + 24, 300000);
    r.cpu().a[0] = kPrefsAt;
    r.cpu().d[0] = 232;
    r.call(Base::Intuition, intuition_lvo::SetPrefs);
    // Key repeat times of 0 leave the key repeat as it is.
    CHECK_EQ(repeat_delay, 0u);
    r.put32(kPrefsAt + 8, 80000);
    r.put32(kPrefsAt + 12, 1);
    r.put32(kPrefsAt + 16, 200000);
    r.cpu().a[0] = kPrefsAt;
    r.cpu().d[0] = 232;
    r.call(Base::Intuition, intuition_lvo::SetPrefs);
    CHECK_EQ(repeat_delay, 1200000u);
    CHECK_EQ(repeat_period, 80000u);
    r.cpu().d[0] = 10;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = 10;
    r.cpu().d[3] = 500000;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::DoubleClick), 0u);
    r.cpu().d[0] = 10;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = 10;
    r.cpu().d[3] = 250000;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::DoubleClick), 1u);

    // QueryOverscan: the mode's rectangle, nothing for an unknown ID.
    constexpr u32 kRectAt = kData + 0x3900;
    for (u32 i = 0; i < 8; i += 2) {
        r.put16(kRectAt + i, 0x5555);
    }
    r.cpu().a[0] = 0xFFFFFFFF;
    r.cpu().a[1] = kRectAt;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::QueryOverscan), 0u);
    CHECK_EQ(r.get16(kRectAt + 4), 0x5555u);
    r.cpu().a[0] = 0x8004;
    r.cpu().a[1] = kRectAt;
    r.cpu().d[0] = 2;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::QueryOverscan), 1u);
    CHECK_EQ(r.get16(kRectAt + 0), 0u);
    CHECK_EQ(r.get16(kRectAt + 2), 0u);
    CHECK_EQ(r.get16(kRectAt + 4), 639u);
    CHECK_EQ(r.get16(kRectAt + 6), 399u);
    r.cpu().a[0] = 0x21000;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::QueryOverscan), 1u);
    CHECK_EQ(r.get16(kRectAt + 0), 0u);
    CHECK_EQ(r.get16(kRectAt + 2), 0u);
    CHECK_EQ(r.get16(kRectAt + 4), 319u);
    CHECK_EQ(r.get16(kRectAt + 6), 255u);
    r.cpu().a[0] = 0x31004;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::QueryOverscan), 0u);
}

void a_long_int_gadget_takes_only_numbers_and_keeps_the_value() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 si = r.exec.raw_alloc(StringInfo_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 buffer = r.exec.raw_alloc(16, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(si + si_Buffer, buffer);
    r.put16(si + si_MaxChars, 10);
    put_gadget(r, gad, 0, 20, 20, 120, 10, GFLG_GADGHCOMP, GACT_RELVERIFY | GACT_LONGINT,
               GTYP_STRGADGET, 0);
    r.put32(gad + gg_SpecialInfo, si);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    const u32 port = r.get32(window + wd_UserPort);

    r.cpu().a[0] = gad;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ActivateGadget), 1u);
    // The letter is not taken; the number is read and written back as its
    // canonical decimal.
    for (const u8 key : {u8('0'), u8('4'), u8('x'), u8('2')}) {
        r.intuition.string_key(key);
    }
    CHECK(r.read_str(buffer) == "042");
    r.intuition.string_key('\n');
    CHECK(!r.intuition.string_active());
    CHECK_EQ(r.get32(si + si_LongInt), 42u);
    CHECK_EQ(r.get16(si + si_NumChars), 2u);
    CHECK_EQ(r.get16(si + si_BufferPos), 2u);
    CHECK(r.read_str(buffer) == "42");
    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETUP);
    CHECK_EQ(r.get32(msg + im_IAddress), gad);
    reply_msg(r, msg);
}

// AllocRemember notes every block on the key's list; FreeRemember with
// reallyForget gives the blocks and the nodes back and empties the key.
void remember_lists_allocate_and_free() {
    GfxRig r;
    constexpr u32 kKey = kData + 0x800;
    r.put32(kKey, 0);
    const u32 before = r.exec.free_bytes();
    u32 blocks[3]{};
    for (u32 i = 0; i < 3; ++i) {
        r.cpu().a[0] = kKey;
        r.cpu().d[0] = 100 + i;
        r.cpu().d[1] = MEMF_CLEAR;
        blocks[i] = r.result(Base::Intuition, intuition_lvo::AllocRemember);
        CHECK(blocks[i] != 0);
    }
    const u32 head = r.get32(kKey);
    CHECK_EQ(r.get32(head + 8), blocks[2]);
    CHECK_EQ(r.get32(head + 4), 102u);
    CHECK_EQ(r.get32(r.get32(head) + 8), blocks[1]);
    CHECK(r.exec.free_bytes() < before);
    r.cpu().a[0] = kKey;
    r.cpu().d[0] = 1;
    r.result(Base::Intuition, intuition_lvo::FreeRemember);
    CHECK_EQ(r.get32(kKey), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
}

// The active window gets an INTUITICKS every tenth of a second when it
// asks for them, but never a second one before it replied to the first.
void intuiticks_reach_the_active_window_one_at_a_time() {
    GfxRig r;
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 10000000ULL;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_INTUITICKS);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    r.intuition.pointer_event(80, 90, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(80, 90, 0, kMouseLeft, 0, false);
    CHECK_EQ(r.intuition.active_window(), window);
    const u32 port = r.get32(window + wd_UserPort);

    g_fake_time_us += 200000;
    r.intuition.intui_ticks();
    const u32 first = get_msg(r, port);
    CHECK(first != 0);
    CHECK_EQ(r.get32(first + im_Class), IDCMP_INTUITICKS);

    // Unreplied: no second tick, however long it waits.
    g_fake_time_us += 200000;
    r.intuition.intui_ticks();
    CHECK_EQ(get_msg(r, port), 0u);

    // Replied: the next tenth of a second brings another, not sooner.
    reply_msg(r, first);
    g_fake_time_us += 50000;
    r.intuition.intui_ticks();
    CHECK_EQ(get_msg(r, port), 0u);
    g_fake_time_us += 100000;
    r.intuition.intui_ticks();
    const u32 second = get_msg(r, port);
    CHECK(second != 0);
    CHECK_EQ(r.get32(second + im_Class), IDCMP_INTUITICKS);
    reply_msg(r, second);
}

// Gadget help: a window with it hears what the pointer has come over, once
// for each place, and that the pointer has left it.
void gadget_help_tells_what_the_pointer_is_over() {
    GfxRig r;
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 10000000ULL;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    Boopsi& boopsi = r.intuition.boopsi();
    const u32 tags = kData + 0x2700;
    const u32 items[] = {GA_Left,       20, GA_Top,    20, GA_Width, 40,
                         GA_Height,     20, GA_GadgetHelp, 1,  0,        0};
    for (u32 i = 0; i < std::size(items); ++i) {
        r.put32(tags + i * 4, items[i]);
    }
    // Its answer to GM_HELPTEST is the code.
    static u32 answer;
    static u32 asked;
    answer = 0x10000 | 42;
    asked = 0;
    const u32 cl = boopsi.make_native_class(
        "helped", boopsi.find_class_named("gadgetclass"), 0,
        [](void* ctx, u32 of, u32 object, u32 msg) {
            GfxRig& rig = *static_cast<GfxRig*>(ctx);
            if (rig.get32(msg) != GM_HELPTEST) {
                return rig.intuition.boopsi().call_super(of, object, msg);
            }
            asked = rig.get32(msg + 8);
            return answer;
        },
        &r);
    const u32 gadget = boopsi.new_object(cl, 0, tags);
    CHECK(gadget != 0);
    CHECK_EQ(r.get32(gadget + gg_MoreFlags) & GMORE_GADGETHELP, GMORE_GADGETHELP);

    put_new_window(r, kNewWindow, 50, 60, 200, 100, 0, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETHELP);
    r.put32(kNewWindow + nw_FirstGadget, gadget);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 port = r.get32(window + wd_UserPort);
    r.intuition.pointer_event(80, 150, kMouseLeft, kMouseLeft, 0, false);
    r.intuition.pointer_event(80, 150, 0, kMouseLeft, 0, false);
    CHECK_EQ(r.intuition.active_window(), window);

    struct Told {
        u32 address;
        u32 code;
        bool operator==(const Told&) const = default;
    };
    const Told nothing{0xFFFFFFFF, 0};
    const auto rest_at = [&](i32 x, i32 y) {
        r.intuition.pointer_event(x, y, 0, 0, 0, false);
        g_fake_time_us += 200000;
        r.intuition.intui_ticks();
        const u32 msg = get_msg(r, port);
        if (msg == 0) {
            return nothing;
        }
        CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETHELP);
        const Told told{r.get32(msg + im_IAddress), r.get16(msg + im_Code)};
        reply_msg(r, msg);
        CHECK_EQ(get_msg(r, port), 0u);
        return told;
    };
    const auto control = [&](u32 of, u32 flags) {
        r.cpu().a[0] = of;
        r.cpu().d[0] = flags;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::HelpControl), ExitReason::Halt);
    };
    CHECK(rest_at(80, 90) == nothing);  // not asked for
    control(window, HC_GADGETHELP);
    CHECK(rest_at(81, 90) == (Told{gadget, 42}));
    CHECK_EQ(asked, 11u << 16 | 10u);  // from the gadget's own corner
    CHECK(rest_at(82, 91) == nothing);  // the same news
    CHECK(rest_at(150, 140) == (Told{window, 0}));
    answer = 0xFFFFFFFF;
    CHECK(rest_at(80, 90) == (Told{gadget, 0xFFFF}));
    CHECK(rest_at(400, 300) == (Told{0, 0}));
    CHECK(rest_at(401, 300) == nothing);
    answer = 0;  // it has nothing to say there
    CHECK(rest_at(80, 90) == (Told{window, 0}));
    control(window, 0);
    CHECK(rest_at(150, 140) == nothing);

    // A looping gadget list ends, and a window that has closed is no matter.
    control(window, HC_GADGETHELP);
    r.put32(gadget + gg_NextGadget, gadget);
    CHECK(rest_at(80, 90) == (Told{window, 0}));
    r.put32(gadget + gg_NextGadget, 0);
    r.cpu().a[0] = window;
    r.call(Base::Intuition, intuition_lvo::CloseWindow);
    r.intuition.pointer_event(82, 92, 0, 0, 0, false);
    g_fake_time_us += 200000;
    r.intuition.intui_ticks();
    control(window, HC_GADGETHELP);
    control(1, HC_GADGETHELP);
}

// The four WORDs a WA_Zoom tag points to.
constexpr u32 kZoomBox = kData + 0x2600;

void put_zoom_box(GfxRig& r, i32 left, i32 top, i32 width, i32 height) {
    r.put16(kZoomBox, static_cast<u32>(left));
    r.put16(kZoomBox + 2, static_cast<u32>(top));
    r.put16(kZoomBox + 4, static_cast<u32>(width));
    r.put16(kZoomBox + 6, static_cast<u32>(height));
}

// A 300 by 150 window at 100, 80 on a fresh 640 by 400 screen of depth
// planes, which can be sized from 100 by 40 up to the screen. WA_Zoom gives
// it a zoom gadget whose other box is the one put_zoom_box stored.
u32 open_zoom_window(GfxRig& r, u32 depth, u32 idcmp = 0, u32 title = 0,
                     u32 depth_gadget = 1) {
    put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 tags = r.tags(
        kTagList, {{WA_Left, 100}, {WA_Top, 80}, {WA_Width, 300}, {WA_Height, 150},
                   {WA_DepthGadget, depth_gadget}, {WA_CloseGadget, 1}, {WA_DragBar, 1},
                   {WA_Activate, 1}, {WA_IDCMP, idcmp}, {WA_Title, title}, {WA_MinWidth, 100},
                   {WA_MinHeight, 40}, {WA_MaxWidth, ~0u}, {WA_MaxHeight, ~0u},
                   {WA_Zoom, kZoomBox}, {TAG_DONE, 0}});
    const u32 window = open_win_tags(r, 0, tags);
    CHECK(window != 0);
    return window;
}

Rect zoom_button_of(GfxRig& r, u32 window) {
    return Intuition::zoom_box_rect(static_cast<i16>(r.get16(window + wd_LeftEdge)),
                                    static_cast<i16>(r.get16(window + wd_TopEdge)),
                                    static_cast<i16>(r.get16(window + wd_Width)),
                                    r.get32(window + wd_Flags));
}

// A click on the middle of the window's zoom button.
void click_zoom(GfxRig& r, u32 window) {
    const Rect box = zoom_button_of(r, window);
    press(r, (box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2);
    release(r, (box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2);
}

void check_window_box(GfxRig& r, u32 window, i32 left, i32 top, i32 width, i32 height) {
    CHECK_EQ(static_cast<i32>(r.get16(window + wd_LeftEdge)), left);
    CHECK_EQ(static_cast<i32>(r.get16(window + wd_TopEdge)), top);
    CHECK_EQ(static_cast<i32>(r.get16(window + wd_Width)), width);
    CHECK_EQ(static_cast<i32>(r.get16(window + wd_Height)), height);
}

// The classes queued on the window's port, in order, each message replied to.
std::vector<u32> drained_classes(GfxRig& r, u32 window) {
    std::vector<u32> messages;
    const std::vector<u32> classes = queued_classes(r, window, &messages);
    for (const u32 msg : messages) {
        reply_msg(r, msg);
    }
    return classes;
}

bool screen_has_pen(GfxRig& r, u32 screen, const Rect& area, u32 pen) {
    for (i32 y = area.y0; y <= area.y1; ++y) {
        for (i32 x = area.x0; x <= area.x1; ++x) {
            if (screen_pixel(r, screen, x, y) == pen) {
                return true;
            }
        }
    }
    return false;
}

void wa_zoom_gives_the_window_a_zoom_gadget_beside_the_depth_gadget() {
    GfxRig r;
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(r, 2);
    const u32 flags = r.get32(window + wd_Flags);
    CHECK_EQ(flags & WFLG_HASZOOM, WFLG_HASZOOM);

    // As large as the depth button, ending in the depth button's first
    // column.
    const Rect zoom = Intuition::zoom_box_rect(100, 80, 300, flags);
    const Rect depth = Intuition::depth_box_rect(100, 80, 300);
    CHECK_EQ(zoom.x1, depth.x0);
    CHECK_EQ(zoom.x1 - zoom.x0, depth.x1 - depth.x0);
    CHECK_EQ(zoom.y0, depth.y0);
    CHECK_EQ(zoom.y1, depth.y1);
    // Without a depth gadget it takes the depth button's place.
    const Rect alone = Intuition::zoom_box_rect(100, 80, 300, WFLG_HASZOOM);
    CHECK_EQ(alone.x0, depth.x0);
    CHECK_EQ(alone.x1, depth.x1);
    CHECK_EQ(alone.y0, depth.y0);
    CHECK_EQ(alone.y1, depth.y1);
}

void a_window_without_a_depth_gadget_has_the_zoom_button_in_its_place() {
    GfxRig r;
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(r, 2, IDCMP_NEWSIZE, 0, 0);
    const u32 flags = r.get32(window + wd_Flags);
    CHECK_EQ(flags & (WFLG_HASZOOM | WFLG_DEPTHGADGET), WFLG_HASZOOM);
    const Rect box = Intuition::zoom_box_rect(100, 80, 300, flags);
    const Rect depth = Intuition::depth_box_rect(100, 80, 300);
    CHECK_EQ(box.x0, depth.x0);
    CHECK_EQ(box.x1, depth.x1);
    // Its cell starts with the groove that ends the title and reaches the
    // window's dark right edge, which keeps the top right corner.
    const u32 screen = r.get32(window + wd_WScreen);
    const i32 right = 100 + 300 - 1;
    const i32 cy = (box.y0 + box.y1) / 2;
    CHECK_EQ(screen_pixel(r, screen, box.x0, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, box.x0 + 1, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, right - 1, cy), 3u);
    CHECK_EQ(screen_pixel(r, screen, right, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, right - 1, 80), 2u);
    CHECK_EQ(screen_pixel(r, screen, right, 80), 1u);
    click_zoom(r, window);
    check_window_box(r, window, 20, 40, 120, 60);
}

struct ZoomCase {
    i32 width, height;  // the size the window opens with, at 100, 80
    u32 max_width, max_height;
    u32 gadgets;
    Intuition::WindowBox other;
};

// Without WA_Zoom the other box is the window's smallest size, or its largest
// when it opens at its smallest, moved to fit on the screen.
void a_sizing_and_a_depth_gadget_give_a_zoom_gadget() {
    constexpr u32 kBoth = WFLG_SIZEGADGET | WFLG_DEPTHGADGET | WFLG_DRAGBAR;
    const ZoomCase cases[] = {
        {200, 100, 400, 300, kBoth, {100, 80, 60, 40}},
        {60, 40, 400, 380, kBoth, {100, 20, 400, 380}},
        {60, 100, 400, 300, kBoth, {100, 80, 60, 40}},
        {200, 100, 0xFFFF, 0xFFFF, kBoth, {100, 80, 60, 40}},
        {200, 100, 400, 300, WFLG_DEPTHGADGET | WFLG_DRAGBAR, {100, 80, 60, 40}},
        {200, 100, 400, 300, WFLG_SIZEGADGET | WFLG_DRAGBAR, {100, 80, 60, 40}},
    };
    for (const ZoomCase& c : cases) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
        CHECK(open_new(r, kNewScreen) != 0);
        put_new_window(r, kNewWindow, 100, 80, static_cast<u32>(c.width),
                       static_cast<u32>(c.height), WFLG_ACTIVATE | c.gadgets, 0, 0, 0);
        r.put16(kNewWindow + nw_MinWidth, 60);
        r.put16(kNewWindow + nw_MinHeight, 40);
        r.put16(kNewWindow + nw_MaxWidth, c.max_width);
        r.put16(kNewWindow + nw_MaxHeight, c.max_height);
        const u32 window = open_win(r, kNewWindow);
        CHECK(window != 0);
        const u32 zoom = c.gadgets == kBoth ? WFLG_HASZOOM : 0u;
        CHECK_EQ(r.get32(window + wd_Flags) & WFLG_HASZOOM, zoom);

        // ZipWindow needs no gadget.
        r.cpu().a[0] = window;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ZipWindow), ExitReason::Halt);
        check_window_box(r, window, c.other.left, c.other.top, c.other.width, c.other.height);
        r.cpu().a[0] = window;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ZipWindow), ExitReason::Halt);
        check_window_box(r, window, 100, 80, c.width, c.height);
    }
}

void a_window_without_wa_zoom_has_no_zoom_gadget() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    // The flag is Intuition's to set: the NewWindow's is dropped.
    put_new_window(r, kNewWindow, 100, 80, 300, 150,
                   WFLG_ACTIVATE | WFLG_DEPTHGADGET | WFLG_HASZOOM, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW | IDCMP_MOUSEBUTTONS);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_HASZOOM, 0u);

    // Nothing is drawn where the zoom button would be, and a click there
    // is the window's like any other.
    const Rect box = Intuition::zoom_box_rect(100, 80, 300, WFLG_DEPTHGADGET | WFLG_HASZOOM);
    const i32 cx = (box.x0 + box.x1) / 2;
    const i32 cy = (box.y0 + box.y1) / 2;
    CHECK_EQ(screen_pixel(r, screen, cx - 1, cy - 1), 3u);
    press(r, cx, cy);
    release(r, cx, cy);
    const std::vector<u32> mouse{IDCMP_MOUSEBUTTONS, IDCMP_MOUSEBUTTONS};
    CHECK(drained_classes(r, window) == mouse);
    check_window_box(r, window, 100, 80, 300, 150);

    // ZipWindow finds no other size to give it.
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ZipWindow), ExitReason::Halt);
    check_window_box(r, window, 100, 80, 300, 150);
    CHECK_EQ(drained_classes(r, window).size(), 0u);

    // A WA_Zoom without a box gives no gadget either.
    const u32 tags = r.tags(kTagList, {{WA_Left, 20}, {WA_Top, 20}, {WA_Width, 100},
                                       {WA_Height, 60}, {WA_Zoom, 0}, {TAG_DONE, 0}});
    const u32 plain = open_win_tags(r, 0, tags);
    CHECK(plain != 0);
    CHECK_EQ(r.get32(plain + wd_Flags) & WFLG_HASZOOM, 0u);
}

void the_classic_zoom_button_sits_left_of_the_depth_button() {
    GfxRig r;
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(r, 2);
    const u32 screen = r.get32(window + wd_WScreen);
    const Rect zoom = zoom_button_of(r, window);
    const Rect depth = Intuition::depth_box_rect(100, 80, 300);
    const i32 cx = (zoom.x0 + zoom.x1) / 2;
    const i32 cy = (zoom.y0 + zoom.y1) / 2;

    // A raised cell as the depth button's is: the window's light edge along
    // the top and its dark line under the bar, a groove of a dark and a
    // light line on its left, and on its right the one it shares with the
    // depth button.
    const i32 top = 80;
    const i32 under = top + chrome::Metrics{}.bar_height();
    CHECK_EQ(screen_pixel(r, screen, cx, top), 2u);
    CHECK_EQ(screen_pixel(r, screen, cx, under), 1u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x0 - 2, cy), 3u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x0 - 1, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x0, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x0 + 1, cy), 3u);
    CHECK_EQ(zoom.x1, depth.x0);
    CHECK_EQ(screen_pixel(r, screen, zoom.x1 - 1, cy), 3u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x1, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x1 + 1, cy), 2u);
    // A square etched into the bar's FILLPEN (3), dark at the top left and
    // light at the bottom right, with a small light sheet outlined in the
    // dark pen in its top left corner.
    CHECK_EQ(screen_pixel(r, screen, cx - 3, cy - 3), 1u);
    CHECK_EQ(screen_pixel(r, screen, cx - 1, cy - 1), 2u);
    CHECK_EQ(screen_pixel(r, screen, cx, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, cx + 2, cy + 2), 3u);
    CHECK_EQ(screen_pixel(r, screen, cx + 3, cy + 3), 2u);
    // The depth button keeps the window's dark right edge.
    CHECK_EQ(screen_pixel(r, screen, 100 + 300 - 1, cy), 1u);
}

void the_modern_zoom_button_sits_left_of_the_depth_button() {
    GfxRig r;
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(r, 8);
    const u32 screen = r.get32(window + wd_WScreen);
    const Rect zoom = zoom_button_of(r, window);
    const Rect depth = Intuition::depth_box_rect(100, 80, 300);
    const i32 cx = (zoom.x0 + zoom.x1) / 2;
    const i32 cy = (zoom.y0 + zoom.y1) / 2;

    // Its own shaded body between outlines, the right one being the depth
    // button's left.
    CHECK_EQ(zoom.x1, depth.x0);
    CHECK_EQ(screen_pixel(r, screen, zoom.x0, cy), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, zoom.x1, cy), static_cast<u32>(chrome::kFrameDark));
    CHECK(knob_shade(screen_pixel(r, screen, zoom.x0 + 1, cy)));
    CHECK(knob_shade(screen_pixel(r, screen, depth.x0 + 1, cy)));
    // A shaded sheet with a light one in its top left corner, both outlined.
    CHECK_EQ(screen_pixel(r, screen, cx - 3, cy - 3), static_cast<u32>(chrome::kFrameDark));
    CHECK_EQ(screen_pixel(r, screen, cx - 2, cy - 2), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, cx - 1, cy - 1), static_cast<u32>(chrome::kFrameLight));
    CHECK_EQ(screen_pixel(r, screen, cx + 2, cy + 2), static_cast<u32>(chrome::kKnob2));
    CHECK_EQ(screen_pixel(r, screen, cx + 3, cy + 3), static_cast<u32>(chrome::kFrameDark));
}

void the_title_ends_before_the_zoom_button() {
    for (const u32 depth : {2u, 8u}) {
        GfxRig r;
        put_zoom_box(r, 20, 40, 120, 60);
        r.str(kWinTitle, "A title much too long to fit between the bar buttons");
        const u32 window = open_zoom_window(r, depth, 0, kWinTitle);
        const u32 screen = r.get32(window + wd_WScreen);
        const u32 flags = r.get32(window + wd_Flags);
        const Rect zoom = zoom_button_of(r, window);
        const i32 first = 100 + chrome::title_left(flags);
        const i32 last = 100 + chrome::title_right(300, flags);
        CHECK_EQ(last, zoom.x0 - chrome::kTitleGapRight);
        // The title's ink: FILLTEXTPEN on the classic screen.
        const u32 ink = depth == 2 ? 1u : static_cast<u32>(chrome::kTitleActive);
        CHECK(screen_has_pen(r, screen, Rect{first, 83, last, 90}, ink));
        // On the classic screen the column before the button is the dark
        // line that ends the title, in the pen of the ink.
        const i32 gap_end = depth == 2 ? zoom.x0 - 2 : zoom.x0 - 1;
        CHECK(!screen_has_pen(r, screen, Rect{last + 1, 83, gap_end, 90}, ink));
        if (depth == 2) {
            CHECK_EQ(screen_pixel(r, screen, zoom.x0 - 1, 83), 1u);
        }
    }
}

void a_click_on_the_zoom_button_swaps_the_box_both_ways() {
    GfxRig r;
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(
        r, 2, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW | IDCMP_MOUSEBUTTONS);
    const u32 layer = r.get32(window + wd_WLayer);
    const std::vector<u32> resized{IDCMP_NEWSIZE, IDCMP_CHANGEWINDOW};

    // The press and the release are the gadget's: the window gets no
    // MOUSEBUTTONS for them.
    click_zoom(r, window);
    check_window_box(r, window, 20, 40, 120, 60);
    CHECK_EQ(r.get16(layer + ly_MinX), 20u);
    CHECK_EQ(r.get16(layer + ly_MinY), 40u);
    CHECK_EQ(r.get16(layer + ly_MaxX), 139u);
    CHECK_EQ(r.get16(layer + ly_MaxY), 99u);
    CHECK(drained_classes(r, window) == resized);

    // The box it had is the other one now.
    click_zoom(r, window);
    check_window_box(r, window, 100, 80, 300, 150);
    CHECK_EQ(r.get16(layer + ly_MinX), 100u);
    CHECK_EQ(r.get16(layer + ly_MaxX), 399u);
    CHECK_EQ(r.get16(layer + ly_MaxY), 229u);
    CHECK(drained_classes(r, window) == resized);

    click_zoom(r, window);
    check_window_box(r, window, 20, 40, 120, 60);
    CHECK(drained_classes(r, window) == resized);
}

void a_zoom_that_only_moves_the_window_posts_changewindow_alone() {
    GfxRig r;
    put_zoom_box(r, 300, 200, 300, 150);
    const u32 window = open_zoom_window(r, 2, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW);
    click_zoom(r, window);
    check_window_box(r, window, 300, 200, 300, 150);
    const std::vector<u32> moved{IDCMP_CHANGEWINDOW};
    CHECK(drained_classes(r, window) == moved);
}

void a_left_and_top_of_minus_one_keep_the_place() {
    {
        GfxRig r;
        put_zoom_box(r, -1, -1, 150, 70);
        const u32 window = open_zoom_window(r, 2, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW);
        click_zoom(r, window);
        check_window_box(r, window, 100, 80, 150, 70);
        click_zoom(r, window);
        check_window_box(r, window, 100, 80, 300, 150);
    }
    {
        // The place it keeps is the one the window is at when it zooms.
        GfxRig r;
        put_zoom_box(r, -1, -1, 150, 70);
        const u32 window = open_zoom_window(r, 2, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW);
        r.intuition.move_window_to(window, 200, 120);
        click_zoom(r, window);
        check_window_box(r, window, 200, 120, 150, 70);
        click_zoom(r, window);
        check_window_box(r, window, 200, 120, 300, 150);
    }
}

void the_other_box_is_held_to_the_screen_and_to_the_limits() {
    {
        GfxRig r;
        put_zoom_box(r, 600, 380, 200, 100);
        const u32 window = open_zoom_window(r, 2);
        click_zoom(r, window);
        check_window_box(r, window, 440, 300, 200, 100);
    }
    {
        GfxRig r;
        put_zoom_box(r, 20, 40, 50, 10);
        const u32 window = open_zoom_window(r, 2);
        click_zoom(r, window);
        check_window_box(r, window, 20, 40, 100, 40);
    }
    {
        GfxRig r;
        put_zoom_box(r, 20, 40, 700, 500);
        const u32 window = open_zoom_window(r, 2);
        click_zoom(r, window);
        check_window_box(r, window, 0, 0, 640, 400);
    }
}

void a_held_zoom_button_sinks_on_a_four_colour_screen() {
    GfxRig r;
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(r, 2, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW);
    const u32 screen = r.get32(window + wd_WScreen);
    const Rect zoom = zoom_button_of(r, window);
    const Rect depth = Intuition::depth_box_rect(100, 80, 300);
    const i32 cx = (zoom.x0 + zoom.x1) / 2;
    const i32 cy = (zoom.y0 + zoom.y1) / 2;

    const i32 right = 100 + 300 - 1;
    // Raised: light on the left, after the dark line that ends the title,
    // and on the right the dark line that starts the depth button.
    CHECK_EQ(screen_pixel(r, screen, zoom.x0 - 1, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x0, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x0 + 1, cy), 3u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x1, cy), 1u);
    press(r, cx, cy);
    // Held, it is sunken: dark on the left, after the dark line that ends
    // the title, and light on the right, over the line that starts the
    // depth button, which stays raised.
    CHECK_EQ(screen_pixel(r, screen, zoom.x0 - 1, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x0, cy), 1u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x0 + 1, cy), 3u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x1, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x1 - 1, cy), 3u);
    CHECK_EQ(zoom.x1, depth.x0);
    CHECK_EQ(screen_pixel(r, screen, depth.x0 + 1, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, right, cy), 1u);

    // Off the button it rises, and let go there it does nothing.
    move_to(r, cx, zoom.y1 + 40);
    CHECK_EQ(screen_pixel(r, screen, zoom.x0, cy), 2u);
    CHECK_EQ(screen_pixel(r, screen, zoom.x1, cy), 1u);
    release(r, cx, zoom.y1 + 40);
    check_window_box(r, window, 100, 80, 300, 150);
    CHECK_EQ(drained_classes(r, window).size(), 0u);

    // Let go over it, the window zooms and the button rises with it.
    press(r, cx, cy);
    release(r, cx, cy);
    check_window_box(r, window, 20, 40, 120, 60);
    const Rect zoomed = zoom_button_of(r, window);
    CHECK_EQ(screen_pixel(r, screen, zoomed.x0 + 1, (zoomed.y0 + zoomed.y1) / 2), 3u);
}

void a_held_zoom_button_shows_pressed_on_a_modern_screen() {
    GfxRig r;
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(r, 8);
    const u32 screen = r.get32(window + wd_WScreen);
    const Rect zoom = zoom_button_of(r, window);
    const Rect depth = Intuition::depth_box_rect(100, 80, 300);
    const i32 cx = (zoom.x0 + zoom.x1) / 2;
    const i32 cy = (zoom.y0 + zoom.y1) / 2;

    CHECK(knob_shade(screen_pixel(r, screen, zoom.x0 + 1, cy)));
    press(r, cx, cy);
    CHECK(held_shade(screen_pixel(r, screen, zoom.x0 + 1, cy)));
    // The sheet's outline turns light and lets the body show through.
    CHECK_EQ(screen_pixel(r, screen, cx + 3, cy + 3), static_cast<u32>(chrome::kFrameLight));
    CHECK(held_shade(screen_pixel(r, screen, cx + 2, cy + 2)));
    CHECK(knob_shade(screen_pixel(r, screen, depth.x0 + 1, cy)));
    // Let go off the button, it rises and the window stays.
    move_to(r, cx, zoom.y1 + 40);
    release(r, cx, zoom.y1 + 40);
    CHECK(knob_shade(screen_pixel(r, screen, zoom.x0 + 1, cy)));
    check_window_box(r, window, 100, 80, 300, 150);
}

void zipwindow_and_changewindowbox_move_and_size_through_the_vectors() {
    GfxRig r;
    CHECK_EQ(intuition_lvo::MoveWindow, 168u);
    CHECK_EQ(intuition_lvo::SizeWindow, 288u);
    CHECK_EQ(intuition_lvo::ChangeWindowBox, 486u);
    CHECK_EQ(intuition_lvo::ZipWindow, 504u);
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(r, 2, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW);
    const std::vector<u32> resized{IDCMP_NEWSIZE, IDCMP_CHANGEWINDOW};
    const std::vector<u32> moved{IDCMP_CHANGEWINDOW};

    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ZipWindow), ExitReason::Halt);
    check_window_box(r, window, 20, 40, 120, 60);
    CHECK(drained_classes(r, window) == resized);
    r.cpu().a[0] = window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ZipWindow), ExitReason::Halt);
    check_window_box(r, window, 100, 80, 300, 150);
    CHECK(drained_classes(r, window) == resized);

    auto change = [&](i32 left, i32 top, i32 width, i32 height) {
        r.cpu().a[0] = window;
        r.cpu().d[0] = static_cast<u32>(left);
        r.cpu().d[1] = static_cast<u32>(top);
        r.cpu().d[2] = static_cast<u32>(width);
        r.cpu().d[3] = static_cast<u32>(height);
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ChangeWindowBox), ExitReason::Halt);
    };
    change(10, 20, 200, 90);
    check_window_box(r, window, 10, 20, 200, 90);
    CHECK(drained_classes(r, window) == resized);
    // A move alone, and a call that changes nothing.
    change(30, 50, 200, 90);
    check_window_box(r, window, 30, 50, 200, 90);
    CHECK(drained_classes(r, window) == moved);
    change(30, 50, 200, 90);
    CHECK_EQ(drained_classes(r, window).size(), 0u);
    // A box that moves and grows at once, and one that moves and shrinks,
    // ends where it was asked to, held to the screen.
    change(600, 380, 300, 100);
    check_window_box(r, window, 340, 300, 300, 100);
    CHECK(drained_classes(r, window) == resized);
    change(0, 0, 600, 380);
    check_window_box(r, window, 0, 0, 600, 380);
    CHECK(drained_classes(r, window) == resized);
    change(500, 300, 100, 60);
    check_window_box(r, window, 500, 300, 100, 60);
    CHECK(drained_classes(r, window) == resized);

    change(100, 100, 200, 90);
    drained_classes(r, window);
    r.cpu().a[0] = window;
    r.cpu().d[0] = 10;
    r.cpu().d[1] = static_cast<u32>(-4);
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::MoveWindow), ExitReason::Halt);
    check_window_box(r, window, 110, 96, 200, 90);
    CHECK(drained_classes(r, window) == moved);
    r.cpu().a[0] = window;
    r.cpu().d[0] = 20;
    r.cpu().d[1] = static_cast<u32>(-10);
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SizeWindow), ExitReason::Halt);
    check_window_box(r, window, 110, 96, 220, 80);
    CHECK(drained_classes(r, window) == resized);
}

void sizing_by_zoom_leaves_a_pending_newsize_alone_until_it_is_replied_to() {
    GfxRig r;
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(r, 2, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW);
    click_zoom(r, window);
    std::vector<u32> messages;
    CHECK_EQ(queued_classes(r, window, &messages).size(), 2u);
    // The program has not replied to the NEWSIZE when the window zooms back:
    // the reply brings the one the new size needs.
    click_zoom(r, window);
    const std::vector<u32> moved{IDCMP_CHANGEWINDOW};
    CHECK(queued_classes(r, window) == moved);
    for (const u32 msg : messages) {
        reply_msg(r, msg);
    }
    const std::vector<u32> again{IDCMP_NEWSIZE};
    CHECK(queued_classes(r, window) == again);
}

// The planes of the front screen are held from before a moved or sized
// window is composed in them until the rectangle has been reported.
void a_window_is_composed_with_the_planes_held() {
    struct Seen {
        i32 depth = 0;
        u32 holds = 0;
        u32 refreshes = 0;
        u32 bare_refreshes = 0;
    };
    GfxRig r;
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(r, 2, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW);
    Seen seen;
    r.display.plane_hold = hombre::PlaneHold{
        [](void* ctx, bool on) {
            Seen& at = *static_cast<Seen*>(ctx);
            at.depth += on ? 1 : -1;
            at.holds += on ? 1 : 0;
        },
        &seen};
    r.display.sink = hombre::DisplaySink{
        [](void* ctx, hombre::m68k::Machine&, u32, const hombre::Rect&) {
            Seen& at = *static_cast<Seen*>(ctx);
            ++at.refreshes;
            at.bare_refreshes += at.depth > 0 ? 0 : 1;
        },
        &seen};

    r.intuition.move_window_to(window, 130, 90);
    CHECK(seen.holds > 0);
    CHECK(seen.refreshes > 0);
    CHECK_EQ(seen.bare_refreshes, 0u);
    CHECK_EQ(seen.depth, 0);

    const u32 held = seen.holds;
    r.cpu().a[0] = window;
    r.cpu().d[0] = 20;
    r.cpu().d[1] = 10;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SizeWindow), ExitReason::Halt);
    CHECK(seen.holds > held);
    CHECK_EQ(seen.depth, 0);
}

// Writes every plane of a bitmap full, as a program with the display might.
void scribble_bitmap(GfxRig& r, u32 bitmap) {
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    const u32 rows = r.get16(bitmap + bm_Rows);
    const u32 depth = r.get8(bitmap + bm_Depth);
    for (u32 plane = 0; plane < depth; ++plane) {
        const u32 at = r.get32(bitmap + bm_Planes + plane * 4);
        for (u32 i = 0; i < bpr * rows; ++i) {
            r.put8(at + i, 0xFF);
        }
    }
}

// A program that owned the copper may have written over the screen, the
// backdrop and the frames of the Workbench's windows: the redraw brings
// them back, and a plain window keeps what it drew in its own bitmap.
void a_redraw_repairs_the_screen_backdrop_and_window_frames() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);

    put_new_window(r, kNewWindow, 80, 40, 200, 120,
                   WFLG_DRAGBAR | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET, 0, screen,
                   CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    fill_window_rect(r, window, 4, 16, 195, 115, 1);

    r.intuition.redraw_workbench_screen();
    const std::vector<u8> composed = screen_plane_bytes(r, screen);

    scribble_bitmap(r, screen + sc_BitMap);
    scribble_bitmap(r, r.get32(r.intuition.backdrop_rastport(screen) + rp_BitMap));
    // The program wrote over the window's frame too; the window itself drew
    // what lies inside it.
    const u32 window_bm = window_bitmap(r, window);
    const u32 bpr = r.get16(window_bm + bm_BytesPerRow);
    const u32 depth = r.get8(window_bm + bm_Depth);
    const u32 border_top = r.get8(window + wd_BorderTop);
    CHECK(border_top > 0);
    for (u32 plane = 0; plane < depth; ++plane) {
        const u32 at = r.get32(window_bm + bm_Planes + plane * 4);
        for (u32 i = 0; i < bpr * border_top; ++i) {
            r.put8(at + i, 0xFF);
        }
    }

    r.intuition.redraw_workbench_screen();

    CHECK(screen_plane_bytes(r, screen) == composed);
    CHECK_EQ(window_pixel(r, window, 100, 100), 1u);
    CHECK_EQ(screen_pixel(r, screen, 100, 100), 1u);
    CHECK_EQ(screen_pixel(r, screen, 300, 200), 0u);
}

// Only the Workbench screen is drawn again: a program's own screen keeps
// what it drew. A simple-refresh window is asked to draw itself again.
void a_redraw_keeps_a_programs_screen_and_asks_simple_refresh_windows() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);

    put_new_window(r, kNewWindow, 20, 40, 200, 100, WFLG_SIMPLE_REFRESH, 0, screen,
                   CUSTOMSCREEN);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_REFRESHWINDOW);
    const u32 simple = open_win(r, kNewWindow);
    CHECK(simple != 0);
    const u32 port = r.get32(simple + wd_UserPort);
    CHECK(port != 0);

    r.intuition.redraw_workbench_screen();
    const u32 refresh = get_msg(r, port);
    CHECK(refresh != 0);
    CHECK_EQ(r.get32(refresh + im_Class), IDCMP_REFRESHWINDOW);
    CHECK_EQ(r.get32(refresh + im_IDCMPWindow), simple);
    reply_msg(r, refresh);
    CHECK_EQ(get_msg(r, port), 0u);

    r.str(kTitle, "ProgramScreen");
    put_new_screen(r, kNewScreen, 320, 200, 8, 0, 1, kTitle);
    const u32 own = open_new(r, kNewScreen);
    CHECK(own != 0);
    CHECK_EQ(r.intuition.front_screen(), own);
    scribble_bitmap(r, own + sc_BitMap);
    const std::vector<u8> own_planes = screen_plane_bytes(r, own);

    r.intuition.redraw_workbench_screen();

    CHECK(screen_plane_bytes(r, own) == own_planes);
}

// A change of theme rewrites the chrome pens of the screens whose pens the
// program left alone, and paints their bars, frames and gadgets again.
void a_theme_change_recolours_and_repaints_the_chrome() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    r.str(kTitle, "Theme");
    put_new_window(r, kNewWindow, 80, 80, 200, 100,
                   WFLG_CLOSEGADGET | WFLG_ACTIVATE, kTitle, 0, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    const u32 hombro = colormap_rgb24(r, map, chrome::kActiveBar0);
    CHECK(hombro != 0xC4D9F5u);
    CHECK_EQ(screen_pixel(r, screen, 85, 81), static_cast<u32>(chrome::kFrameLight));
    const u32 width = r.get16(window + wd_Width);
    const u32 height = r.get16(window + wd_Height);
    const u32 left = r.get16(window + wd_LeftEdge);
    const u32 top = r.get16(window + wd_TopEdge);
    const u32 table = r.get32(map + cm_ColorTable);
    const u32 base[4] = {r.get16(table), r.get16(table + 2), r.get16(table + 4),
                         r.get16(table + 6)};

    r.intuition.set_theme(chrome::Theme::OS4);
    r.intuition.run_input();
    CHECK(chrome::theme() == chrome::Theme::OS4);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kActiveBar0), 0xC4D9F5u);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kInactiveBar1), 0xF2F0ECu);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kTitleInactive), 0x4A4C5Cu);
    CHECK_EQ(screen_pixel(r, screen, 85, 81), static_cast<u32>(chrome::kActiveBar2));
    CHECK_EQ(r.get16(window + wd_Width), width);
    CHECK_EQ(r.get16(window + wd_Height), height);
    CHECK_EQ(r.get16(window + wd_LeftEdge), left);
    CHECK_EQ(r.get16(window + wd_TopEdge), top);
    for (u32 pen = 0; pen < 4; ++pen) {
        CHECK_EQ(r.get16(table + pen * 2), base[pen]);
    }

    r.intuition.set_theme(chrome::Theme::Hombre);
    r.intuition.run_input();
    CHECK(chrome::theme() == chrome::Theme::Hombre);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kActiveBar0), hombro);
    CHECK_EQ(screen_pixel(r, screen, 85, 81), static_cast<u32>(chrome::kFrameLight));
}

// A screen whose program changed a chrome pen keeps every colour it has: the
// theme does not write over the ones it changed, nor over the others.
void a_theme_change_keeps_the_pens_a_program_changed() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    r.cpu().a[0] = screen + sc_ViewPort;
    r.cpu().d[0] = chrome::kActiveBar4;
    r.cpu().d[1] = 0xFF000000u;
    r.cpu().d[2] = 0u;
    r.cpu().d[3] = 0u;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB32), ExitReason::Halt);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kActiveBar4), 0xFF0000u);
    const u32 other = colormap_rgb24(r, map, chrome::kInactiveBar0);
    CHECK(other != 0xF7F5F2u);
    r.intuition.flush_palette();
    r.intuition.run_input();

    r.intuition.set_theme(chrome::Theme::OS4);
    r.intuition.run_input();
    CHECK_EQ(colormap_rgb24(r, map, chrome::kActiveBar4), 0xFF0000u);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kInactiveBar0), other);

    r.intuition.set_theme(chrome::Theme::Hombre);
    r.intuition.run_input();
    CHECK_EQ(colormap_rgb24(r, map, chrome::kActiveBar4), 0xFF0000u);
    CHECK_EQ(colormap_rgb24(r, map, chrome::kInactiveBar0), other);
}

// A type 8 palette reaches the derived chrome of the two themes that work
// theirs out from the pens.
void a_type_8_palette_reaches_the_derived_chrome() {
    for (const chrome::Theme theme : {chrome::Theme::OS4, chrome::Theme::Elementary}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        r.intuition.set_default_screen(screen);
        r.intuition.set_theme(theme);
        r.intuition.run_input();
        put_new_window(r, kNewWindow, 40, 40, 160, 80, WFLG_ACTIVATE, 0, screen,
                       CUSTOMSCREEN);
        const u32 window = open_win(r, kNewWindow);
        CHECK(window != 0);
        const chrome::Skin skin = theme == chrome::Theme::OS4 ? chrome::Skin::OS4
                                                               : chrome::Skin::Elementary;
        CHECK(r.intuition.gadget_skin(r.get32(window + ndk::wd_RPort)) == skin);
        const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
        const u32 before = colormap_rgb24(r, map, chrome::kTitleInactive);
        const u32 size = put_palette_pref(r, 1, 0x8080, 0x0000, 0x0000);
        set_iprefs(r, kIPrefs, size, 8);
        CHECK(colormap_rgb24(r, map, chrome::kTitleInactive) != before);
        r.intuition.set_theme(chrome::Theme::Hombre);
        r.intuition.run_input();
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

// On a screen of few planes, which keeps no shade tables, a palette change
// is seen once; the next compose asks for nothing more.
void a_palette_change_is_seen_once_on_few_planes() {
    for (const u32 depth : {1u, 2u, 4u, 8u}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, depth, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        put_new_window(r, kNewWindow, 40, 40, 200, 100, WFLG_ACTIVATE, 0, screen,
                       CUSTOMSCREEN);
        const u32 window = open_win(r, kNewWindow);
        CHECK(window != 0);
        r.intuition.run_input();
        r.cpu().a[0] = screen + ndk::sc_ViewPort;
        r.cpu().d[0] = 1;
        r.cpu().d[1] = 0x3;
        r.cpu().d[2] = 0x5;
        r.cpu().d[3] = 0x7;
        CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB4), ExitReason::Halt);
        r.intuition.flush_palette();
        r.intuition.run_input();
        r.cpu().a[0] = window;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshWindowFrame), ExitReason::Halt);
        r.intuition.run_input();
        CHECK(IntuitionTest::palette_seen(r.intuition, screen));
        r.cpu().a[0] = window;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshWindowFrame), ExitReason::Halt);
        CHECK_EQ(IntuitionTest::changes_waiting(r.intuition), 0u);
    }
}

// A palette loaded straight into the default screen's ColorMap reaches the
// chrome; one that writes the chrome pens takes the screen's ownership of
// them away, and a later theme change leaves them alone.
void load_rgb32_reaches_the_chrome_and_a_taken_palette_stays() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    r.intuition.set_theme(chrome::Theme::OS4);
    r.intuition.run_input();
    put_new_window(r, kNewWindow, 40, 40, 200, 100, WFLG_ACTIVATE, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + ndk::wd_RPort);
    CHECK(r.intuition.gadget_skin(rp) == chrome::Skin::OS4);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);

    const auto load = [&](u32 first, const u32* colours, u32 count) {
        const u32 table = r.exec.raw_alloc(4 + count * 12 + 4, MEMF_PUBLIC | MEMF_CLEAR);
        CHECK(table != 0);
        r.put32(table, (count << 16) | first);
        for (u32 i = 0; i < count; ++i) {
            r.put32(table + 4 + i * 12, ((colours[i] >> 16) & 0xFF) << 24);
            r.put32(table + 8 + i * 12, ((colours[i] >> 8) & 0xFF) << 24);
            r.put32(table + 12 + i * 12, (colours[i] & 0xFF) << 24);
        }
        r.cpu().a[0] = screen + ndk::sc_ViewPort;
        r.cpu().a[1] = table;
        CHECK_EQ(r.call(Base::Graphics, graphics_lvo::LoadRGB32), ExitReason::Halt);
        r.intuition.flush_palette();
        r.intuition.run_input();
    };

    const u32 title_before = colormap_rgb24(r, map, chrome::kTitleInactive);
    const u32 bases[4] = {0xAAAAAAu, 0x800000u, 0x101010u, 0xEEEEEEu};
    load(0, bases, 4);
    CHECK(colormap_rgb24(r, map, chrome::kTitleInactive) != title_before);

    const u32 taken[4] = {0x400000u, 0x400000u, 0x400000u, 0x400000u};
    load(220, taken, 4);
    CHECK_EQ(colormap_rgb24(r, map, 220), 0x400000u);
    CHECK(r.intuition.gadget_skin(rp) == chrome::Skin::Classic);
    r.intuition.set_theme(chrome::Theme::Hombre);
    r.intuition.run_input();
    CHECK_EQ(colormap_rgb24(r, map, 220), 0x400000u);

    // A RastPort over no screen has no chrome of its own to fall back on.
    r.cpu().d[0] = 16;
    r.cpu().d[1] = 8;
    r.cpu().d[2] = 8;
    r.cpu().d[3] = 0;
    r.cpu().a[0] = 0;
    const u32 bitmap = r.result(Base::Graphics, graphics_lvo::AllocBitMap);
    CHECK(bitmap != 0);
    const u32 loose = kData + 0x3000;
    r.cpu().a[1] = loose;
    r.call(Base::Graphics, graphics_lvo::InitRastPort);
    r.put32(loose + rp_BitMap, bitmap);
    // The skins that draw over their own windows' pens fall back to Classic
    // for a RastPort of no screen; the others keep their skin.
    for (u32 i = 0; i < chrome::kThemeCount; ++i) {
        const chrome::Theme theme = static_cast<chrome::Theme>(i);
        const chrome::Skin skin = chrome::theme_skin(theme);
        const chrome::Skin expected =
            skin == chrome::Skin::OS4 || skin == chrome::Skin::Elementary
                ? chrome::Skin::Classic
                : skin;
        chrome::set_theme(theme);
        CHECK(r.intuition.gadget_skin(loose) == expected);
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

// An OS4 window's borders take the active and inactive colours, and its
// border gadgets come back over them.
void os4_borders_follow_the_active_state() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    r.intuition.set_theme(chrome::Theme::OS4);
    r.intuition.run_input();
    put_new_window(r, kNewWindow, 80, 60, 200, 120,
                   WFLG_ACTIVATE | WFLG_SIZEGADGET, 0, screen, CUSTOMSCREEN);
    const u32 first = open_win(r, kNewWindow);
    CHECK(first != 0);
    put_new_window(r, kNewWindow, 320, 60, 120, 80, WFLG_ACTIVATE, 0, screen, CUSTOMSCREEN);
    const u32 second = open_win(r, kNewWindow);
    CHECK(second != 0);
    const i32 left = static_cast<i16>(r.get16(first + ndk::wd_LeftEdge));
    const i32 top = static_cast<i16>(r.get16(first + ndk::wd_TopEdge));
    const i32 width = static_cast<i16>(r.get16(first + ndk::wd_Width));
    const i32 height = static_cast<i16>(r.get16(first + ndk::wd_Height));
    CHECK_EQ(screen_pixel(r, screen, left + width - 2, top + 40),
             static_cast<u32>(chrome::kInactiveBar4));
    r.cpu().a[0] = first;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ActivateWindow), ExitReason::Halt);
    CHECK_EQ(screen_pixel(r, screen, left + width - 2, top + 40),
             static_cast<u32>(chrome::kActiveBar4));
    CHECK_EQ(screen_pixel(r, screen, left + width - 4, top + height - 10),
             static_cast<u32>(chrome::kFrameDark));
    r.intuition.set_theme(chrome::Theme::Hombre);
    r.intuition.run_input();
}

// A screen without chrome pens keeps its four base pens as the theme
// changes.
void a_theme_change_leaves_a_classic_screen_alone() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 320, 200, 4, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    u32 before[16]{};
    for (u32 pen = 0; pen < 16; ++pen) {
        before[pen] = colormap_rgb24(r, map, pen);
    }
    r.intuition.set_theme(chrome::Theme::Elementary);
    r.intuition.run_input();
    for (u32 pen = 0; pen < 16; ++pen) {
        CHECK_EQ(colormap_rgb24(r, map, pen), before[pen]);
    }
    r.intuition.set_theme(chrome::Theme::Hombre);
    r.intuition.run_input();
}

// A change between two themes leaves the screen as a fresh one of the new
// theme is: themes of one skin with pictures of their own repaint the bars
// and frames, and themes that draw the same ask for no repaint.
void a_theme_change_paints_the_pictures_of_the_new_theme() {
    for (u32 from_index = 0; from_index < chrome::kThemeCount; ++from_index) {
        for (u32 to_index = 0; to_index < chrome::kThemeCount; ++to_index) {
            if (from_index == to_index) {
                continue;
            }
            const chrome::Theme from = static_cast<chrome::Theme>(from_index);
            const chrome::Theme to = static_cast<chrome::Theme>(to_index);
            const auto scene = [](GfxRig& r, chrome::Theme first, chrome::Theme then) {
                put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
                const u32 screen = open_new(r, kNewScreen);
                CHECK(screen != 0);
                r.intuition.set_default_screen(screen);
                r.intuition.set_theme(first);
                r.intuition.run_input();
                r.str(kTitle, "Theme");
                put_new_window(r, kNewWindow, 80, 80, 200, 100,
                               WFLG_CLOSEGADGET | WFLG_DEPTHGADGET | WFLG_SIZEGADGET |
                                   WFLG_ACTIVATE,
                               kTitle, 0, CUSTOMSCREEN);
                CHECK(open_win(r, kNewWindow) != 0);
                r.intuition.set_theme(then);
                r.intuition.run_input();
                return screen;
            };
            GfxRig changed;
            const u32 changed_screen = scene(changed, from, to);
            GfxRig fresh;
            const u32 fresh_screen = scene(fresh, to, to);
            CHECK(chrome::theme() == to);
            CHECK(screen_plane_bytes(changed, changed_screen) ==
                  screen_plane_bytes(fresh, fresh_screen));
        }
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

// A theme is changed by the input task, never by whoever asks for it, and a
// pick back to the theme in use while another waits is kept.
void a_theme_change_waits_for_the_input_task() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    CHECK(chrome::theme() == chrome::Theme::Hombre);

    r.intuition.set_theme(chrome::Theme::OS4);
    CHECK(chrome::theme() == chrome::Theme::Hombre);
    r.intuition.set_theme(chrome::Theme::Hombre);
    r.intuition.run_input();
    CHECK(chrome::theme() == chrome::Theme::Hombre);

    r.intuition.set_theme(chrome::Theme::Elementary);
    r.intuition.run_input();
    CHECK(chrome::theme() == chrome::Theme::Elementary);
    r.intuition.set_theme(chrome::Theme::Hombre);
    r.intuition.run_input();
    CHECK(chrome::theme() == chrome::Theme::Hombre);
}

// A program that changes the four base pens of the Workbench screen leaves
// the chrome pens Intuition wrote as they were: a new theme still
// recolours them.
void a_theme_change_recolours_after_the_base_pens_change() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    const u32 colours = r.get32(map + cm_ColorTable);
    const u32 low = r.get32(map + cm_LowColorBits);
    const u32 hombre_bar = colormap_rgb24(r, map, chrome::kActiveBar0);
    for (u32 pen = 0; pen < 4; ++pen) {
        r.put16(colours + pen * 2, 0x0123 + pen);
        r.put16(low + pen * 2, 0x0456 + pen);
    }
    r.intuition.set_theme(chrome::Theme::OS4);
    r.intuition.run_input();
    CHECK(chrome::theme() == chrome::Theme::OS4);
    CHECK(colormap_rgb24(r, map, chrome::kActiveBar0) != hombre_bar);
    r.intuition.set_theme(chrome::Theme::Hombre);
    r.intuition.run_input();
}

// An Elementary button frame shows its pressed face while selected; with
// only its edges, it draws the border alone.
void an_elementary_button_frame_shows_its_pressed_face() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    r.cpu().a[0] = screen;
    CHECK(r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo) != 0);
    const u32 button = bo.new_object(
        bo.find_class_named("frameiclass"), 0,
        r.tags(kTagList, {{IA_FrameType, FRAME_BUTTON}, {IA_Width, 40}, {IA_Height, 14},
                          {TAG_DONE, 0}}));
    CHECK(button != 0);
    chrome::set_theme(chrome::Theme::Elementary);
    const i32 left = 40;
    const i32 top = 30;
    draw_image_state_at(r, rp, button, left, top, IDS_NORMAL);
    CHECK_EQ(window_pixel(r, window, left + 20, top + 7),
             static_cast<u32>(chrome::kInactiveBar0));
    draw_image_state_at(r, rp, button, left, top, IDS_SELECTED);
    CHECK_EQ(window_pixel(r, window, left + 20, top + 7),
             static_cast<u32>(chrome::kInactiveBar4));
    CHECK_EQ(window_pixel(r, window, left + 20, top + 1),
             static_cast<u32>(chrome::kInactiveBar5));
    CHECK_EQ(window_pixel(r, window, left, top + 7), static_cast<u32>(chrome::kTrack));

    // Only the edges: the inside keeps what the pressed face left there.
    const u32 set[] = {OM_SET, r.tags(kTagList, {{IA_EdgesOnly, 1}, {TAG_DONE, 0}}), 0};
    bo.send(bo.class_of(button), button, set, 3);
    draw_image_state_at(r, rp, button, left, top, IDS_NORMAL);
    CHECK_EQ(window_pixel(r, window, left + 20, top + 7),
             static_cast<u32>(chrome::kInactiveBar4));
    CHECK_EQ(window_pixel(r, window, left, top + 7), static_cast<u32>(chrome::kTrack));
    chrome::set_theme(chrome::Theme::Hombre);
    bo.dispose_object(button);
}

// The gadgets of a requester Request shows are drawn again in the new
// theme, over the window's own.
void a_requester_gadget_is_drawn_again_for_a_new_theme() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    put_new_window(r, kNewWindow, 50, 50, 300, 150, WFLG_ACTIVATE, 0, screen, CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    r.cpu().a[0] = screen;
    CHECK(r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo) != 0);
    const u32 button = bo.new_object(
        bo.find_class_named("frameiclass"), 0,
        r.tags(kTagList, {{IA_FrameType, FRAME_BUTTON}, {IA_Width, 60}, {IA_Height, 16},
                          {TAG_DONE, 0}}));
    CHECK(button != 0);
    const u32 req_gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, req_gad, 0, 10, 10, 60, 16, GFLG_GADGIMAGE, GACT_RELVERIFY | GACT_ENDGADGET,
               GTYP_BOOLGADGET | 0x1000, 0);
    r.put32(req_gad + gg_GadgetRender, button);
    const u32 req = kBuffer + 0x100;
    r.cpu().a[0] = req;
    r.call(Base::Intuition, intuition_lvo::InitRequester);
    r.put16(req + 4, 20);
    r.put16(req + 6, 30);
    r.put16(req + 8, 120);
    r.put16(req + 10, 60);
    r.put32(req + 16, req_gad);
    r.put8(req + 30, 0);
    r.cpu().a[0] = req;
    r.cpu().a[1] = window;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::Request), 1u);
    // The left edge of the button, half way down: 20,30 plus 10,10 plus 0,8.
    const i32 x = 30;
    const i32 y = 48;
    CHECK(window_pixel(r, window, x, y) != static_cast<u32>(chrome::kTrack));

    r.intuition.set_theme(chrome::Theme::Elementary);
    r.intuition.run_input();
    CHECK_EQ(window_pixel(r, window, x, y), static_cast<u32>(chrome::kTrack));

    r.intuition.set_theme(chrome::Theme::Hombre);
    r.intuition.run_input();
    CHECK(window_pixel(r, window, x, y) != static_cast<u32>(chrome::kTrack));
    r.cpu().a[0] = req;
    r.cpu().a[1] = window;
    r.call(Base::Intuition, intuition_lvo::EndRequest);
    bo.dispose_object(button);
}

// A system requester keeps its text, and its body is painted again in the
// new theme.
void a_requester_body_is_painted_again_for_a_new_theme() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 8, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    r.str(kEasyTitle, "R");
    r.str(kEasyText, "one\ntwo");
    r.str(kEasyGadgets, "OK");
    put_easy(r, kEasy, 0, kEasyTitle, kEasyText, kEasyGadgets);
    const u32 window = build_requester(r, 0, kEasy, 0, 0);
    CHECK(window != 0);
    CHECK_EQ(IntuitionTest::text_runs(r.intuition, window), 2u);
    CHECK(IntuitionTest::text_bytes(r.intuition, window) != 0);
    const Rect stored = IntuitionTest::text_box(r.intuition, window);
    CHECK(stored.x1 > stored.x0 && stored.y1 > stored.y0);

    const Rect button = IntuitionTest::button(r.intuition, window, 0);
    CHECK(button.x1 >= button.x0 && button.y1 >= button.y0);
    const i32 x = button.x0 + 1;
    const i32 y = button.y0 + 1;
    CHECK_EQ(window_pixel(r, window, x, y), static_cast<u32>(chrome::kFrameLight));

    r.intuition.set_theme(chrome::Theme::Elementary);
    r.intuition.run_input();
    CHECK_EQ(window_pixel(r, window, x, y), static_cast<u32>(chrome::kTrack));
    CHECK_EQ(IntuitionTest::text_runs(r.intuition, window), 2u);

    r.intuition.set_theme(chrome::Theme::Hombre);
    r.intuition.run_input();
    CHECK_EQ(window_pixel(r, window, x, y), static_cast<u32>(chrome::kFrameLight));
}

// The field of a requester's text is as wide as its row of buttons, and the
// lines stand in its middle as one block.
void a_requesters_text_is_centred_over_its_buttons() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    r.str(kEasyTitle, "R");
    r.str(kEasyText, "HH\nHHHHHH");
    r.str(kEasyGadgets, "A long button|A long button|A long button");
    put_easy(r, kEasy, 0, kEasyTitle, kEasyText, kEasyGadgets);
    const u32 window = build_requester(r, 0, kEasy, 0, 0);
    CHECK(window != 0);
    const Rect field = IntuitionTest::text_box(r.intuition, window);
    CHECK_EQ(field.x0, IntuitionTest::button(r.intuition, window, 0).x0);
    CHECK_EQ(field.x1, IntuitionTest::button(r.intuition, window, 2).x1);

    const u32 paper = window_pixel(r, window, field.x0 + 4, field.y0 + 4);
    std::vector<i32> starts;
    i32 first = field.x1;
    i32 last = field.x0;
    for (i32 y = field.y0 + 3; y <= field.y1 - 3; ++y) {
        i32 start = -1;
        for (i32 x = field.x0 + 3; x <= field.x1 - 3; ++x) {
            if (window_pixel(r, window, x, y) != paper) {
                start = start < 0 ? x : start;
                last = std::max(last, x);
            }
        }
        if (start >= 0) {
            starts.push_back(start);
            first = std::min(first, start);
        }
    }
    CHECK(starts.size() >= 14);
    CHECK_EQ(starts.front(), starts.back());
    const i32 before = first - field.x0;
    const i32 after = field.x1 - last;
    CHECK(before > 40);
    CHECK(before - after <= 2 && after - before <= 2);
}

void a_borderless_backdrop_window_draws_into_its_screens_bitmap() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 0, 30, 300, 200, WFLG_BACKDROP | WFLG_BORDERLESS, 0, screen,
                   CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    const u32 layer = r.get32(window + wd_WLayer);
    CHECK_EQ(r.get32(rp + rp_BitMap), screen + sc_BitMap);
    CHECK_EQ(r.get32(layer + ly_SuperBitMap), 0u);

    fill_window_rect(r, window, 5, 5, 20, 20, 3);
    CHECK_EQ(screen_pixel(r, screen, 10, 40), 3u);
    CHECK_EQ(window_pixel(r, window, 10, 10), 3u);

    const u32 bitmap = screen + sc_BitMap;
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    for (u32 plane = 0; plane < 2; ++plane) {
        r.put8(r.get32(bitmap + bm_Planes + plane * 4) + 100 * bpr + (40 / 8), 0xFF);
    }
    CHECK_EQ(screen_pixel(r, screen, 42, 100), 3u);

    put_new_window(r, kNewWindow, 20, 80, 100, 60, WFLG_BORDERLESS, 0, screen, CUSTOMSCREEN);
    const u32 front = open_win(r, kNewWindow);
    CHECK(front != 0);
    fill_window_rect(r, front, 0, 0, 99, 59, 1);
    CHECK_EQ(screen_pixel(r, screen, 42, 100), 1u);
    r.intuition.close_window(front);
    CHECK_EQ(screen_pixel(r, screen, 42, 100), 3u);
}

void drawing_through_a_shared_window_keeps_the_windows_in_front() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 backdrop = open_covering_backdrop(r, screen);
    put_new_window(r, kNewWindow, 100, 100, 120, 80, WFLG_BORDERLESS, 0, screen, CUSTOMSCREEN);
    const u32 front = open_win(r, kNewWindow);
    CHECK(front != 0);
    fill_window_rect(r, front, 0, 0, 119, 79, 1);
    CHECK_EQ(screen_pixel(r, screen, 150, 150), 1u);

    fill_window_rect(r, backdrop, 0, 0, 639, 399, 2);
    CHECK_EQ(screen_pixel(r, screen, 150, 150), 1u);
    CHECK_EQ(screen_pixel(r, screen, 50, 250), 2u);
    r.intuition.close_window(front);
    CHECK_EQ(screen_pixel(r, screen, 150, 150), 2u);
}

void a_menu_stays_over_a_shared_window_and_what_it_covered_comes_back() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 quiet_tags = r.tags(kTagList, {{SA_Quiet, 1}, {TAG_DONE, 0}});
    const u32 screen = open_tags(r, kNewScreen, quiet_tags);
    CHECK(screen != 0);
    put_two_title_strip(r);
    put_new_window(r, kNewWindow, 0, 0, 640, 400,
                   WFLG_BACKDROP | WFLG_BORDERLESS | WFLG_ACTIVATE, 0, screen, CUSTOMSCREEN);
    r.put32(kNewWindow + nw_IDCMPFlags, kMenuIdcmp);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    CHECK_EQ(r.get32(r.get32(window + wd_RPort) + rp_BitMap), screen + sc_BitMap);
    set_strip(r, window, kMenuA);

    menu_press(r, 30, 50);
    CHECK_EQ(window_message(r, window), 0u);
    CHECK_EQ(screen_pixel(r, screen, 300, 5), 2u);
    CHECK_EQ(screen_pixel(r, screen, 300, 14), 1u);
    fill_window_rect(r, window, 0, 0, 639, 399, 3);
    CHECK_EQ(screen_pixel(r, screen, 300, 5), 2u);
    CHECK_EQ(screen_pixel(r, screen, 300, 14), 1u);
    menu_release(r, 30, 50);
    CHECK_EQ(screen_pixel(r, screen, 300, 5), 3u);
    CHECK_EQ(screen_pixel(r, screen, 300, 14), 3u);
    const u32 msg = window_message(r, window);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_MENUPICK);
    reply_msg(r, msg);
}

void only_borderless_backdrop_windows_on_their_own_screen_share_it() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    const u32 screen_bitmap = screen + sc_BitMap;
    const auto not_shared = [&](u32 window) {
        CHECK(window != 0);
        const u32 rp = r.get32(window + wd_RPort);
        CHECK(r.get32(rp + rp_BitMap) != screen_bitmap);
    };

    put_new_window(r, kNewWindow, 20, 30, 200, 100, WFLG_BACKDROP, 0, screen, CUSTOMSCREEN);
    not_shared(open_win(r, kNewWindow));

    put_new_window(r, kNewWindow, 20, 30, 200, 100, WFLG_BORDERLESS, 0, screen, CUSTOMSCREEN);
    not_shared(open_win(r, kNewWindow));

    put_new_window(r, kNewWindow, 20, 30, 200, 100,
                   WFLG_BACKDROP | WFLG_BORDERLESS | WFLG_GIMMEZEROZERO, 0, screen, CUSTOMSCREEN);
    not_shared(open_win(r, kNewWindow));

    const u32 super = make_super_bitmap(r, kData + 0x3000, 64, 40);
    put_new_window(r, kNewWindow, 20, 30, 100, 80,
                   WFLG_BACKDROP | WFLG_BORDERLESS | WFLG_SUPER_BITMAP, 0, screen, CUSTOMSCREEN);
    const u32 super_tags = r.tags(kTagList, {{WA_SuperBitMap, super}, {TAG_DONE, 0}});
    const u32 super_window = open_win_tags(r, kNewWindow, super_tags);
    not_shared(super_window);
    CHECK_EQ(r.get32(super_window + wd_Flags) & WFLG_REFRESHBITS, WFLG_SUPER_BITMAP);

    r.intuition.set_default_screen(screen);
    put_new_window(r, kNewWindow, 20, 30, 200, 100, WFLG_BACKDROP | WFLG_BORDERLESS, 0, screen,
                   CUSTOMSCREEN);
    not_shared(open_win(r, kNewWindow));
}

void a_screen_buffer_ends_the_sharing() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 0, 0, 200, 100, WFLG_BACKDROP | WFLG_BORDERLESS, 0, screen,
                   CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    CHECK_EQ(r.get32(rp + rp_BitMap), screen + sc_BitMap);

    const u32 bitmap = screen + sc_BitMap;
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    for (u32 plane = 0; plane < 2; ++plane) {
        const u32 at = r.get32(bitmap + bm_Planes + plane * 4) + 20 * bpr + 1;
        r.put8(at, r.get8(at) | (0x80u >> 2));
    }
    CHECK_EQ(screen_pixel(r, screen, 10, 20), 3u);

    const u32 sb = alloc_buffer(r, screen, SB_SCREEN_BITMAP);
    CHECK(sb != 0);
    const u32 now_bitmap = r.get32(rp + rp_BitMap);
    CHECK(now_bitmap != screen + sc_BitMap);
    CHECK_EQ(r.get32(r.get32(window + wd_WLayer) + ly_SuperBitMap), now_bitmap);
    CHECK_EQ(window_pixel(r, window, 10, 20), 3u);
}

void a_moved_shared_window_keeps_its_writes() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    put_new_window(r, kNewWindow, 0, 30, 200, 100, WFLG_BACKDROP | WFLG_BORDERLESS, 0, screen,
                   CUSTOMSCREEN);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 rp = r.get32(window + wd_RPort);
    CHECK_EQ(r.get32(rp + rp_BitMap), screen + sc_BitMap);

    const u32 bitmap = screen + sc_BitMap;
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    for (u32 plane = 0; plane < 2; ++plane) {
        r.put8(r.get32(bitmap + bm_Planes + plane * 4) + 80 * bpr + 1, 0xFF);
    }
    CHECK_EQ(screen_pixel(r, screen, 10, 80), 3u);

    r.cpu().a[0] = window;
    r.cpu().d[0] = 48;
    r.cpu().d[1] = 20;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::MoveWindow), ExitReason::Halt);
    CHECK_EQ(r.get32(rp + rp_BitMap), screen + sc_BitMap);
    CHECK_EQ(screen_pixel(r, screen, 8 + 48 + 2, 100), 3u);
    fill_window_rect(r, window, 0, 0, 9, 9, 1);
    CHECK_EQ(screen_pixel(r, screen, 48, 50), 1u);
}

// A display that keeps the colour table of one screen.
struct CopperDisplay {
    u32 screen = 0;
    u32 swaps = 0;
    u32 takes = 0;
    CopperTable* table = nullptr;
    u32 redraws = 0;
    u32 redraw_screen = 0;
    u32 before_rgb = 0;

    CopperSink sink() {
        return CopperSink{[](void* ctx, u32 screen, CopperTable* table) {
                              CopperDisplay& display = *static_cast<CopperDisplay*>(ctx);
                              display.screen = screen;
                              ++display.swaps;
                              display.takes += table == nullptr ? 1 : 0;
                              return std::exchange(display.table, table);
                          },
                          this, true,
                          [](void* ctx, m68k::Machine&, u32 screen, const CopperTable& before) {
                              CopperDisplay& display = *static_cast<CopperDisplay*>(ctx);
                              ++display.redraws;
                              display.before_rgb = before.colours[0].rgb;
                              display.redraw_screen = screen;
                          }};
    }
};

constexpr u32 kColor00 = 0x180;
constexpr u32 kColor05 = 0x18A;
constexpr u32 kBplcon0 = 0x100;
constexpr u32 kBplcon1 = 0x102;
constexpr u32 kBplcon3 = 0x106;
constexpr u32 kBplcon4 = 0x10C;
constexpr u32 kBpl1mod = 0x108;
constexpr u32 kBpl1pth = 0x0E0;
constexpr u32 kSpr0pth = 0x120;

// A UCopList in memory of its own, which CloseScreen frees.
u32 new_ucop(GfxRig& r, u32 n) {
    const u32 ucl = r.exec.alloc_mem(ndk::UCopList_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    r.cpu().a[0] = ucl;
    r.cpu().d[0] = n;
    CHECK(r.result(Base::Graphics, graphics_lvo::UCopperListInit) != 0);
    return ucl;
}

void ucop_add(GfxRig& r, u32 ucl, i32 lvo, u32 first, u32 second) {
    r.cpu().a[1] = ucl;
    r.cpu().d[0] = first;
    r.cpu().d[1] = second;
    CHECK_EQ(r.result(Base::Graphics, lvo), 1u);
    r.cpu().a[1] = ucl;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::CBump), ExitReason::Halt);
}

void ucop_move(GfxRig& r, u32 ucl, u32 reg, u32 value) {
    ucop_add(r, ucl, graphics_lvo::CMove, reg, value);
}

void ucop_wait(GfxRig& r, u32 ucl, i32 v, u32 h = 0) {
    ucop_add(r, ucl, graphics_lvo::CWait, static_cast<u32>(v), h);
}

void rethink(GfxRig& r) {
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::RethinkDisplay), 0u);
}

u32 copper_screen(GfxRig& r, u32 height, u32 modes, u32 depth = 2) {
    put_new_screen(r, kNewScreen, 640, height, depth, 0, 1, 0);
    r.put16(kNewScreen + ns_ViewModes, modes);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    return screen;
}

void close_copper_screen(GfxRig& r, u32 screen) {
    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
}

void a_copper_gradient_needs_only_the_row_table() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires);
    const u32 ucl = new_ucop(r, 8);
    for (u32 row = 0; row < 4; ++row) {
        ucop_wait(r, ucl, static_cast<i32>(row));
        ucop_move(r, ucl, kColor00, 0xF00 - row * 0x100);
    }
    r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
    rethink(r);
    CHECK(display.table != nullptr && display.table->colours.size() == 4);
    CHECK(!IntuitionTest::copper_full(r.intuition, screen));
    close_copper_screen(r, screen);
}

void only_a_bplcon3_change_that_shows_needs_the_chip_set() {
    constexpr u32 kDualPlayfield = 0x0400;
    const struct {
        u32 modes;
        u32 value;
        bool full;
    } cases[] = {
        {kViewHires, 0x2E00, false},
        {kViewHires, 0x2C01, false},
        {kViewHires, 0x2033, false},
        {kViewHires, 0x2C40, true},
        {kViewHires | kDualPlayfield, 0x2E00, false},
        {kViewHires | kDualPlayfield, 0x2200, true},
    };
    for (const auto& c : cases) {
        GfxRig r;
        CopperDisplay display;
        r.display.copper = display.sink();
        const u32 screen = copper_screen(r, 200, kViewHires);
        r.put16(screen + sc_ViewPort + vp_Modes, c.modes);
        const u32 ucl = new_ucop(r, 4);
        ucop_wait(r, ucl, 0);
        ucop_move(r, ucl, kBplcon3, c.value);
        ucop_move(r, ucl, kColor00, 0xF00);
        r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
        rethink(r);
        CHECK(IntuitionTest::copper_full(r.intuition, screen) == c.full);
        CHECK((display.table == nullptr) == c.full);
        CHECK((r.graphics.system_cop2_list() != r.graphics.system_view_list()) == c.full);
        if (!c.full) {
            CHECK_EQ(display.table->colours.size(), 1u);
            CHECK_EQ(display.table->colours[0].pen, 32u);
        }
        close_copper_screen(r, screen);
    }
}

void mid_line_copper_moves_need_the_chip_set() {
    const struct {
        u32 reg;
        u32 value;
    } cases[] = {
        {kColor00, 0xF00},
        {kBplcon1, 0x0011},
        {kBpl1mod, 0x0010},
        {kBpl1pth, 0x0010},
        {kSpr0pth, 0x0010},
        {kBplcon0, 0x1200},
    };
    for (const auto& c : cases) {
        GfxRig r;
        CopperDisplay display;
        r.display.copper = display.sink();
        const u32 screen = copper_screen(r, 200, kViewHires);
        const u32 ucl = new_ucop(r, 4);
        ucop_wait(r, ucl, 11, 100);
        ucop_move(r, ucl, c.reg, c.value);
        r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
        rethink(r);
        CHECK(IntuitionTest::copper_full(r.intuition, screen));
        CHECK(display.table == nullptr);
        CHECK(r.graphics.system_cop2_list() != r.graphics.system_view_list());
        close_copper_screen(r, screen);
    }
}

// The frame line at which the screens' copper list makes the move, 0 when
// it makes none.
u32 screens_list_moves(GfxRig& r, u32 reg, u32 value) {
    const u32 list = r.graphics.system_cop2_list();
    if (list == r.graphics.system_view_list()) {
        return 0;
    }
    u32 line = 0;
    for (u32 i = 0; i < 1000 && r.get32(list + i * 4) != 0xFFFFFFFE; ++i) {
        const u32 instruction = r.get32(list + i * 4);
        if ((instruction & 0x10000) != 0) {
            line = instruction >> 24;
        } else if (instruction == (reg << 16 | value)) {
            return line;
        }
    }
    return 0;
}

// Whether the screens' copper list makes the move on any line.
bool screens_list_makes(GfxRig& r, u32 reg, u32 value) {
    const u32 list = r.graphics.system_cop2_list();
    for (u32 i = 0; i < 1000 && r.get32(list + i * 4) != 0xFFFFFFFE; ++i) {
        if (r.get32(list + i * 4) == (reg << 16 | value)) {
            return list != r.graphics.system_view_list();
        }
    }
    return false;
}

// A UCopList that the chip set has to show, for the move in mid line.
u32 mid_line_ucop(GfxRig& r, u32 reg, u32 value) {
    const u32 ucl = new_ucop(r, 4);
    ucop_wait(r, ucl, 11, 100);
    ucop_move(r, ucl, reg, value);
    return ucl;
}

void a_new_user_copper_list_waits_for_RethinkDisplay() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires);
    const u32 ucop = screen + sc_ViewPort + vp_UCopIns;
    const u32 first = mid_line_ucop(r, kBplcon1, 0x0011);
    const u32 second = mid_line_ucop(r, kBplcon1, 0x0033);
    r.put32(ucop, first);
    rethink(r);
    CHECK_EQ(screens_list_moves(r, kBplcon1, 0x0011), 0x2Cu + 11);
    r.put32(ucop, second);
    move(r, screen, 20);
    CHECK_EQ(screens_list_moves(r, kBplcon1, 0x0011), 0x2Cu + 20 + 11);
    CHECK_EQ(screens_list_moves(r, kBplcon1, 0x0033), 0u);
    CHECK_EQ(r.get32(ucop), second);
    rethink(r);
    CHECK_EQ(screens_list_moves(r, kBplcon1, 0x0011), 0u);
    CHECK_EQ(screens_list_moves(r, kBplcon1, 0x0033), 0x2Cu + 20 + 11);
    r.graphics.free_cop_list_lvo(r.get32(first + ucl_FirstCopList));
    close_copper_screen(r, screen);
}

void a_screen_keeps_its_copper_list_behind_another() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires);
    const u32 ucop = screen + sc_ViewPort + vp_UCopIns;
    r.put32(ucop, mid_line_ucop(r, kBplcon1, 0x0011));
    rethink(r);
    CHECK(screens_list_moves(r, kBplcon1, 0x0011) != 0);
    const u32 other = copper_screen(r, 200, kViewHires);
    CHECK_EQ(screens_list_moves(r, kBplcon1, 0x0011), 0u);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    r.cpu().a[0] = screen;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ScreenToFront), ExitReason::Halt);
    CHECK(screens_list_moves(r, kBplcon1, 0x0011) != 0);
    close_copper_screen(r, screen);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    close_copper_screen(r, other);
}

// The planes of a screen behind the front one are held while it is composed
// only when the screens' copper list shows them too.
void planes_behind_the_front_screen_are_held_for_the_chip_set() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    put_zoom_box(r, 20, 40, 120, 60);
    const u32 window = open_zoom_window(r, 2, IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW);
    const u32 front = copper_screen(r, 200, kViewHires);
    move(r, front, 100);
    u32 holds = 0;
    r.display.plane_hold = hombre::PlaneHold{
        [](void* ctx, bool on) { *static_cast<u32*>(ctx) += on ? 1 : 0; }, &holds};
    r.intuition.move_window_to(window, 130, 90);
    CHECK_EQ(r.get16(window + wd_LeftEdge), 130u);
    CHECK_EQ(holds, 0u);
    r.put32(front + sc_ViewPort + vp_UCopIns, mid_line_ucop(r, kBplcon1, 0x0011));
    rethink(r);
    CHECK(screens_list_moves(r, kBplcon1, 0x0011) != 0);
    holds = 0;
    r.intuition.move_window_to(window, 20, 40);
    CHECK(holds > 0);
    close_copper_screen(r, front);
}

// A display that cannot show the chip set's picture gets the colours alone.
void a_display_without_the_chip_set_gets_the_row_table() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    r.display.copper.chipset = false;
    const u32 screen = copper_screen(r, 200, kViewHires);
    const u32 ucl = mid_line_ucop(r, kBplcon1, 0x0011);
    ucop_wait(r, ucl, 20);
    ucop_move(r, ucl, kColor00, 0xF00);
    r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
    rethink(r);
    CHECK(IntuitionTest::copper_full(r.intuition, screen));
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    CHECK(display.table != nullptr && display.table->colours.size() == 1);
    move(r, screen, 20);
    CHECK(display.table != nullptr);
    close_copper_screen(r, screen);
    CHECK(display.table == nullptr);
}

// The colours of a screen shown by its row table come back to the display
// after another screen beside it needed the chip set.
void a_row_table_is_kept_while_the_chip_set_shows_the_screens() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 simple = copper_screen(r, 200, kViewHires);
    const u32 ucl = new_ucop(r, 4);
    ucop_wait(r, ucl, 11);
    ucop_move(r, ucl, kColor00, 0xF00);
    r.put32(simple + sc_ViewPort + vp_UCopIns, ucl);
    rethink(r);
    CHECK(display.table != nullptr);
    const u32 full = copper_screen(r, 200, kViewHires);
    move(r, full, 100);
    r.put32(full + sc_ViewPort + vp_UCopIns, mid_line_ucop(r, kBplcon1, 0x0011));
    rethink(r);
    CHECK(screens_list_moves(r, kBplcon1, 0x0011) != 0);
    CHECK(screens_list_moves(r, kColor00, 0xF00) != 0);
    CHECK(display.table == nullptr);
    move(r, full, 10);
    close_copper_screen(r, full);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    CHECK_EQ(display.screen, simple);
    CHECK(display.table != nullptr && display.table->colours.size() == 1);
    close_copper_screen(r, simple);
    CHECK(display.table == nullptr);
}

void RethinkDisplay_takes_a_screens_copper_colours() {
    GfxRig r;
    const u32 before = heap_capacity(r);
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires);
    rethink(r);
    CHECK_EQ(display.swaps, 0u);

    // The palette loads over what comes more than two lines above the top.
    const u32 ucl = new_ucop(r, 4);
    ucop_move(r, ucl, kBplcon3, 0x0E00);
    ucop_move(r, ucl, kColor00, 0xF00);
    ucop_wait(r, ucl, -3);
    ucop_move(r, ucl, kColor00, 0xF00);
    ucop_wait(r, ucl, -2);
    ucop_move(r, ucl, kColor00, 0xFF0);
    ucop_wait(r, ucl, 11);
    ucop_move(r, ucl, kColor00 + 2, 0x0F0);
    ucop_wait(r, ucl, 20);
    ucop_move(r, ucl, kBplcon3, 0x2C00);
    ucop_move(r, ucl, kColor00, 0x00F);
    // The beam is past this line already.
    ucop_wait(r, ucl, 5);
    ucop_move(r, ucl, kBplcon3, 0xEE00);
    ucop_move(r, ucl, kColor00 + 62, 0x123);
    ucop_wait(r, ucl, 10000, 255);
    r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
    r.refreshes.clear();
    rethink(r);
    CHECK_EQ(display.swaps, 1u);
    CHECK_EQ(display.screen, screen);
    const CopperColour want[] = {{0, 0, false, 0xFFFF00},
                                 {11, 1, false, 0x00FF00},
                                 {20, 32, false, 0x0000FF},
                                 {20, 255, true, 0x010203}};
    CHECK(display.table != nullptr &&
          std::equal(std::begin(want), std::end(want), display.table->colours.begin(),
                     display.table->colours.end()));
    CHECK(!r.refreshes.empty());
    CHECK_EQ(r.refreshed_screens.back(), screen);

    close_copper_screen(r, screen);
    CHECK_EQ(display.swaps, 2u);
    CHECK(display.table == nullptr);
    CHECK_EQ(heap_capacity(r), before);
}

void copper_waits_of_a_laced_screen_count_its_rows() {
    for (const bool lace : {false, true}) {
        GfxRig r;
        CopperDisplay display;
        r.display.copper = display.sink();
        const u32 screen = copper_screen(r, 400, kViewHires | (lace ? kViewLace : 0));
        const u32 ucl = new_ucop(r, 8);
        for (const i32 row : {10, 199, 397}) {
            ucop_wait(r, ucl, row);
            ucop_move(r, ucl, kColor00, 0xF00);
        }
        r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
        rethink(r);
        CHECK(display.table != nullptr && display.table->colours.size() == 3);
        CHECK_EQ(display.table->colours[0].row, 10u);
        CHECK_EQ(display.table->colours[1].row, lace ? 200u : 199u);
        CHECK_EQ(display.table->colours[2].row, lace ? 398u : 397u);
        close_copper_screen(r, screen);
    }
}

void freed_copper_lists_leave_the_display() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires);
    const u32 before = heap_capacity(r);
    const u32 ucl = new_ucop(r, 4);
    ucop_wait(r, ucl, 0);
    ucop_move(r, ucl, kColor00, 0xF00);
    r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
    rethink(r);
    CHECK(display.table != nullptr);
    // Without memory for the colours the screen shows none.
    {
        const FailingMemory none(0);
        rethink(r);
        CHECK(display.table == nullptr);
    }
    rethink(r);
    CHECK(display.table != nullptr);
    r.cpu().a[0] = screen + sc_ViewPort;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::FreeVPortCopLists), ExitReason::Halt);
    CHECK_EQ(heap_capacity(r), before);
    rethink(r);
    CHECK(display.table == nullptr);
    const u32 swaps = display.swaps;
    rethink(r);
    CHECK_EQ(display.swaps, swaps);
    close_copper_screen(r, screen);
}

void a_mid_line_colour_keeps_its_column_in_high_res() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    r.display.copper.chipset = false;
    const u32 screen = copper_screen(r, 200, kViewHires);
    const u32 ucl = new_ucop(r, 4);
    ucop_wait(r, ucl, 11, 100);
    ucop_move(r, ucl, kColor00, 0xF00);
    r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
    rethink(r);
    CHECK(display.table != nullptr);
    CHECK_EQ(display.table->colours.size(), 1u);
    CHECK_EQ(display.table->colours[0].row, 11u);
    CHECK_EQ(display.table->colours[0].x, 150u);
    close_copper_screen(r, screen);
}

void a_laced_screen_has_lace_two() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 400, kViewHires | kViewLace);
    const u32 ucl = new_ucop(r, 4);
    ucop_wait(r, ucl, 10);
    ucop_move(r, ucl, kColor00, 0xF00);
    r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
    rethink(r);
    CHECK(display.table != nullptr);
    CHECK_EQ(display.table->lace, 2u);
    close_copper_screen(r, screen);
}

void other_registers_go_beyond_on_planar_screens() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires);
    const u32 ucl = new_ucop(r, 4);
    ucop_wait(r, ucl, 0);
    ucop_move(r, ucl, kSpr0pth, 0x1234);
    r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
    rethink(r);
    CHECK(IntuitionTest::copper_beyond(r.intuition, screen));
    close_copper_screen(r, screen);
}

void a_same_size_buffer_swap_keeps_the_copper_table() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires);
    const u32 ucl = new_ucop(r, 4);
    ucop_wait(r, ucl, 0);
    ucop_move(r, ucl, kColor00, 0xF00);
    r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
    rethink(r);
    CHECK(display.table != nullptr);
    CopperTable* const kept = display.table;
    const u32 swaps = display.swaps;
    const u32 copy = alloc_buffer(r, screen, SB_COPY_BITMAP);
    CHECK(copy != 0);
    r.cpu().a[0] = screen;
    r.cpu().a[1] = copy;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ChangeScreenBuffer), 1u);
    CHECK_EQ(display.swaps, swaps);
    CHECK(display.table == kept);
    r.cpu().a[0] = screen;
    r.cpu().a[1] = copy;
    r.call(Base::Intuition, intuition_lvo::FreeScreenBuffer);
    close_copper_screen(r, screen);
}

void a_laced_screen_takes_the_row_table() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 400, kViewHires | kViewLace);
    const u32 ucl = mid_line_ucop(r, kBplcon1, 0x0011);
    r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
    rethink(r);
    CHECK(display.table != nullptr);
    CHECK(!display.table->rows.empty());
    CHECK_EQ(display.table->lace, 2u);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    close_copper_screen(r, screen);
}

void laced_screens_use_the_chip_set_when_beyond_the_table() {
    constexpr u32 kDualPlayfield = 0x0400;
    const struct {
        u32 modes;
        u32 reg;
        u32 value;
    } cases[] = {
        {kViewHires | kViewLace, kSpr0pth, 0x0010},
        {kViewHires | kViewLace | display_modes::kViewHam, kBplcon1, 0x0011},
        {kViewHires | kViewLace | kDualPlayfield, kBplcon1, 0x0011},
    };
    for (const auto& c : cases) {
        GfxRig r;
        CopperDisplay display;
        r.display.copper = display.sink();
        const u32 screen = copper_screen(r, 400, kViewHires | kViewLace);
        r.put16(screen + sc_ViewPort + vp_Modes, c.modes);
        const u32 ucl = mid_line_ucop(r, c.reg, c.value);
        r.put32(screen + sc_ViewPort + vp_UCopIns, ucl);
        rethink(r);
        CHECK(r.graphics.system_cop2_list() != r.graphics.system_view_list());
        CHECK(display.table == nullptr);
        close_copper_screen(r, screen);
    }
}

void a_laced_screen_returns_to_its_table_behind_a_full_screen() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 laced = copper_screen(r, 400, kViewHires | kViewLace);
    r.put32(laced + sc_ViewPort + vp_UCopIns, mid_line_ucop(r, kBplcon1, 0x0011));
    rethink(r);
    CHECK(display.table != nullptr);
    CHECK(!display.table->rows.empty());

    const u32 front = copper_screen(r, 200, kViewHires);
    move(r, front, 100);
    r.put32(front + sc_ViewPort + vp_UCopIns, mid_line_ucop(r, kBplcon1, 0x0033));
    rethink(r);
    CHECK(r.graphics.system_cop2_list() != r.graphics.system_view_list());
    CHECK(screens_list_moves(r, kBplcon1, 0x0011) != 0);
    CHECK(screens_list_moves(r, kBplcon1, 0x0033) != 0);
    CHECK(display.table == nullptr);

    close_copper_screen(r, front);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    CHECK(display.table != nullptr);
    CHECK(!display.table->rows.empty());
    CHECK_EQ(display.table->lace, 2u);
    close_copper_screen(r, laced);
    CHECK(display.table == nullptr);
}

void attach_second_playfield(GfxRig& r, u32 screen, u32 height, u32 depth = 3) {
    constexpr u32 kBytesPerRow = 80;
    const u32 vp = screen + sc_ViewPort;
    const u32 ras = r.get32(vp + vp_RasInfo);
    const u32 second_bitmap = r.exec.raw_alloc(BitMap_SIZEOF, MEMF_CHIP | MEMF_CLEAR);
    const u32 second_planes =
        r.exec.raw_alloc(kBytesPerRow * height * depth, MEMF_CHIP | MEMF_CLEAR);
    const u32 second_ras = r.exec.raw_alloc(RasInfo_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(second_bitmap != 0 && second_planes != 0 && second_ras != 0);
    r.put16(second_bitmap + bm_BytesPerRow, kBytesPerRow);
    r.put16(second_bitmap + bm_Rows, height);
    r.put8(second_bitmap + bm_Depth, depth);
    for (u32 plane = 0; plane < depth; ++plane) {
        r.put32(second_bitmap + bm_Planes + plane * 4,
                second_planes + plane * kBytesPerRow * height);
    }
    r.put32(second_ras + ri_BitMap, second_bitmap);
    r.put32(ras + ri_Next, second_ras);
}

// A screen whose ViewPort has a second playfield needs the chip set even
// without a user copper list, laced or not.
void a_dual_playfield_screen_uses_the_chip_set() {
    constexpr u32 kDualPlayfield = 0x0400;
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 400, kViewHires | kViewLace, 4);
    const u32 vp = screen + sc_ViewPort;
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 4u);
    CHECK_EQ(r.get16(r.get32(vp + vp_ColorMap) + cm_Count), 32u);
    attach_second_playfield(r, screen, 400);
    const auto set_dual = [&](bool on) {
        r.put16(vp + vp_Modes, kViewHires | kViewLace | (on ? kDualPlayfield : 0));
        r.cpu().a[0] = screen;
        CHECK_EQ(r.result(Base::Intuition, intuition_lvo::MakeScreen), 0u);
        rethink(r);
    };
    set_dual(true);
    CHECK(r.graphics.system_cop2_list() != r.graphics.system_view_list());
    CHECK(display.table == nullptr);
    CHECK(!IntuitionTest::copper_full(r.intuition, screen));
    set_dual(false);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    set_dual(true);
    CHECK(r.graphics.system_cop2_list() != r.graphics.system_view_list());
    close_copper_screen(r, screen);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    CHECK(display.table == nullptr);
}

// Removing the second playfield gives the screen its row table back.
void a_dual_playfield_screen_returns_to_its_row_table() {
    constexpr u32 kDualPlayfield = 0x0400;
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires, 4);
    const u32 vp = screen + sc_ViewPort;
    const u32 ucl = new_ucop(r, 4);
    ucop_wait(r, ucl, 0);
    ucop_move(r, ucl, kColor00, 0xF00);
    r.put32(vp + vp_UCopIns, ucl);
    rethink(r);
    CHECK(display.table != nullptr);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    attach_second_playfield(r, screen, 200);
    const auto set_dual = [&](bool on) {
        r.put16(vp + vp_Modes, kViewHires | (on ? kDualPlayfield : 0));
        r.cpu().a[0] = screen;
        CHECK_EQ(r.result(Base::Intuition, intuition_lvo::MakeScreen), 0u);
        rethink(r);
    };
    set_dual(true);
    CHECK(r.graphics.system_cop2_list() != r.graphics.system_view_list());
    CHECK(display.table == nullptr);
    set_dual(false);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    CHECK(display.table != nullptr);
    close_copper_screen(r, screen);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    CHECK(display.table == nullptr);
}

// Each way a program has a changed ViewPort of its screen shown again takes
// the new offsets of both playfields.
void a_dual_playfield_screen_scrolls() {
    constexpr u32 kDualPlayfield = 0x0400;
    enum class Way { Remake, Rethink, Merge, Scroll };
    for (const Way way : {Way::Remake, Way::Rethink, Way::Merge, Way::Scroll}) {
        GfxRig r;
        CopperDisplay display;
        r.display.copper = display.sink();
        const u32 screen = copper_screen(r, 200, kViewHires, 2);
        const u32 vp = screen + sc_ViewPort;
        attach_second_playfield(r, screen, 200, 2);
        r.put16(vp + vp_Modes, kViewHires | kDualPlayfield);
        rethink(r);
        CHECK(screens_list_makes(r, kBplcon1, 0x0000));
        const u32 ras = r.get32(vp + vp_RasInfo);
        r.put16(ras + ri_RxOffset, 4);
        r.put16(r.get32(ras + ri_Next) + ri_RxOffset, 10);
        if (way == Way::Remake) {
            CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RemakeDisplay), ExitReason::Halt);
        } else if (way == Way::Rethink) {
            r.cpu().a[0] = screen;
            CHECK_EQ(r.call(Base::Intuition, intuition_lvo::MakeScreen), ExitReason::Halt);
            rethink(r);
        } else if (way == Way::Scroll) {
            r.cpu().a[0] = vp;
            CHECK_EQ(r.call(Base::Graphics, graphics_lvo::ScrollVPort), ExitReason::Halt);
        } else {
            const u32 view = r.result(Base::Intuition, intuition_lvo::ViewAddress);
            r.cpu().a[0] = view;
            r.cpu().a[1] = vp;
            CHECK_EQ(r.result(Base::Graphics, graphics_lvo::MakeVPort), 0u);
            r.cpu().a[1] = view;
            CHECK_EQ(r.result(Base::Graphics, graphics_lvo::MrgCop), 0u);
        }
        CHECK(!screens_list_makes(r, kBplcon1, 0x0000));
        // Hires pixels are half a step of the delay: 8 - 2 and 8 - 5.
        CHECK(screens_list_makes(r, kBplcon1, 0x0036));
        close_copper_screen(r, screen);
    }
}

// A dual playfield screen goes behind another and comes back.
void a_dual_playfield_screen_goes_behind_another() {
    constexpr u32 kDualPlayfield = 0x0400;
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires, 2);
    const u32 vp = screen + sc_ViewPort;
    attach_second_playfield(r, screen, 200, 2);
    r.put16(vp + vp_Modes, kViewHires | kDualPlayfield);
    // Its user copper list comes along.
    r.put32(vp + vp_UCopIns, mid_line_ucop(r, kColor05, 0x0ABC));
    rethink(r);
    CHECK_EQ(screens_list_moves(r, kColor05, 0x0ABC), 0x2Cu + 11);
    const u32 other = copper_screen(r, 200, kViewHires);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    r.cpu().a[0] = screen;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ScreenToFront), ExitReason::Halt);
    CHECK_EQ(screens_list_moves(r, kColor05, 0x0ABC), 0x2Cu + 11);
    move(r, screen, 20);
    CHECK_EQ(screens_list_moves(r, kColor05, 0x0ABC), 0x2Cu + 20 + 11);
    CHECK(screens_list_makes(r, kBplcon0, 0xC600));
    close_copper_screen(r, screen);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    close_copper_screen(r, other);
}

// A screen of few planes has the colours of a second playfield too, and the
// pens a program is given are still those its pixels can have.
void a_shallow_screen_has_colours_past_its_pens() {
    constexpr u32 kDualPlayfield = 0x0400;
    constexpr u32 kColor09 = 0x192;
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires, 2);
    const u32 vp = screen + sc_ViewPort;
    const u32 map = r.get32(vp + vp_ColorMap);
    attach_second_playfield(r, screen, 200, 2);
    r.put16(vp + vp_Modes, kViewHires | kDualPlayfield);
    rethink(r);
    CHECK(!screens_list_makes(r, kColor09, 0x1A3));
    r.cpu().a[0] = vp;
    r.cpu().d[0] = 9;
    r.cpu().d[1] = 0x1;
    r.cpu().d[2] = 0xA;
    r.cpu().d[3] = 0x3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB4), ExitReason::Halt);
    CHECK(screens_list_makes(r, kColor09, 0x1A3));
    CHECK_EQ(colormap_rgb24(r, map, 9), 0x11AA33u);
    const auto find = [&](u32 max_pen) {
        r.cpu().a[3] = map;
        r.cpu().d[1] = 0x11111111;
        r.cpu().d[2] = 0xAAAAAAAA;
        r.cpu().d[3] = 0x33333333;
        r.cpu().d[4] = max_pen;
        return r.result(Base::Graphics, graphics_lvo::FindColor);
    };
    CHECK(find(0xFFFFFFFF) < 4);
    CHECK_EQ(find(31), 9u);
    const auto obtain = [&](u32 pen) {
        r.cpu().a[0] = map;
        r.cpu().d[0] = pen;
        r.cpu().d[1] = 0x11111111;
        r.cpu().d[2] = 0xAAAAAAAA;
        r.cpu().d[3] = 0x33333333;
        r.cpu().d[4] = 0;
        return r.result(Base::Graphics, graphics_lvo::ObtainPen);
    };
    CHECK_EQ(obtain(9), 0xFFFFFFFFu);
    r.cpu().a[0] = map;
    r.cpu().a[1] = 0;
    r.cpu().d[1] = 0x11111111;
    r.cpu().d[2] = 0xAAAAAAAA;
    r.cpu().d[3] = 0x33333333;
    const u32 best = r.result(Base::Graphics, graphics_lvo::ObtainBestPenA);
    CHECK(best < 4 || best == 0xFFFFFFFF);
    close_copper_screen(r, screen);
}

void set_colour_base(GfxRig& r, u32 screen, u32 tag, u32 base) {
    r.cpu().a[0] = r.get32(screen + sc_ViewPort + vp_ColorMap);
    r.cpu().a[1] = r.tags(kTagList, {{tag, base}, {TAG_DONE, 0}});
    CHECK_EQ(r.result(Base::Graphics, graphics_lvo::VideoControl), 0u);
    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::MakeScreen), 0u);
    rethink(r);
}

// Only the chip set shows a screen's pens in the colours from another base
// on, and the colours set later reach its list.
void a_screen_with_a_colour_base_uses_the_chip_set() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires, 4);
    const u32 vp = screen + sc_ViewPort;
    rethink(r);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    set_colour_base(r, screen, VTAG_PF1_BASE_SET, 16);
    CHECK(screens_list_makes(r, kBplcon4, 0x1011));
    CHECK(display.table == nullptr);

    r.cpu().a[0] = vp;
    r.cpu().d[0] = 21;
    r.cpu().d[1] = 0x1;
    r.cpu().d[2] = 0xA;
    r.cpu().d[3] = 0x3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB4), ExitReason::Halt);
    CHECK(screens_list_makes(r, kColor00 + 21 * 2, 0x1A3));
    const auto obtain = [&](i32 lvo, u32 pen, u32 red) {
        r.cpu().a[0] = r.get32(vp + vp_ColorMap);
        r.cpu().a[1] = 0;
        r.cpu().d[0] = pen;
        r.cpu().d[1] = red;
        r.cpu().d[2] = 0x56565656;
        r.cpu().d[3] = 0x78787878;
        r.cpu().d[4] = 0;
        return r.result(Base::Graphics, lvo);
    };
    const u32 pen = obtain(graphics_lvo::ObtainPen, 0xFFFFFFFF, 0x34343434);
    CHECK(pen < 16);
    CHECK(screens_list_makes(r, kColor00 + pen * 2, 0x357));
    CHECK(screens_list_makes(r, kColor00 + pen * 2, 0x468));
    const u32 best = obtain(graphics_lvo::ObtainBestPenA, 0, 0x9A9A9A9A);
    CHECK(best < 16);
    CHECK(screens_list_makes(r, kColor00 + best * 2, 0x957));
    CHECK(screens_list_makes(r, kColor00 + best * 2, 0xA68));

    set_colour_base(r, screen, VTAG_PF1_BASE_SET, 0);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    // Playfield 2's base moves nothing on a screen without one.
    set_colour_base(r, screen, VTAG_PF2_BASE_SET, 16);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    attach_second_playfield(r, screen, 200, 4);
    r.put16(vp + vp_Modes, kViewHires | 0x0400);
    rethink(r);
    CHECK(screens_list_makes(r, kBplcon3, 0x1000));
    CHECK(screens_list_makes(r, kBplcon4, 0x0011));
    close_copper_screen(r, screen);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
}

// The Workbench taking another mode keeps its ColorMap's settings.
void a_new_screen_mode_keeps_the_colour_bases() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_new(r, kNewScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    CHECK_EQ(r.get16(map + cm_Bp_0_base), 0u);
    CHECK_EQ(r.get16(map + cm_Bp_1_base), 8u);
    set_colour_base(r, screen, VTAG_PF1_BASE_SET, 4);
    set_colour_base(r, screen, VTAG_PF2_BASE_SET, 16);
    send_screen_mode(r, kModeHighRes, 0xFFFF, 0xFFFF, 3);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 3u);
    CHECK_EQ(r.get16(map + cm_Bp_0_base), 4u);
    CHECK_EQ(r.get16(map + cm_Bp_1_base), 16u);
}

// The palette preferences reach a screen the chip set shows, past its
// planes' pens too.
void palette_preferences_reach_the_chip_sets_list() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires, 4);
    r.intuition.set_default_screen(screen);
    set_colour_base(r, screen, VTAG_PF1_BASE_SET, 16);
    CHECK(screens_list_makes(r, kBplcon4, 0x1011));
    const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
    for (const u32 pen : {1u, 21u}) {
        const u32 size = put_palette_pref(r, pen, 0x1212, 0x3434, 0x5656);
        set_iprefs(r, kIPrefs, size, 8);
        const u32 rgb = colormap_rgb24(r, map, pen);
        CHECK_EQ(rgb, 0x123456u);
        CHECK(screens_list_makes(r, kColor00 + pen * 2, 0x135));
        CHECK(screens_list_makes(r, kColor00 + pen * 2, 0x246));
        put_palette_pref(r, pen, 0x6565, 0x4343, 0x2121);
        set_iprefs(r, kIPrefs, size, 8);
        CHECK(!screens_list_makes(r, kColor00 + pen * 2, 0x135));
        CHECK(screens_list_makes(r, kColor00 + pen * 2, 0x642));
        CHECK(screens_list_makes(r, kColor00 + pen * 2, 0x531));
    }
    r.intuition.set_default_screen(0);
    close_copper_screen(r, screen);
}

// A screen with a moved sprite colour base uses the chip set, and the
// colours set on those entries reach its list.
void a_screen_with_a_sprite_base_uses_the_chip_set() {
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    put_new_screen(r, kNewScreen, 640, 200, 7, 0, 1, 0);
    r.put16(kNewScreen + ns_ViewModes, kViewHires);
    const u32 screen = open_tags(r, kNewScreen, r.tags(kTagList, {{SA_ColorMapEntries, 64},
                                                                 {TAG_DONE, 0}}));
    CHECK(screen != 0);
    const u32 vp = screen + sc_ViewPort;
    const u32 map = r.get32(vp + vp_ColorMap);
    rethink(r);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    set_colour_base(r, screen, VTAG_SPEVEN_BASE_SET, 32);
    CHECK(screens_list_makes(r, kBplcon4, 0x0021));
    CHECK(display.table == nullptr);
    set_colour_base(r, screen, VTAG_SPODD_BASE_SET, 48);
    CHECK(screens_list_makes(r, kBplcon4, 0x0023));
    CHECK(screens_list_makes(r, kBplcon3, 0x2C00));
    CHECK(screens_list_makes(r, kBplcon3, 0x2E00));

    r.cpu().a[0] = vp;
    r.cpu().d[0] = 37;
    r.cpu().d[1] = 0x1;
    r.cpu().d[2] = 0xA;
    r.cpu().d[3] = 0x3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB4), ExitReason::Halt);
    CHECK_EQ(colormap_rgb24(r, map, 37), 0x11AA33u);
    CHECK(screens_list_makes(r, kColor00 + (37 % 32) * 2, 0x1A3));

    r.cpu().a[0] = vp;
    r.cpu().d[0] = 57;
    r.cpu().d[1] = 0x12345678;
    r.cpu().d[2] = 0x9ABCDEF0;
    r.cpu().d[3] = 0xFEDCBA98;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB32), ExitReason::Halt);
    CHECK_EQ(colormap_rgb24(r, map, 57), 0x129AFEu);
    const u32 odd_reg = kColor00 + (57 % 32) * 2;
    CHECK(screens_list_makes(r, odd_reg, 0x19F));
    CHECK(screens_list_makes(r, odd_reg, 0x2AE));

    r.cpu().a[0] = map;
    r.cpu().a[1] = 0;
    r.cpu().d[0] = 49;
    r.cpu().d[1] = 0x34343434;
    r.cpu().d[2] = 0x56565656;
    r.cpu().d[3] = 0x78787878;
    r.cpu().d[4] = 0;
    CHECK_EQ(r.result(Base::Graphics, graphics_lvo::ObtainPen), 49u);
    CHECK_EQ(colormap_rgb24(r, map, 49), 0x345678u);
    const u32 pen_reg = kColor00 + (49 % 32) * 2;
    CHECK(screens_list_makes(r, pen_reg, 0x357));
    CHECK(screens_list_makes(r, pen_reg, 0x468));

    set_colour_base(r, screen, VTAG_SPEVEN_BASE_SET, 16);
    set_colour_base(r, screen, VTAG_SPODD_BASE_SET, 16);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    // Within the same 16 colours nothing moves.
    set_colour_base(r, screen, VTAG_SPODD_BASE_SET, 24);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
    close_copper_screen(r, screen);
    CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
}

// SA_ColorMapEntries sizes the screen's ColorMap and its tables, between the
// fewest a screen has today and 256 entries.
void a_screen_colour_map_takes_the_entries_it_asks_for() {
    struct Case {
        u32 depth;
        u32 entries;
        bool tagged;
        u32 count;
    };
    const Case cases[] = {
        {2, 0, false, 32},  {2, 0, true, 32},    {2, 16, true, 32},
        {2, 31, true, 32},  {2, 33, true, 33},   {2, 64, true, 64},
        {3, 64, true, 64},  {5, 64, true, 64},   {8, 64, true, 256},
        {2, 256, true, 256}, {2, 257, true, 256}, {2, 300, true, 256},
        {8, 300, true, 256}, {2, 0xFFFFFFFF, true, 256},
    };
    for (const Case& c : cases) {
        GfxRig r;
        const u32 free_before = r.exec.free_bytes();
        put_new_screen(r, kNewScreen, 64, 32, c.depth, 0, 1, 0);
        const u32 tags = c.tagged
                             ? r.tags(kTagList, {{SA_ColorMapEntries, c.entries}, {TAG_DONE, 0}})
                             : r.tags(kTagList, {{TAG_DONE, 0}});
        const u32 screen = open_tags(r, kNewScreen, tags);
        CHECK(screen != 0);
        const u32 vp = screen + sc_ViewPort;
        const u32 map = r.get32(vp + vp_ColorMap);
        CHECK_EQ(r.get16(map + cm_Count), c.count);
        if (c.depth == 2 && c.count >= 48) {
            CHECK_EQ(colormap_rgb24(r, map, 47), 0xAAAAAAu);
        }
        const u32 last = c.count - 1;
        r.cpu().a[0] = vp;
        r.cpu().d[0] = last;
        r.cpu().d[1] = 0x1;
        r.cpu().d[2] = 0xA;
        r.cpu().d[3] = 0x3;
        CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB4), ExitReason::Halt);
        CHECK_EQ(colormap_rgb24(r, map, last), 0x11AA33u);
        r.cpu().a[0] = screen;
        CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
        CHECK_EQ(r.exec.free_bytes(), free_before);
    }
}

// Palette loads write the whole ColorMap, past the 32 entries a shallow
// screen used to have.
void palette_loads_write_the_real_colour_count() {
    constexpr u32 kPalette = kData + 0x2A00;
    constexpr u32 kTable = kData + 0x2A80;
    GfxRig r;
    put_new_screen(r, kNewScreen, 64, 32, 2, 0, 1, 0);
    const u32 screen = open_tags(r, kNewScreen, r.tags(kTagList, {{SA_ColorMapEntries, 64},
                                                                 {TAG_DONE, 0}}));
    CHECK(screen != 0);
    const u32 vp = screen + sc_ViewPort;
    const u32 map = r.get32(vp + vp_ColorMap);
    for (u32 i = 0; i < 64; ++i) {
        r.put16(kPalette + i * 2, 0xABC);
    }
    r.cpu().a[0] = vp;
    r.cpu().a[1] = kPalette;
    r.cpu().d[0] = 64;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::LoadRGB4), ExitReason::Halt);
    CHECK_EQ(colormap_rgb24(r, map, 63), 0xAABBCCu);

    r.put32(kTable, 1u << 16 | 63);
    r.put32(kTable + 4, 0x12000000);
    r.put32(kTable + 8, 0x34000000);
    r.put32(kTable + 12, 0x56000000);
    r.put32(kTable + 16, 0);
    r.cpu().a[0] = vp;
    r.cpu().a[1] = kTable;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::LoadRGB32), ExitReason::Halt);
    CHECK_EQ(colormap_rgb24(r, map, 63), 0x123456u);
}

// The Workbench taking another mode keeps the ColorMap's entries.
void a_new_screen_mode_keeps_the_colour_map_entries() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 screen = open_tags(r, kNewScreen, r.tags(kTagList, {{SA_ColorMapEntries, 64},
                                                                 {TAG_DONE, 0}}));
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    const u32 vp = screen + sc_ViewPort;
    const u32 map = r.get32(vp + vp_ColorMap);
    CHECK_EQ(r.get16(map + cm_Count), 64u);
    send_screen_mode(r, kModeHighRes, 0xFFFF, 0xFFFF, 3);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 3u);
    CHECK_EQ(r.get16(map + cm_Count), 64u);
    r.cpu().a[0] = vp;
    r.cpu().d[0] = 63;
    r.cpu().d[1] = 0x1;
    r.cpu().d[2] = 0xA;
    r.cpu().d[3] = 0x3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB4), ExitReason::Halt);
    CHECK_EQ(colormap_rgb24(r, map, 63), 0x11AA33u);

    send_screen_mode(r, kModeHighRes, 0xFFFF, 0xFFFF, 8);
    CHECK_EQ(reset_workbench(r), screen);
    CHECK_EQ(r.get8(screen + sc_BitMap + bm_Depth), 8u);
    CHECK_EQ(r.get16(map + cm_Count), 256u);
    r.cpu().a[0] = vp;
    r.cpu().d[0] = 255;
    r.cpu().d[1] = 0x1;
    r.cpu().d[2] = 0xA;
    r.cpu().d[3] = 0x3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB4), ExitReason::Halt);
    CHECK_EQ(colormap_rgb24(r, map, 255), 0x11AA33u);
}

// A deep screen's ColorMap has all 256 entries whatever SA_ColorMapEntries
// asks for.
void a_deep_screen_colour_map_has_256_entries() {
    constexpr u32 kMiB = 1024 * 1024;
    GfxRig r;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 listed = display_modes::hombre_id(0, display_modes::kAnyDepth);
    const u32 screen = open_tags(r, 0, r.tags(kTagList, {{SA_DisplayID, listed},
                                                         {SA_Depth, 8},
                                                         {SA_ColorMapEntries, 32},
                                                         {TAG_DONE, 0}}));
    CHECK(screen != 0);
    const u32 vp = screen + sc_ViewPort;
    const u32 map = r.get32(vp + vp_ColorMap);
    CHECK_EQ(r.get16(map + cm_Count), 256u);
    r.cpu().a[0] = vp;
    r.cpu().d[0] = 255;
    r.cpu().d[1] = 0x1;
    r.cpu().d[2] = 0xA;
    r.cpu().d[3] = 0x3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB4), ExitReason::Halt);
    CHECK_EQ(colormap_rgb24(r, map, 255), 0x11AA33u);
    r.cpu().a[0] = screen;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
    display_modes::configure_hombre(0, 0, 0);
}

// SA_VideoControl's tags are applied to the ColorMap as the screen opens, so
// its colour bases show from the first frame.
void a_screen_applies_video_control_tags_as_it_opens() {
    constexpr u32 kControl = kData + 0x2C00;
    GfxRig r;
    CopperDisplay display;
    r.display.copper = display.sink();
    r.tags(kControl, {{VTAG_SPEVEN_BASE_SET, 32}, {VTAG_SPODD_BASE_SET, 48},
                      {VTAG_PF1_BASE_SET, 4}, {TAG_DONE, 0}});
    put_new_screen(r, kNewScreen, 640, 200, 6, 0, 1, 0);
    r.put16(kNewScreen + ns_ViewModes, kViewHires);
    const u32 screen = open_tags(r, kNewScreen, r.tags(kTagList, {{SA_ColorMapEntries, 64},
                                                                 {SA_VideoControl, kControl},
                                                                 {TAG_DONE, 0}}));
    CHECK(screen != 0);
    const u32 vp = screen + sc_ViewPort;
    const u32 map = r.get32(vp + vp_ColorMap);
    CHECK_EQ(r.get16(map + cm_Bp_0_base), 4u);
    CHECK_EQ(r.get16(map + cm_Bp_1_base), 8u);
    CHECK_EQ(r.get16(map + cm_SpriteBase_Even), 32u);
    CHECK_EQ(r.get16(map + cm_SpriteBase_Odd), 48u);
    CHECK(r.graphics.system_cop2_list() != r.graphics.system_view_list());
    CHECK(display.table == nullptr);
    CHECK(screens_list_makes(r, kBplcon4, 0x0423));
    CHECK(screens_list_makes(r, kBplcon3, 0x2C00));
    r.cpu().a[0] = vp;
    r.cpu().d[0] = 37;
    r.cpu().d[1] = 0x1;
    r.cpu().d[2] = 0xA;
    r.cpu().d[3] = 0x3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB4), ExitReason::Halt);
    CHECK(screens_list_makes(r, kColor00 + (37 % 32) * 2, 0x1A3));
    close_copper_screen(r, screen);
}

// A bad SA_VideoControl pointer is read quietly and not kept: no program's
// run ends, and later calls still work.
void a_bad_video_control_pointer_ends_no_program() {
    constexpr u32 kOutside = 0xFFFFFF00;
    constexpr u32 kTaskA = kData + 0x900;
    constexpr u32 kTaskB = kData + 0x980;
    for (const u32 bad : {kOutside, kTagList + 1}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 200, 2, 0, 1, 0);
        r.exec.set_this_task(kTaskA);
        const u32 screen = open_tags(r, kNewScreen, r.tags(kTagList, {{SA_VideoControl, bad},
                                                                     {TAG_DONE, 0}}));
        CHECK(screen != 0);
        const u32 map = r.get32(screen + sc_ViewPort + vp_ColorMap);
        CHECK_EQ(r.get16(map + cm_Bp_0_base), 0u);
        CHECK_EQ(r.get16(map + cm_SpriteBase_Even), 16u);
        r.exec.set_this_task(kTaskB);
        put_new_screen(r, kNewScreen, 320, 100, 2, 0, 1, 0);
        const u32 other = open_new(r, kNewScreen);
        CHECK(other != 0);
        r.cpu().a[0] = other;
        CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
        r.exec.set_this_task(kTaskA);
        r.cpu().a[0] = screen;
        CHECK_EQ(r.result(Base::Intuition, intuition_lvo::CloseScreen), 1u);
    }
}

// A program may free its second RasInfo or never set it: other programs'
// calls look at every screen, and must not end with its faults.
void a_stale_second_playfield_ends_nobody() {
    constexpr u32 kDualPlayfield = 0x0400;
    constexpr u32 kOutside = 0xFFFFFF00;
    enum class Broken { Next, BitMap, Planes };
    for (const Broken broken : {Broken::Next, Broken::BitMap, Broken::Planes}) {
        for (const u32 address : {kOutside, kNewScreen + 1}) {
            GfxRig r;
            CopperDisplay display;
            r.display.copper = display.sink();
            const u32 screen = copper_screen(r, 200, kViewHires, 2);
            const u32 vp = screen + sc_ViewPort;
            attach_second_playfield(r, screen, 200, 2);
            const u32 next = r.get32(vp + vp_RasInfo) + ri_Next;
            const u32 second = r.get32(next);
            if (broken == Broken::Next) {
                r.put32(next, address);
            } else if (broken == Broken::BitMap) {
                r.put32(second + ri_BitMap, address);
            } else {
                r.put32(r.get32(second + ri_BitMap) + bm_Planes, address);
            }
            r.put16(vp + vp_Modes, kViewHires | kDualPlayfield);
            rethink(r);
            CHECK_EQ(r.graphics.system_cop2_list(), r.graphics.system_view_list());
            const u32 other = copper_screen(r, 200, kViewHires);
            for (const u32 lvo : {intuition_lvo::ScreenToBack, intuition_lvo::ScreenToFront}) {
                r.cpu().a[0] = other;
                CHECK_EQ(r.call(Base::Intuition, lvo), ExitReason::Halt);
            }
            close_copper_screen(r, other);
            close_copper_screen(r, screen);
        }
    }
}

void a_second_copper_list_redraws_and_the_first_refreshes() {
    GfxRig r;
    const u32 before_heap = heap_capacity(r);
    CopperDisplay display;
    r.display.copper = display.sink();
    const u32 screen = copper_screen(r, 200, kViewHires);
    const u32 vp = screen + sc_ViewPort;
    const u32 first = new_ucop(r, 4);
    ucop_wait(r, first, 0);
    ucop_move(r, first, kColor00, 0xF00);
    r.put32(vp + vp_UCopIns, first);
    r.refreshes.clear();
    rethink(r);
    CHECK_EQ(display.redraws, 0u);
    CHECK(!r.refreshes.empty());
    CHECK(display.table != nullptr);
    r.cpu().a[0] = vp;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::FreeVPortCopLists), ExitReason::Halt);

    const u32 second = new_ucop(r, 4);
    ucop_wait(r, second, 0);
    ucop_move(r, second, kColor00, 0x00F);
    r.put32(vp + vp_UCopIns, second);
    r.refreshes.clear();
    rethink(r);
    CHECK_EQ(display.redraws, 1u);
    CHECK_EQ(display.redraw_screen, screen);
    // The old table stays on the display until the new one takes its place.
    CHECK_EQ(display.takes, 0u);
    CHECK_EQ(display.swaps, 2u);
    CHECK_EQ(display.before_rgb, 0xFF0000u);
    CHECK(r.refreshes.empty());
    CHECK(display.table != nullptr);
    r.cpu().a[0] = vp;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::FreeVPortCopLists), ExitReason::Halt);

    r.refreshes.clear();
    rethink(r);
    CHECK_EQ(display.redraws, 1u);
    CHECK(!r.refreshes.empty());
    CHECK(display.table == nullptr);
    close_copper_screen(r, screen);
    CHECK_EQ(heap_capacity(r), before_heap);
}

// A screen change gives the display back from a list a program wrote into
// LOFlist, and leaves the system's end where it is.
void screen_changes_give_back_a_program_list() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    const u32 gfx = r.base(Base::Graphics);
    const u32 system_end = r.graphics.system_view_list();
    const u32 program_list = r.graphics.system_copper_list();
    CHECK(program_list != system_end);
    const auto lof = [&r, gfx] { return r.get32(gfx + 50); };
    const auto program_stands = [&r, gfx, program_list] { r.put32(gfx + 50, program_list); };
    const auto system_stands = [&r, gfx, system_end] { r.put32(gfx + 50, system_end); };

    program_stands();
    const u32 first = open_new(r, kNewScreen);
    CHECK(first != 0);
    CHECK_EQ(lof(), system_end);
    system_stands();
    const u32 second = open_new(r, kNewScreen);
    CHECK(second != 0);
    CHECK_EQ(lof(), system_end);

    program_stands();
    move(r, second, 10);
    CHECK_EQ(r.get16(second + sc_TopEdge), 10u);
    CHECK_EQ(lof(), system_end);
    system_stands();
    move(r, second, 10);
    CHECK_EQ(r.get16(second + sc_TopEdge), 20u);
    CHECK_EQ(lof(), system_end);

    program_stands();
    r.cpu().a[0] = first;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ScreenToFront), ExitReason::Halt);
    CHECK_EQ(r.intuition.front_screen(), first);
    CHECK_EQ(lof(), system_end);
    system_stands();
    r.cpu().a[0] = second;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ScreenToFront), ExitReason::Halt);
    CHECK_EQ(r.intuition.front_screen(), second);
    CHECK_EQ(lof(), system_end);

    program_stands();
    r.cpu().a[0] = second;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ScreenToBack), ExitReason::Halt);
    CHECK_EQ(r.intuition.front_screen(), first);
    CHECK_EQ(lof(), system_end);
    system_stands();
    r.cpu().a[0] = first;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ScreenToBack), ExitReason::Halt);
    CHECK_EQ(r.intuition.front_screen(), second);
    CHECK_EQ(lof(), system_end);

    program_stands();
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::RethinkDisplay), 0u);
    CHECK_EQ(lof(), system_end);
    system_stands();
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::RethinkDisplay), 0u);
    CHECK_EQ(lof(), system_end);

    program_stands();
    r.cpu().a[0] = second;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    CHECK_EQ(lof(), system_end);
    system_stands();
    r.cpu().a[0] = first;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseScreen), ExitReason::Halt);
    CHECK_EQ(lof(), system_end);
}

int main() {
    intuiticks_reach_the_active_window_one_at_a_time();
    gadget_help_tells_what_the_pointer_is_over();
    a_string_gadget_measures_its_own_font();
    a_string_gadget_is_edited_from_the_keyboard();
    a_long_int_gadget_takes_only_numbers_and_keeps_the_value();
    intuitext_is_measured_and_printed_in_its_font();
    intuitext_is_printed_in_its_styles();
    long_chains_are_drawn_to_their_end();
    intuitext_and_borders_leave_the_pens();
    intuitext_borders_and_blocking_requests();
    boopsi_system_classes_and_gadget_objects();
    a_class_in_68000_code_reaches_its_superclass();
    a_custom_gadget_with_a_hook_is_drawn_by_the_hook();
    a_boopsi_gadget_draws_itself_and_takes_the_click();
    removing_the_active_custom_gadget_ends_its_input();
    do_gadget_method_gives_every_method_its_gadget_info();
    a_gadgets_rastport_is_not_the_windows();
    a_boopsi_notify_posts_idcmpupdate();
    a_boopsi_notify_without_idcmpupdate_is_dropped();
    a_boopsi_notify_chains_through_an_object_target();
    sysiclass_sizes_and_lifecycle();
    draw_image_state_draws_a_sysiclass_image();
    frameiclass_draws_a_bevel_and_frames_a_box();
    border_images_carry_the_frame_lines_they_cover();
    screen_font_is_a_textattr_naming_topaz();
    open_screen_builds_struct_bitmap_and_colormap();
    open_screen_clears_and_draws_title_bar();
    screen_depth_gadget_is_drawn_in_both_looks();
    screen_title_stops_short_of_the_depth_gadget();
    screen_depth_gadget_click_sends_the_front_screen_to_back();
    screen_depth_gadget_release_outside_does_nothing();
    quiet_screen_has_no_depth_gadget();
    open_screen_makes_it_front_and_refreshes_the_whole_screen();
    screens_publish_their_view();
    top_edge_places_a_new_screen();
    move_screen_moves_as_far_as_it_may();
    screen_position_moves_a_fixed_screen_only_when_forced();
    relative_screen_moves_left_for_later_add_up();
    screen_position_takes_the_extreme_longs();
    screen_depth_and_wbench_calls_order_the_screens();
    a_click_above_a_moved_screen_reaches_the_screen_behind();
    pointer_input_waits_for_the_screen_under_the_pointer();
    absolute_pointer_positions_convert_to_the_shown_mode();
    the_depth_gadget_of_a_screen_behind_brings_it_forward();
    dragging_a_title_bar_moves_its_screen();
    make_vport_shows_a_screens_other_bitmap();
    open_screen_takes_the_programs_bitmap();
    make_screen_shows_the_bitmap_the_rasinfo_names();
    screen_buffers_swap_the_shown_bitmap();
    a_buffer_of_the_shown_bitmap_keeps_it_from_being_freed();
    a_copy_buffer_fills_the_bitmap_the_program_gives();
    change_screen_buffer_waits_for_a_drag_to_end();
    open_screen_taglist_reads_sa_tags();
    open_screen_view_modes_choose_the_default_monitor_mode();
    open_screen_ignores_the_rest_of_a_truncated_mode_id();
    open_screen_standard_size_without_view_modes_keeps_workbench_mode();
    open_screen_display_id_gives_the_modes_size();
    open_screen_display_id_of_a_super_hires_mode();
    display_mode_geometry_follows_the_front_screen();
    the_front_screen_picks_the_video_standard();
    open_screen_dclip_sets_the_standard_size();
    open_screen_too_deep_or_unknown_mode_fails_with_an_error_code();
    open_screen_keeps_to_the_chips();
    open_screen_null_newscreen_and_taglist_gives_zero_and_faults();
    open_screen_out_of_memory_returns_zero_and_frees();
    open_screen_limit_returns_zero();
    more_than_four_screens_open_in_depth_order();
    close_screen_twice_and_null_are_ignored();
    close_front_screen_promotes_next();
    reopen_after_close_reuses_memory();
    get_screen_data_copies_struct();
    open_screen_honours_depth_and_allocates_planes();
    freeing_a_plane_of_a_live_screen_keeps_the_block();
    open_screen_depth8_sets_default_and_chrome_palettes();
    unimplemented_vector_ends_run();
    open_window_builds_struct_rastport_and_layer();
    a_left_border_gadget_widens_the_window_border();
    a_top_border_gadget_deepens_the_window_border();
    open_window_draws_chrome();
    open_window_default_fills_the_screen_below_the_bar();
    windows_open_below_the_screen_bar();
    windows_of_a_quiet_screen_open_where_they_ask();
    a_quiet_screen_has_no_title_bar_drawn();
    open_window_taglist_reads_wa_tags();
    view_port_address_gives_the_viewport_of_the_window_screen();
    open_window_on_unknown_screen_gives_zero();
    clip_blit_uses_window_coordinates();
    writes_to_the_screen_bitmap_stay_in_the_window_under_them();
    a_reshaped_screen_bitmap_is_composed_within_it();
    screen_drawing_before_a_window_opens_stays_under_it();
    gimme_zero_zero_window_draws_inside_its_borders();
    super_bitmap_window_shows_and_keeps_its_bitmap();
    super_bitmap_window_shows_more_of_it_when_sized();
    a_borderless_backdrop_window_draws_into_its_screens_bitmap();
    drawing_through_a_shared_window_keeps_the_windows_in_front();
    a_menu_stays_over_a_shared_window_and_what_it_covered_comes_back();
    only_borderless_backdrop_windows_on_their_own_screen_share_it();
    a_screen_buffer_ends_the_sharing();
    a_moved_shared_window_keeps_its_writes();
    windows_follow_the_pointer();
    open_window_null_newwindow_gives_zero_and_faults();
    a_tag_done_is_read_without_its_data();
    open_tag_lists_are_walked_to_their_end();
    open_window_alloc_failure_gives_zero_and_frees();
    a_window_there_is_no_memory_for_gives_zero();
    more_than_sixteen_windows_open_and_close_in_any_order();
    window_text_goes_into_the_window_only();
    text_longer_than_window_is_clipped();
    close_window_repaints_and_unlinks();
    close_window_twice_and_null_ignored();
    set_window_titles_redraws_title();
    set_window_titles_draws_past_a_program_clip_region();
    a_saved_window_title_can_be_put_back();
    refresh_window_frame_redraws_the_border_only();
    border_gadgets_need_no_flag();
    a_new_title_keeps_the_border_gadgets();
    contents_for_a_full_screen_fill_it();
    window_refresh_reaches_the_sink();
    open_window_reads_32_bit_flags();
    window_open_is_true_until_closed();
    close_screen_with_open_windows_returns_false_and_keeps_both();
    close_screen_after_windows_returns_true();
    close_screen_zero_and_unknown_return_false();
    guest_cannot_redirect_frees_on_close_screen();
    guest_cannot_redirect_frees_on_close_window();
    window_layer_is_the_outer_rectangle();
    window_rastport_origin_is_the_window_corner();
    window_text_below_the_border();
    window_drawing_is_clipped_to_the_window();
    window_without_idcmp_has_no_userport();
    window_with_idcmp_gets_a_userport_and_flags();
    wa_idcmp_tag_overrides_newwindow_flags();
    modify_idcmp_creates_and_deletes_the_port();
    modify_idcmp_zero_flushes_queued_messages();
    close_window_frees_queued_messages_and_the_port_and_balances_memory();
    reply_msg_frees_the_intuimessage_and_ignores_forged_addresses();
    mouse_button_goes_to_the_window_under_the_pointer_with_relative_coordinates();
    mouse_button_ignored_without_idcmp_flag();
    left_press_activates_the_window_and_posts_active_and_inactive();
    move_goes_to_the_active_window_only_with_reportmouse();
    mouse_moves_wait_for_replies();
    report_mouse_turns_move_reports_on_and_off();
    drag_images_are_drawn_above_the_windows_until_cleared();
    drag_images_compose_only_the_places_they_leave_and_take();
    a_drag_box_is_two_rings_of_dashes_above_the_windows();
    a_drag_box_composes_only_the_edges_that_change();
    a_moved_drag_box_looks_as_one_set_afresh();
    a_thin_drag_box_and_one_along_the_screen_edges_show();
    window_redraws_stay_under_the_drag_box_and_images();
    a_drag_box_on_a_modern_screen_takes_the_frame_pens();
    close_gadget_posts_closewindow_on_release_over_the_box();
    close_gadget_release_elsewhere_does_nothing();
    close_gadget_without_idcmp_does_nothing();
    depth_gadget_toggles_front_and_back();
    a_window_is_moved_in_front_of_another();
    gadget_press_is_consumed_without_a_mousebuttons_message();
    hit_rectangles_hold_the_drawn_glyphs();
    messages_carry_the_clock_time();
    full_message_table_drops_events_without_leaking();
    events_for_windows_of_other_screens_are_ignored();
    openwindow_with_activate_flag_activates();
    the_active_window_carries_windowactive_in_its_flags();
    shared_userport_is_adopted_and_not_deleted();
    shared_userport_gets_messages_for_the_window();
    shared_userport_close_removes_only_that_windows_messages();
    shared_userport_modify_idcmp_zero_leaves_the_program_port();
    buttons_go_to_the_active_window_not_the_one_under_the_pointer();
    drag_release_outside_still_reaches_the_active_window();
    press_in_inactive_window_activates_then_delivers_selectdown();
    menu_and_middle_buttons_go_to_the_active_window();
    reclaim_closes_windows_and_screens_but_keeps_the_given_ones();
    reclaim_frees_delivered_unreplied_messages_and_balances_memory();
    closing_the_active_window_activates_its_parent();
    reclaim_clears_a_closed_active_window();
    reclaim_restores_the_front_screen();
    reclaim_by_a_task_without_screens_leaves_the_front_screen();
    screen_larger_than_its_mode_is_shown_whole();
    reclaim_owned_by_closes_only_that_owners_windows_screens_and_messages();
    window_draws_into_private_bitmap();
    screen_and_window_planes_come_from_the_top_of_chip_memory();
    rectfill_in_window_shows_on_screen();
    upper_window_covers_lower_after_draw();
    close_reveals_lower_window();
    depth_gadget_repaints();
    screen_layer_info_follows_window_depth();
    screen_bar_survives_window_close();
    batch_composes_once();
    size_gadget_sets_right_border();
    size_bbottom_sets_bottom_border();
    limits_zero_mean_initial();
    limits_ffff_mean_screen();
    limits_clamp_to_floor();
    tags_set_gadgets_and_limits();
    drag_moves_window();
    drag_clamps_to_screen();
    drag_under_other_window_keeps_order();
    resize_grows_and_clears();
    resize_clamps_to_limits();
    window_limits_set_and_report_limits();
    remember_lists_allocate_and_free();
    newsize_coalesced_and_final_on_release();
    unreplied_resizes_do_not_exhaust_messages();
    move_posts_changewindow_only();
    drag_press_is_not_selectdown();
    size_hook_called_per_step();
    close_hook_hears_the_close_gadget();
    close_during_drag_ends_drag();
    open_window_links_and_draws_prop_gadget();
    a_boolean_gadget_reports_its_release();
    a_toggle_gadget_keeps_its_state();
    a_gadtools_gadget_is_drawn_by_its_renderer();
    inner_size_tags_size_the_window_around_its_inside();
    wa_gadgets_tag_links_list();
    add_and_remove_glist_positions();
    a_chain_of_a_hundred_gadgets_stays_whole();
    a_chain_that_goes_round_ends();
    new_modify_prop_moves_knob();
    a_knob_is_no_narrower_than_the_least();
    relative_geometry_follows_resize();
    knob_drag_updates_pot_and_hook();
    container_click_pages_by_body();
    gadget_idcmp_down_move_up();
    disabled_gadget_ignores_input();
    a_boolean_gadget_takes_the_click_from_the_window();
    a_gadget_without_relverify_stays_selected_when_let_go();
    complement_highlights_turn_over_the_two_low_planes();
    gadget_list_cycle_is_bounded();
    close_during_knob_drag();
    wheel_event_posts_newmouse_rawkey();
    raw_key_posts_rawkey_with_code_and_qualifier();
    repeated_keys_wait_for_replies();
    raw_key_posts_vanillakey_characters();
    a_window_with_both_key_flags_gets_rawkey();
    a_window_without_key_flags_gets_no_keys();
    mouse_buttons_carry_the_keyboard_qualifier();
    gadget_lvos_from_guest_calls();
    left_amiga_m_and_n_switch_screens();
    refreshing_gadgets_keeps_the_rastport_of_the_program();
    a_disabled_bool_gadget_is_ghosted();
    off_gadget_redraws_the_rest_of_the_list();
    modify_prop_redraws_the_rest_of_the_list();
    gadgets_drawn_after_a_screen_write_cover_it();
    display_beep_returns();
    display_beep_flashes_each_screen_until_the_clock_passes();
    a_beep_changes_colour_0_in_the_colormap();
    a_flashing_screen_can_close();
    the_display_can_be_rethought();
    screen_changes_give_back_a_program_list();
    the_intuition_base_shows_the_screens_and_the_active_window();
    the_intuition_base_follows_without_a_lock();
    a_custom_typed_gadget_that_is_no_object_draws_its_border();
    modify_prop_ignores_non_prop_gadget();
    modify_prop_keeps_knobhit_during_drag();
    remove_glist_clears_hook();
    border_sizes_with_without_size_gadget_and_borderless();
    close_depth_size_hit_at_new_positions();
    depth8_chrome_pixel_spot_checks();
    depth8_prop_gadget_chrome_pixels();
    depth2_fallback_chrome_pens();
    the_look_follows_the_number_of_planes();
    classic_chrome_follows_the_draw_info_or_else_the_pen_prefs();
    classic_borders_change_colour_with_the_activation();
    text_in_the_bar_pen_on_a_window_bar_shows_the_bar_behind_it();
    classic_knob_takes_the_fill_pen_while_dragged();
    activation_switch_redraws_both_bars();
    bar_buttons_are_centred_and_mirror_each_other();
    held_bar_button_shows_pressed_while_the_pointer_is_over_it();
    held_bar_button_sinks_on_a_four_colour_screen();
    rounded_top_corners_on_depth8_show_backdrop_and_chrome();
    drop_shadow_darkens_backdrop_and_behind_window_only();
    moving_and_closing_window_removes_old_shadow();
    chrome_pens_find_their_place_on_every_depth();
    shallow_modern_screens_draw_the_window_chrome_in_the_mapped_pens();
    shallow_modern_screens_draw_prop_gadgets_in_the_mapped_pens();
    shallow_modern_screens_hold_the_chrome_colours_at_the_mapped_pens();
    shallow_modern_screens_cast_shadows_in_their_own_palette();
    classic_arrow_buttons_are_the_system_images();
    toolbar_buttons_take_the_skins_face();
    hombre_arrow_images_are_knobs();
    os4_check_and_radio_images_match_the_buttons();
    images_with_own_pens_have_the_classic_look();
    elementary_border_arrows_keep_the_window_outline();
    shallow_modern_arrow_buttons_use_the_mapped_pens();
    depth2_screen_has_no_corners_and_no_shadow();
    shade_table_darkens_default_pen0_and_updates_on_setrgb32();
    flush_palette_recomposes_8plane_shadows_and_end_batch_flushes();
    backdrop_window_has_square_corners_no_shadow_and_stays_behind();
    a_screen_shows_its_title_bar_in_front_of_backdrop_windows();
    sa_show_title_false_puts_the_title_bar_behind_backdrop_windows();
    a_press_on_a_shown_title_bar_goes_to_the_screen();
    show_title_moves_the_title_bar_behind_and_in_front_of_backdrops();
    size_box_hit_test_matches_border_placement();
    lock_pub_screen_returns_the_default_screen();
    get_default_pub_screen_writes_workbench();
    set_default_pub_screen_keeps_the_workbench();
    get_screen_draw_info_has_the_default_pens_and_topaz();
    set_iprefs_type8_writes_the_palette_into_the_default_screen();
    set_iprefs_type7_takes_the_pointer_image_and_hands_back_the_previous_bitmap();
    set_iprefs_type7_refuses_a_record_without_an_image();
    a_window_shows_its_own_pointer_while_it_is_active();
    a_refreshed_window_has_its_damage_list();
    a_window_opens_on_the_public_screen_its_tags_name();
    a_window_takes_a_pointer_object_and_the_busy_pointer();
    a_screen_opens_with_its_programs_colours();
    a_screens_view_port_extra_has_its_display_clip();
    the_pointers_sprite_takes_a_programs_image();
    set_iprefs_type8_pens_8_to_10_are_the_pointer_colours();
    set_iprefs_type9_and_apply_pen_prefs_rewrite_the_draw_info();
    set_iprefs_type2_sets_the_system_and_screen_fonts();
    a_screen_opens_like_the_workbench();
    screen_with_sa_font_sizes_its_bars_by_the_font();
    screen_takes_the_font_of_its_newscreen();
    sa_sysfont_picks_the_screen_font_or_the_default_font();
    default_screen_follows_the_screen_font_of_the_prefs();
    menu_bar_and_boxes_follow_the_screen_font();
    close_and_open_workbench_follow_the_windows_and_the_pens();
    a_workbench_closed_by_an_ended_program_opens_again();
    a_redraw_repairs_the_screen_backdrop_and_window_frames();
    a_redraw_keeps_a_programs_screen_and_asks_simple_refresh_windows();
    set_iprefs_type_1_keeps_the_screen_mode_record();
    the_mode_iprefs_starts_with_keeps_the_workbench_screen();
    close_workbench_does_not_wait_for_a_window_marked_to_stay();
    open_workbench_rebuilds_the_screen_for_the_mode_of_the_prefs();
    open_workbench_is_not_held_to_the_chips_by_iprefs();
    a_shorter_mode_keeps_a_moved_screen_on_the_view();
    open_workbench_fits_its_windows_to_a_smaller_screen();
    open_workbench_lets_a_size_hook_close_a_window();
    open_workbench_keeps_a_screen_that_has_the_mode_of_the_prefs();
    open_workbench_keeps_the_screen_for_a_mode_it_cannot_have();
    a_pal_machine_opens_a_pal_workbench();
    open_workbench_keeps_the_screen_when_memory_runs_out();
    shallow_screens_draw_the_chrome_in_the_classic_pens();
    chrome_palette_follows_the_default_screen_pens();
    top_pens_follow_pens_four_to_seven();
    the_editor_palette_changes_no_colour_of_the_default_screen();
    preferences_hold_the_default_and_the_iprefs_colours();
    menu_strip_vectors_write_the_window_field();
    item_address_follows_the_menu_numbers();
    on_menu_and_off_menu_follow_the_menu_numbers();
    report_mouse_sets_the_window_flag();
    menu_items_are_drawn_in_their_styles();
    menu_right_press_opens_the_bar_and_the_second_item_picks();
    a_window_lends_its_menu_actions_to_another();
    lent_menus_open_on_the_screen_of_their_window();
    menu_release_over_nothing_posts_menunull();
    menu_disabled_item_posts_menunull();
    menu_checkit_with_menutoggle_toggles_checked();
    a_right_press_while_a_gadget_is_edited_opens_the_menus();
    a_gadget_taken_away_while_edited_is_no_longer_edited();
    another_active_window_ends_the_edited_gadget();
    menu_mutual_exclude_clears_the_other_item();
    menu_subitem_pick_carries_the_subitem_number();
    menu_moving_off_the_box_clears_the_item_but_keeps_the_title();
    menu_disabled_title_never_opens();
    classic_menu_boxes_are_framed_square_and_cast_no_shadow();
    menu_on_a_chrome_screen_highlights_ghosts_and_restores();
    menu_on_a_shallow_modern_screen_highlights_ghosts_and_restores();
    menu_rmbtrap_window_still_gets_menudown_and_menuup();
    menu_mode_ends_without_a_pick_when_the_strip_or_window_goes();
    a_menu_opens_over_the_drag_box_and_images();
    a_command_key_picks_its_item_and_the_key_goes_nowhere_else();
    a_command_key_needs_the_right_amiga_key_and_an_item();
    a_command_key_does_not_repeat();
    a_command_key_is_no_vanilla_key();
    command_keys_pass_over_disabled_items_and_menus();
    a_command_key_picks_a_subitem();
    a_command_key_honours_checkit_toggle_and_mutual_exclude();
    rmbtrap_and_a_cleared_strip_leave_command_keys_to_the_window();
    the_window_is_in_menu_state_while_its_menus_are_open();
    open_window_logs_the_title();
    draw_image_reads_plane_pick_and_plane_on_off();
    erase_image_clears_the_image_box();
    point_in_image_tests_the_box_of_the_image();
    draw_image_takes_word_offsets_and_follows_the_chain();
    draw_image_leaves_out_what_it_cannot_draw();
    draw_image_complemented_inverts_the_pens_in_the_image_planes();
    draw_image_clips_at_the_window_edge();
    requester_builds_on_the_default_screen_with_its_title_and_buttons();
    requester_is_laid_out_in_the_font_of_its_screen();
    requester_handler_without_input_returns_minus_two();
    requester_buttons_answer_with_their_numbers();
    requester_release_outside_raises_the_button_again();
    requester_buttons_on_a_shallow_modern_screen_use_the_mapped_pens();
    requester_caller_idcmp_class_returns_minus_one();
    requester_title_falls_back_to_the_window_then_the_system();
    requester_formats_text_then_gadgets_from_one_stream();
    requester_text_goes_through_a_patched_raw_do_fmt();
    free_sys_request_ignores_zero_and_one();
    more_than_eight_requesters_are_kept_at_once();
    making_intuition_again_clears_everything_it_kept();
    requester_memory_comes_back_after_easy_request();
    easy_request_ends_on_the_classes_its_idcmp_pointer_holds();
    a_recovery_alert_answers_with_the_button_pressed();
    a_dead_end_alert_returns_at_once_and_takes_the_input();
    a_timed_alert_comes_down_by_itself();
    an_alert_on_a_pal_machine_has_the_pal_lines();
    an_alert_is_refused_while_it_could_not_be_answered();
    an_alert_stays_in_front_until_it_is_answered();
    an_alert_goes_with_its_task_or_its_screen();
    a_window_naming_no_screen_opens_below_the_alert();
    an_alert_is_refused_while_its_task_holds_a_layer_lock();
    the_release_that_follows_an_answer_goes_nowhere_under_a_new_alert();
    the_title_bar_leaves_the_row_a_window_below_it_starts_on();
    an_answered_alert_screen_closes_with_its_last_window();
    auto_request_answers_with_the_button_that_was_chosen();
    build_sys_request_returns_a_requester_to_handle();
    auto_request_without_a_positive_button_only_has_the_negative();
    auto_request_uses_the_windows_screen_and_the_default_one();
    auto_request_answers_by_the_flag_class_that_came();
    wa_zoom_gives_the_window_a_zoom_gadget_beside_the_depth_gadget();
    a_window_without_a_depth_gadget_has_the_zoom_button_in_its_place();
    a_window_without_wa_zoom_has_no_zoom_gadget();
    a_sizing_and_a_depth_gadget_give_a_zoom_gadget();
    the_classic_zoom_button_sits_left_of_the_depth_button();
    the_modern_zoom_button_sits_left_of_the_depth_button();
    the_title_ends_before_the_zoom_button();
    a_click_on_the_zoom_button_swaps_the_box_both_ways();
    a_zoom_that_only_moves_the_window_posts_changewindow_alone();
    a_left_and_top_of_minus_one_keep_the_place();
    the_other_box_is_held_to_the_screen_and_to_the_limits();
    a_held_zoom_button_sinks_on_a_four_colour_screen();
    a_held_zoom_button_shows_pressed_on_a_modern_screen();
    zipwindow_and_changewindowbox_move_and_size_through_the_vectors();
    sizing_by_zoom_leaves_a_pending_newsize_alone_until_it_is_replied_to();
    a_window_is_composed_with_the_planes_held();
    a_theme_change_recolours_and_repaints_the_chrome();
    a_type_8_palette_reaches_the_derived_chrome();
    load_rgb32_reaches_the_chrome_and_a_taken_palette_stays();
    a_palette_change_is_seen_once_on_few_planes();
    os4_borders_follow_the_active_state();
    a_theme_change_keeps_the_pens_a_program_changed();
    a_theme_change_leaves_a_classic_screen_alone();
    a_theme_change_paints_the_pictures_of_the_new_theme();
    a_requester_body_is_painted_again_for_a_new_theme();
    a_requesters_text_is_centred_over_its_buttons();
    a_theme_change_waits_for_the_input_task();
    a_theme_change_recolours_after_the_base_pens_change();
    a_requester_gadget_is_drawn_again_for_a_new_theme();
    an_elementary_button_frame_shows_its_pressed_face();
    a_new_user_copper_list_waits_for_RethinkDisplay();
    a_screen_keeps_its_copper_list_behind_another();
    planes_behind_the_front_screen_are_held_for_the_chip_set();
    a_display_without_the_chip_set_gets_the_row_table();
    a_row_table_is_kept_while_the_chip_set_shows_the_screens();
    RethinkDisplay_takes_a_screens_copper_colours();
    a_copper_gradient_needs_only_the_row_table();
    only_a_bplcon3_change_that_shows_needs_the_chip_set();
    mid_line_copper_moves_need_the_chip_set();
    copper_waits_of_a_laced_screen_count_its_rows();
    freed_copper_lists_leave_the_display();
    a_mid_line_colour_keeps_its_column_in_high_res();
    a_laced_screen_has_lace_two();
    other_registers_go_beyond_on_planar_screens();
    a_same_size_buffer_swap_keeps_the_copper_table();
    a_laced_screen_takes_the_row_table();
    laced_screens_use_the_chip_set_when_beyond_the_table();
    a_laced_screen_returns_to_its_table_behind_a_full_screen();
    a_dual_playfield_screen_uses_the_chip_set();
    a_dual_playfield_screen_returns_to_its_row_table();
    a_dual_playfield_screen_scrolls();
    a_dual_playfield_screen_goes_behind_another();
    a_shallow_screen_has_colours_past_its_pens();
    a_screen_with_a_colour_base_uses_the_chip_set();
    a_new_screen_mode_keeps_the_colour_bases();
    palette_preferences_reach_the_chip_sets_list();
    a_screen_with_a_sprite_base_uses_the_chip_set();
    a_screen_colour_map_takes_the_entries_it_asks_for();
    palette_loads_write_the_real_colour_count();
    a_new_screen_mode_keeps_the_colour_map_entries();
    a_deep_screen_colour_map_has_256_entries();
    a_screen_applies_video_control_tags_as_it_opens();
    a_bad_video_control_pointer_ends_no_program();
    a_stale_second_playfield_ends_nobody();
    a_second_copper_list_redraws_and_the_first_refreshes();
    return check::finish("test_intuition");
}
