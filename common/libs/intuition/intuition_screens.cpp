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

#include "intuition_internal.hpp"

#include "../../hardware/custom_chips.hpp"
#include "../../hardware/palette.hpp"
#include "../graphics/lock_set.hpp"
#include "../user_copper.hpp"
#include "../screen_stack.hpp"

#include <new>

namespace hombre {

using namespace intuition_detail;

namespace {

// A screen's own TextAttr, with the name of its font after it.
constexpr u32 kScreenFontAttrBytes = ndk::TextAttr_SIZEOF + kScreenFontNameBytes;

// The ViewPort's dual playfield mode bit in vp_Modes.
constexpr u32 kViewDualPlayfield = 0x0400;

// Whether the ViewPort shows a second playfield. Any program's call may ask
// this of every screen, so a RasInfo its own program freed or never set is
// none, and ends nobody's run.
bool dual_playfield_view(Machine& m, u32 vp) {
    Bus b(m);
    b.leave_run();
    if ((b.r16(vp + ndk::vp_Modes) & kViewDualPlayfield) == 0) {
        return false;
    }
    const u32 ras = b.r32(vp + ndk::vp_RasInfo);
    const u32 next = ras != 0 ? b.r32(ras + ndk::ri_Next) : 0;
    const u32 bitmap = next != 0 ? b.r32(next + ndk::ri_BitMap) : 0;
    return b.ok() && bitmap != 0;
}

// Whether VideoControl moved the colours of the ViewPort's first playfield
// or its sprites, which only the chip set shows: a base within the sprites'
// usual 16 colours moves none. The second playfield's base does nothing
// without a second playfield.
bool moved_colours(Machine& m, u32 vp) {
    Bus b(m);
    b.leave_run();
    const PlayfieldBases bases = playfield_bases(b, b.r32(vp + ndk::vp_ColorMap));
    const auto moved = [](u32 base) { return (base & 0xF0) != PlayfieldBases{}.sprite_even; };
    return b.ok() && ((bases.first & 0xFF) != 0 || moved(bases.sprite_even) ||
                      moved(bases.sprite_odd));
}

// What the row tables cannot show, whatever the screen's own list.
bool beyond_row_tables(Machine& m, u32 vp) {
    return dual_playfield_view(m, vp) || moved_colours(m, vp);
}

// struct Screen's sc_NextScreen, the pointer before sc_FirstWindow.
constexpr u32 kScNextScreen = 0;

// STDSCREENWIDTH and STDSCREENHEIGHT: -1 as a tag value, which a 16-bit
// NewScreen field holds as 0xFFFF.
constexpr u32 kStandardSize = 0xFFFFFFFF;

bool wants_standard_size(u32 size) { return size == 0 || size == kStandardSize; }

u32 new_screen_size(u32 field) { return field == 0xFFFF ? kStandardSize : field; }

// A program's list in GfxBase's LOFlist gives the display back to the
// screens when one of them changes.
void give_back_program_list(Graphics* graphics) {
    if (graphics != nullptr && graphics->program_list_shown()) {
        graphics->show_system_view();
    }
}

// The fields of a NewScreen as the SA_ tags can override them.
struct OpenArgs {
    u32 left = 0;
    u32 top = 0;
    u32 width = 0;
    u32 height = 0;
    u32 depth = 0;
    u32 display_id = Intuition::kInvalidModeId;
    u16 view_modes = 0;
    u32 overscan = 0;
    // The Rectangle SA_DClip points to and the longword SA_ErrorCode points to.
    u32 dclip = 0;
    u32 error_code = 0;
    u32 detail = 0;
    u32 block = 1;
    u32 title = 0;
    // NewScreen.Font or SA_Font, and SA_SysFont when it was given.
    u32 font = 0;
    bool sys_font_given = false;
    u32 sys_font = 0;
    u32 bitmap = 0;  // the program's own: NewScreen.CustomBitMap or SA_BitMap
    bool quiet = false;  // SCREENQUIET or SA_Quiet
    bool draggable = true;  // SA_Draggable
    bool show_title = true;  // SA_ShowTitle
    bool like_workbench = false;  // SA_LikeWorkbench
    u32 colors = 0;  // SA_Colors: ColorSpecs
    u32 colors32 = 0;  // SA_Colors32: a table as LoadRGB32 takes it
    u32 color_map_entries = 0;  // SA_ColorMapEntries
    u32 video_control = 0;  // SA_VideoControl: VideoControl's tags
    u32 pub_name = 0;  // SA_PubName: the screen is public under this name
    // SA_PubSig and SA_PubTask: the signal bit, and the task it goes to
    // instead of the one opening the screen.
    u32 pub_sig = Intuition::kNoPubSignal;
    u32 pub_task = 0;
};

// A NewScreen's view mode with the extended bit is half of a 32 bit mode ID,
// whose other bits mean something only with the half that is missing. Of such
// a value the flags every mode shares are all that count.
u16 old_view_modes(u16 view_modes) {
    constexpr u16 kShared = display_modes::kViewHires | display_modes::kViewLace |
                            display_modes::kViewHam | display_modes::kViewExtraHalfBrite;
    return (view_modes & display_modes::kViewExtendedMode) != 0
               ? static_cast<u16>(view_modes & kShared)
               : view_modes;
}

void read_new_screen(Bus& b, u32 ns, OpenArgs& a) {
    if (ns == 0) {
        return;
    }
    a.left = b.r16(ns + ndk::ns_LeftEdge);
    a.top = b.r16(ns + ndk::ns_TopEdge);
    a.width = new_screen_size(b.r16(ns + ndk::ns_Width));
    a.height = new_screen_size(b.r16(ns + ndk::ns_Height));
    a.depth = b.r16(ns + ndk::ns_Depth);
    a.detail = b.r8(ns + ndk::ns_DetailPen);
    a.block = b.r8(ns + ndk::ns_BlockPen);
    a.view_modes = old_view_modes(b.r16(ns + ndk::ns_ViewModes));
    const u16 type = b.r16(ns + ndk::ns_Type);
    a.quiet = (type & ndk::SCREENQUIET) != 0;
    a.bitmap = (type & ndk::CUSTOMBITMAP) != 0 ? b.r32(ns + ndk::ns_CustomBitMap) : 0;
    a.font = b.r32(ns + ndk::ns_Font);
    a.title = b.r32(ns + ndk::ns_DefaultTitle);
}

void apply_tag(OpenArgs& a, u32 tag, u32 data) {
    switch (tag) {
    case ndk::SA_Left:
        a.left = data;
        break;
    case ndk::SA_Top:
        a.top = data;
        break;
    case ndk::SA_Width:
        a.width = data;
        break;
    case ndk::SA_Height:
        a.height = data;
        break;
    case ndk::SA_Depth:
        a.depth = data;
        break;
    case ndk::SA_DisplayID:
        a.display_id = data;
        break;
    case ndk::SA_Overscan:
        a.overscan = data;
        break;
    case ndk::SA_DClip:
        a.dclip = data;
        break;
    case ndk::SA_ErrorCode:
        a.error_code = data;
        break;
    case ndk::SA_DetailPen:
        a.detail = data & 0xFF;
        break;
    case ndk::SA_BlockPen:
        a.block = data & 0xFF;
        break;
    case ndk::SA_Title:
        a.title = data;
        break;
    case ndk::SA_Font:
        a.font = data;
        break;
    case ndk::SA_SysFont:
        a.sys_font_given = true;
        a.sys_font = data;
        break;
    case ndk::SA_BitMap:
        a.bitmap = data;
        break;
    case ndk::SA_Quiet:
        a.quiet = data != 0;
        break;
    case ndk::SA_Draggable:
        a.draggable = data != 0;
        break;
    case ndk::SA_ShowTitle:
        a.show_title = data != 0;
        break;
    case ndk::SA_LikeWorkbench:
        a.like_workbench = data != 0;
        break;
    case ndk::SA_Colors:
        a.colors = data;
        break;
    case ndk::SA_Colors32:
        a.colors32 = data;
        break;
    case ndk::SA_ColorMapEntries:
        a.color_map_entries = data;
        break;
    case ndk::SA_VideoControl:
        a.video_control = data;
        break;
    case ndk::SA_PubName:
        a.pub_name = data;
        break;
    case ndk::SA_PubSig:
        a.pub_sig = data & 31;
        break;
    case ndk::SA_PubTask:
        a.pub_task = data;
        break;
    default:
        break;
    }
}

void read_tags(Bus& b, u32 tags, OpenArgs& a) {
    u32 budget = Intuition::kMaxTagItems;
    while (const u32 item = tags::next(b, tags, budget)) {
        const u32 tag = b.r32(item);
        const u32 data = b.r32(item + 4);
        if (!b.ok()) {
            return;
        }
        apply_tag(a, tag, data);
    }
}

// A screen that names no mode bits and either leaves its size to the system
// or asks for 640x400 is the Workbench kind: it keeps the High Res Laced mode
// of the default monitor, as every screen did before modes were honoured.
bool wants_workbench_mode(const OpenArgs& a) {
    constexpr u16 kModeBits = display_modes::kViewHires | display_modes::kViewLace |
                              display_modes::kViewSuperHires | display_modes::kViewHam |
                              display_modes::kViewExtraHalfBrite;
    return a.display_id == Intuition::kInvalidModeId && (a.view_modes & kModeBits) == 0 &&
           (wants_standard_size(a.width) || a.width == 640) &&
           (wants_standard_size(a.height) || a.height == 400);
}

u32 requested_mode_id(const OpenArgs& a, bool workbench) {
    if (a.display_id != Intuition::kInvalidModeId) {
        return on_this_machine(a.display_id);
    }
    return on_this_machine(workbench ? display_modes::kHiresLace
                                     : display_modes::from_view_modes(a.view_modes));
}

// struct ColorSpec: a pen, -1 at the end, and four bits a component.
constexpr u32 cs_ColorIndex = 0;
constexpr u32 cs_Red = 2;
constexpr u32 cs_Green = 4;
constexpr u32 cs_Blue = 6;
constexpr u32 ColorSpec_SIZEOF = 8;

// The colours a program opens its screen with.
void load_screen_colors(Graphics& graphics, Bus& b, u32 vp, const OpenArgs& a) {
    // A list without its end is read no further than the pens there are.
    constexpr u32 kMostPens = 256;
    for (u32 i = 0; a.colors != 0 && i < kMostPens; ++i) {
        const u32 spec = a.colors + i * ColorSpec_SIZEOF;
        const u32 pen = b.r16(spec + cs_ColorIndex);
        const u32 red = b.r16(spec + cs_Red);
        const u32 green = b.r16(spec + cs_Green);
        const u32 blue = b.r16(spec + cs_Blue);
        if (!b.ok() || pen == 0xFFFF) {
            break;
        }
        graphics.set_rgb4(vp, pen, red, green, blue);
    }
    graphics.load_rgb32(vp, a.colors32);
}

// The standard size of a screen: the extent of the DClip rectangle if one
// was given and is not empty, otherwise the mode's nominal size.
u32 standard_extent(Bus& b, u32 dclip, u32 nominal, u32 min_offset, u32 max_offset) {
    if (dclip == 0) {
        return nominal;
    }
    const i32 extent = static_cast<i16>(b.r16(dclip + max_offset)) -
                       static_cast<i16>(b.r16(dclip + min_offset)) + 1;
    return extent > 0 ? static_cast<u32>(extent) : nominal;
}

}

bool Intuition::has_screen(u32 screen) const {
    return std::find(screens_.begin(), screens_.end(), screen) != screens_.end();
}

u32 Intuition::colormap_of_bitmap(u32 bitmap) const {
    if (bitmap == 0) {
        return 0;
    }
    u32 screen = 0;
    for (const WindowRecord& rec : window_records_) {
        if (rec.bitmap == bitmap) {
            screen = rec.screen;
            break;
        }
    }
    for (const ScreenRecord& rec : screen_records_) {
        if (rec.addr == screen || rec.addr + ndk::sc_BitMap == bitmap ||
            rec.shown == bitmap || rec.backdrop_bitmap == bitmap) {
            return rec.colormap;
        }
    }
    return 0;
}

u32 Intuition::screen_mode_id(u32 screen) const {
    const ScreenRecord* rec = find_screen_record(screen);
    return rec != nullptr ? rec->mode_id : kInvalidModeId;
}

// A mode of the PAL or the NTSC monitor makes the machine one of that
// standard; the default monitor, the machine's own, and a monitor of no
// chip set leave it as it is.
void Intuition::show_front_mode(u32 mode_id) {
    set_front_mode(*display_, mode_id);
    // A screen larger than its mode is shown whole: the display does not
    // scroll over it, so what lay outside the mode could never be reached.
    if (front_ != 0) {
        Bus b(*machine_);
        const u16 width = b.r16(front_ + ndk::sc_Width);
        const u16 height = b.r16(front_ + ndk::sc_Height);
        display_->mode_width = std::max(display_->mode_width, width);
        display_->mode_height = std::max(display_->mode_height, height);
    }
    const u32 monitor = mode_id & display_modes::kMonitorIdMask;
    VideoStandard standard = VideoStandard::Ntsc;
    if (monitor == display_modes::kPalMonitorId) {
        standard = VideoStandard::Pal;
    } else if (monitor != display_modes::kNtscMonitorId) {
        return;
    }
    if (g_video_timing.select(standard)) {
        if (machine_ != nullptr && machine_->jit != nullptr) {
            machine_->jit->hardware_changed();
        }
        exec_->publish_video_standard();
        graphics_->publish_video_standard();
    }
}

void Intuition::write_links() {
    Bus b(*machine_);
    for (usize i = 0; i < screens_.size(); ++i) {
        b.w32(screens_[i] + kScNextScreen, i + 1 < screens_.size() ? screens_[i + 1] : 0);
    }
    sync_base();
}

// Writes the guest window list from the records, head first, and chains
// the windows' layers in the screen's Layer_Info in the same order, front
// to back: a window's requesters newest first, then a GimmeZeroZero
// window's inner layer before its border layer.
void Intuition::write_window_links(u32 screen) {
    ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr) {
        return;
    }
    Bus b(*machine_);
    b.w32(screen + ndk::sc_FirstWindow, srec->first_window);
    u32 above = 0;
    const auto chain = [&](u32 layer) {
        b.w32(layer + ndk::ly_front, above);
        b.w32(layer + ndk::ly_back, 0);
        if (above == 0) {
            b.w32(screen + ndk::sc_LayerInfo + ndk::li_top_layer, layer);
        } else {
            b.w32(above + ndk::ly_back, layer);
        }
        above = layer;
    };
    b.w32(screen + ndk::sc_LayerInfo + ndk::li_top_layer, 0);
    u32 window = srec->first_window;
    for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
        WindowRecord* rec = find_window_record(window);
        if (rec == nullptr) {
            return;
        }
        b.w32(window + ndk::wd_NextWindow, rec->next_window);
        for (auto it = blocks_.rbegin(); it != blocks_.rend(); ++it) {
            if (it->window == window && it->layer != 0) {
                chain(it->layer);
            }
        }
        if (rec->inner_layer != 0) {
            chain(rec->inner_layer);
        }
        if (rec->layer != 0) {
            chain(rec->layer);
        }
        window = rec->next_window;
    }
}

void Intuition::refresh_screen(u32 screen) {
    if (screen == 0 || display_ == nullptr) {
        return;
    }
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    refresh_full(*display_, *machine_, screen, rec->width, rec->height);
}

// Reads the screen's user copper list into its record and returns the table
// made of it, null for none and when there is no memory. copper_full says
// the list does more than set colours for whole rows: some move is not
// COLORxx or BPLCON3 with no bit changed that shows besides its bank and
// LOCT, or comes after the ViewPort's plane fetches of its line begin.
CopperTable* Intuition::read_copper(ScreenRecord& rec) {
    rec.copper_full = false;
    rec.copper_beyond = false;
    rec.copper_list = NothrowArray<UserCopIns>{};
    const u32 vp = rec.addr + ndk::sc_ViewPort;
    Bus b(*machine_);
    if (b.r32(vp + ndk::vp_UCopIns) == 0) {
        return nullptr;
    }
    NothrowArray<UserCopIns> list;
    bool ok = graphics_->read_user_copper(vp, list);
    const u32 modes = b.r16(vp + ndk::vp_Modes);
    const u32 res = (modes & display_modes::kViewSuperHires) != 0 ? 2
                    : (modes & display_modes::kViewHires) != 0    ? 1
                                                                  : 0;
    u32 fetch = 0;
    if (res == 1 && rec.depth > 4) {
        fetch = 1;
    } else if (res == 2) {
        fetch = rec.depth <= 2 ? 0 : rec.depth <= 4 ? 1 : 2;
    }
    const i32 cycle = static_cast<i32>((8u >> res) << fetch);
    const i32 left = static_cast<i32>(kViewLordDx) +
                     static_cast<i16>(b.r16(vp + ndk::vp_DxOffset)) /
                         static_cast<i32>(1u << res);
    i32 start = (left - cycle * 2 - 1) / (cycle * 2) * cycle;
    const u32 ddfstrt = static_cast<u32>(std::max(start, 0x18));
    // Without ECSENA, which the screens' list leaves off, the low six bits
    // do nothing, and PF2OF moves the colours of a second playfield alone.
    constexpr u32 kPf2Offset = 7u << 10;
    const u32 con3_shown = (3u << CustomChips::kSpriteResShift) |
                           ((modes & kViewDualPlayfield) != 0 ? kPf2Offset : 0);
    i32 wait_h = 0;
    u32 moves = 0;
    bool colours_only = true;
    for (u32 i = 0; ok && i < list.size(); ++i) {
        const UserCopIns& ins = list[i];
        if (ins.wait) {
            wait_h = static_cast<i32>(ins.second & 0xFE);
            moves = 0;
            continue;
        }
        const u32 reg = ins.first & CustomChips::kRegisterMask;
        const bool colour = reg >= CustomChips::COLOR00 &&
                            (reg - CustomChips::COLOR00) / 2 < CustomChips::kColours;
        if (!colour && reg != CustomChips::BPLCON3) {
            colours_only = false;
        } else if (reg == CustomChips::BPLCON3 &&
                   ((ins.second ^ CustomChips::kBplcon3Reset) & con3_shown) != 0) {
            colours_only = false;
        }
        ++moves;
        if (wait_h + static_cast<i32>(moves * 4) >= static_cast<i32>(ddfstrt)) {
            colours_only = false;
        }
    }
    if (!ok) {
        return nullptr;
    }
    rec.copper_full = !colours_only;
    rec.copper_list = std::move(list);
    return make_copper_table(rec);
}

// Makes the table of the screen's user copper list. Null when the list
// does nothing the table shows and when there is no memory.
CopperTable* Intuition::make_copper_table(ScreenRecord& rec) {
    const u32 vp = rec.addr + ndk::sc_ViewPort;
    Bus b(*machine_);
    const u32 vp_modes = b.r16(vp + ndk::vp_Modes);
    const u32 map = b.r32(vp + ndk::vp_ColorMap);
    const u32 bitmap = rec.shown;
    const display_modes::Mode* mode = display_modes::find(rec.mode_id);
    const u32 mode_width = mode != nullptr ? mode->width : rec.width;
    CopperView view{};
    view.rows = rec.height;
    view.shown_width = rec.width < mode_width ? rec.width : mode_width;
    view.deep = rec.surface.deep;
    view.fmt = rec.surface.fmt;
    view.depth = rec.depth;
    view.bytes_per_row = b.r16(bitmap + ndk::bm_BytesPerRow);
    for (u32 i = 0; i < 8; ++i) {
        view.planes[i] = b.r32(bitmap + ndk::bm_Planes + i * 4);
    }
    const bool clip =
        map != 0 && (b.r8(map + ndk::cm_Flags) & ndk::USER_COPPER_CLIP) != 0;
    view.bottom =
        clip ? static_cast<i32>(static_cast<i16>(b.r16(vp + ndk::vp_DHeight))) : 10000;
    bool modes_beyond = false;
    if (view.deep) {
        view.across = mode_width;
        view.left = static_cast<i32>(kViewLordDx);
        view.delay = 0;
        view.modes = 0;
        view.laced = false;
        const u32 wanted = (view.shown_width * bytes_per_pixel(view.fmt) + 15) & ~15u;
        view.fetched = wanted < view.bytes_per_row ? wanted : view.bytes_per_row;
    } else {
        const u32 res = (vp_modes & display_modes::kViewSuperHires) != 0 ? 2
                        : (vp_modes & display_modes::kViewHires) != 0    ? 1
                                                                        : 0;
        u32 fetch = 0;
        if (res == 1 && rec.depth > 4) {
            fetch = 1;
        } else if (res == 2) {
            fetch = rec.depth <= 2 ? 0 : rec.depth <= 4 ? 1 : 2;
        }
        const i32 cycle = static_cast<i32>((8u >> res) << fetch);
        const i32 left = static_cast<i32>(kViewLordDx) +
                         static_cast<i16>(b.r16(vp + ndk::vp_DxOffset)) /
                             static_cast<i32>(1u << res);
        const i32 period = cycle * 2;
        const i32 phase = ((left - 1) % period + period) % period;
        view.across = 320u << res;
        view.left = left;
        view.delay = static_cast<u32>(phase) * 4;
        view.laced = (vp_modes & display_modes::kViewLace) != 0;
        u32 modes = 0;
        if ((vp_modes & display_modes::kViewHires) != 0) {
            modes |= 0x8000;
        }
        if ((vp_modes & display_modes::kViewHam) != 0) {
            modes |= 0x0800;
        }
        if ((vp_modes & kViewDualPlayfield) != 0) {
            modes |= 0x0400;
        }
        if ((vp_modes & display_modes::kViewSuperHires) != 0) {
            modes |= 0x0040;
        }
        view.modes = modes;
        view.fetched = ((view.shown_width >> res) + 15) / 16 * (2u << res);
        modes_beyond =
            (vp_modes & (display_modes::kViewHam | display_modes::kViewExtraHalfBrite |
                         kViewDualPlayfield)) != 0;
        const u32 colours = map != 0 ? b.r16(map + ndk::cm_Count) : 0;
        if (rec.depth == 6 && colours <= 32) {
            modes_beyond = true;
        }
    }
    CopperTable* const table = new (std::nothrow) CopperTable;
    if (table == nullptr || !compile_user_copper(rec.copper_list, view, *table)) {
        delete table;
        rec.copper_full = false;
        rec.copper_beyond = false;
        rec.copper_list = NothrowArray<UserCopIns>{};
        return nullptr;
    }
    rec.copper_beyond = table->beyond || modes_beyond;
    if (table->colours.empty() && table->rows.empty()) {
        delete table;
        return nullptr;
    }
    return table;
}

void Intuition::show_copper(ScreenRecord& rec, CopperTable* table) {
    if (display_ == nullptr || display_->copper.swap == nullptr) {
        delete table;
        return;
    }
    rec.copper = table != nullptr;
    CopperTable* const old = display_->copper.swap(display_->copper.ctx, rec.addr, table);
    if (rethinking_ && table != nullptr && !rec.copper_replaced) {
        rec.copper_replaced = true;
        rec.copper_before = old;
        return;
    }
    // The display may have drawn some rows with this one too.
    drop_copper_before(rec);
    delete old;
}

void Intuition::drop_copper_before(ScreenRecord& rec) {
    delete std::exchange(rec.copper_before, nullptr);
}

// Takes the screen's row table from the display while the chip set shows its
// list, and keeps it unless a newer one is kept already.
void Intuition::park_copper(ScreenRecord& rec) {
    if (!rec.copper || display_ == nullptr || display_->copper.swap == nullptr) {
        return;
    }
    rec.copper = false;
    CopperTable* const table = display_->copper.swap(display_->copper.ctx, rec.addr, nullptr);
    if (rec.copper_table == nullptr) {
        rec.copper_table = table;
    } else {
        delete table;
    }
}

// Has the display show the screens by their row tables, not by a copper
// list of theirs.
void Intuition::show_copper_tables() {
    screens_copper_shown_ = false;
    graphics_->drop_screens_list();
    for (ScreenRecord& rec : screen_records_) {
        if (rec.copper_table != nullptr) {
            show_copper(rec, std::exchange(rec.copper_table, nullptr));
        }
    }
}

// Makes the screens' copper list again after a change of what the display
// shows, when they have one or a screen may need one.
void Intuition::follow_screens_copper() {
    const auto needs_copper = [this](const ScreenRecord& rec) {
        if (rec.copper_full) {
            return true;
        }
        if (rec.surface.deep || machine_ == nullptr) {
            return false;
        }
        return beyond_row_tables(*machine_, rec.addr + ndk::sc_ViewPort);
    };
    if (screens_copper_shown_ || screen_records_.find_if(needs_copper) != nullptr) {
        update_screens_copper();
    }
}

// Builds the screens' copper list when a visible planar screen has a user
// list the table does not show: one that is not laced and does more than the
// table, or one that goes beyond it, or one with a second playfield or with
// its colours moved. Without one the tables show the screens.
void Intuition::update_screens_copper() {
    if (machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    ShownScreen shown[DisplayState::kMaxShownScreens]{};
    u32 count = 0;
    if (display_ != nullptr) {
        count = std::min<u32>(display_->shown_count, DisplayState::kMaxShownScreens);
        for (u32 i = 0; i < count; ++i) {
            shown[i] = display_->shown[i];
        }
    }
    if (count == 0 && front_ != 0) {
        if (const ScreenRecord* rec = find_screen_record(front_); rec != nullptr) {
            const ViewSize view = view_of(*rec);
            shown[0] = ShownScreen{front_,
                                   rec->shown,
                                   static_cast<u16>(rec->top),
                                   static_cast<u16>(view.width),
                                   static_cast<u16>(view.height),
                                   rec->surface.deep,
                                   rec->surface.fmt};
            count = 1;
        }
    }
    const auto open = [this](u32 screen) {
        return std::find(screens_.begin(), screens_.end(), screen) != screens_.end();
    };
    Bus b(*machine_);
    const bool chipset = display_ == nullptr || display_->copper.chipset;
    bool any_full = false;
    for (u32 i = 0; i < count && chipset; ++i) {
        const ScreenRecord* rec = find_screen_record(shown[i].screen);
        if (rec == nullptr || rec->surface.deep || !open(rec->addr)) {
            continue;
        }
        const u32 vp = rec->addr + ndk::sc_ViewPort;
        const u32 modes = b.r16(vp + ndk::vp_Modes);
        const bool beyond_tables = beyond_row_tables(*machine_, vp);
        if (!rec->copper_full && !beyond_tables) {
            continue;
        }
        const bool laced = (modes & display_modes::kViewLace) != 0;
        if (beyond_tables || rec->copper_beyond || !laced) {
            any_full = true;
        }
    }
    if (!any_full) {
        show_copper_tables();
        return;
    }
    u32 rows = display_ != nullptr ? std::max<u32>(display_->mode_height, 1) : 0;
    if (rows == 0 && count != 0) {
        rows = std::max<u32>(shown[0].view_height, 1);
    }
    screen_stack::Stacked stacked[DisplayState::kMaxShownScreens]{};
    for (u32 i = 0; i < count; ++i) {
        stacked[i] = screen_stack::Stacked{shown[i].top,
                                           std::max<u32>(shown[i].view_height, 1)};
    }
    NothrowArray<Graphics::ScreenPart> parts;
    // The lists are copies: making the screens' list may run a program's
    // patches, which may close a screen or read its list again.
    NothrowArray<UserCopIns> users[DisplayState::kMaxShownScreens];
    bool room = true;
    for (u32 i = 0; i < count && room; ++i) {
        const ScreenRecord* rec = find_screen_record(shown[i].screen);
        if (rec == nullptr || rec->surface.deep || !open(rec->addr)) {
            continue;
        }
        const screen_stack::Band band = screen_stack::band_of(stacked, i, rows);
        u32 visible = band.empty() ? 0 : band.bottom - band.top;
        if (visible > rec->height) {
            visible = rec->height;
        }
        if (visible == 0) {
            continue;
        }
        const u32 vp = rec->addr + ndk::sc_ViewPort;
        const u32 modes = b.r16(vp + ndk::vp_Modes);
        const i32 step = (modes & display_modes::kViewLace) != 0 ? 2 : 1;
        const i32 top = static_cast<i32>(kViewLordDy) + static_cast<i32>(rec->top) / step;
        room = users[i].assign(rec->copper_list) &&
               parts.push_back(Graphics::ScreenPart{vp, top, visible, &users[i]});
    }
    if (!room || parts.empty() || !graphics_->show_screens(parts)) {
        show_copper_tables();
        return;
    }
    for (ScreenRecord& rec : screen_records_) {
        park_copper(rec);
    }
    screens_copper_shown_ = true;
}

// Frees the screen's user copper list, as CloseScreen does, and its colours
// leave the display.
void Intuition::drop_screen_copper(u32 screen) {
    ScreenRecord* const rec = find_screen_record(screen);
    if (rec != nullptr) {
        rec->copper_full = false;
        rec->copper_beyond = false;
        rec->copper_list = NothrowArray<UserCopIns>{};
        if (rec->copper_table != nullptr) {
            delete rec->copper_table;
            rec->copper_table = nullptr;
        }
        drop_copper_before(*rec);
        if (rec->copper) {
            show_copper(*rec, nullptr);
        }
    }
    graphics_->free_vport_cop_lists(screen + ndk::sc_ViewPort);
    follow_screens_copper();
}

void Intuition::rethink_display_now() {
    if (graphics_->program_view_shown() || graphics_->program_list_shown()) {
        graphics_->show_system_view();
    }
    // The display keeps the table of each screen until it gets the new one:
    // an interrupt or another processor may draw rows in between, which are
    // then drawn as the rest was.
    for (ScreenRecord& rec : screen_records_) {
        drop_copper_before(rec);
        rec.copper_replaced = false;
        if (rec.copper_table != nullptr) {
            delete rec.copper_table;
            rec.copper_table = nullptr;
        }
        rec.copper_table = read_copper(rec);
        if (rec.copper_table == nullptr && rec.copper) {
            show_copper(rec, nullptr);
        }
    }
    rethinking_ = true;
    update_screens_copper();
    rethinking_ = false;
    show_pointer();
    u32 shown[DisplayState::kMaxShownScreens]{};
    u32 count = 0;
    if (display_ != nullptr) {
        count = std::min<u32>(display_->shown_count, DisplayState::kMaxShownScreens);
        for (u32 i = 0; i < count; ++i) {
            shown[i] = display_->shown[i].screen;
        }
    }
    if (count == 0 && front_ != 0) {
        shown[0] = front_;
        count = 1;
    }
    for (u32 i = 0; i < count; ++i) {
        ScreenRecord* const rec = find_screen_record(shown[i]);
        CopperTable* const old =
            rec != nullptr ? std::exchange(rec->copper_before, nullptr) : nullptr;
        if (old != nullptr && rec->copper && display_ != nullptr &&
            display_->copper.redraw != nullptr) {
            raster::wait_accel();
            display_->copper.redraw(display_->copper.ctx, *machine_, shown[i], *old);
        } else {
            refresh_screen(shown[i]);
        }
        delete old;
    }
    for (ScreenRecord& rec : screen_records_) {
        drop_copper_before(rec);
    }
}

// body of: DisplayBeep display_beep
void Intuition::display_beep_body(u32 screen) {
    if (clock_ == nullptr || machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    const u64 until = clock_() + kFlashUs;
    bool begun = false;
    Bus b(*machine_);
    const auto colormap_flashes = [&](const ScreenRecord& rec) {
        if (rec.colormap == 0) {
            return false;
        }
        for (const ScreenRecord& other : screen_records_) {
            if (other.addr != rec.addr && other.addr != 0 && !inverts(other) &&
                other.colormap == rec.colormap && other.flash_until != 0) {
                return true;
            }
        }
        return false;
    };
    for (ScreenRecord& rec : screen_records_) {
        if (rec.addr == 0 || (screen != 0 && rec.addr != screen)) {
            continue;
        }
        if (inverts(rec)) {
            begun = begun || rec.flash_until == 0;
            rec.flash_until = until;
            continue;
        }
        if (colormap_flashes(rec)) {
            continue;
        }
        if (rec.flash_until == 0) {
            begun = true;
            rec.beep_high = rec.colors != 0 ? static_cast<u16>(b.r16(rec.colors)) : 0;
            rec.beep_low = rec.low_colors != 0 ? static_cast<u16>(b.r16(rec.low_colors)) : 0;
            const u16 flash = beep_colour(rec.beep_high);
            if (rec.colors != 0) {
                b.w16(rec.colors, flash);
            }
            if (rec.low_colors != 0) {
                b.w16(rec.low_colors, flash);
            }
            graphics_->set_view_colour(b, rec.addr + ndk::sc_ViewPort, 0, flash, flash);
            const u32 flags = b.r16(rec.addr + ndk::sc_Flags);
            b.w16(rec.addr + ndk::sc_Flags, flags | kBeepingFlag);
        }
        rec.flash_until = until;
    }
    // A flash made longer shows already: a program that writes BEL after BEL
    // does not have the display drawn again for each.
    if (begun) {
        publish_view();
        refresh_screen(front_);
    }
}

bool Intuition::ScreenBuffers::size(u32 width_, u32 height, u32 depth, Surface surface_,
                                    u32 entries) {
    surface = surface_;
    width = width_;
    if (surface.deep) {
        u32 row = 0;
        u32 bytes = 0;
        if (!deep_size(width, height, surface.fmt, row, bytes)) {
            return false;
        }
        bytes_per_row = row;
        plane_bytes = bytes;
        color_count = 256;
        color_bytes = color_count * 2;
        return true;
    }
    const u64 row_bytes = (static_cast<u64>(width) + 15) / 16 * 2;
    const u64 bytes = static_cast<u64>(depth) * row_bytes * height;
    if (bytes > 0xFFFFFFFF) {
        return false;
    }
    bytes_per_row = static_cast<u32>(row_bytes);
    plane_bytes = static_cast<u32>(bytes);
    const u32 least = std::max(1u << depth, kLeastColours);
    color_count = std::min(256u, std::max(least, entries));
    color_bytes = color_count * 2;
    return true;
}

bool Intuition::ScreenBuffers::allocate(Exec& exec, Graphics& graphics) {
    constexpr u32 kType = ndk::MEMF_CHIP | ndk::MEMF_CLEAR;
    const u32 pixel_type = (surface.deep ? ndk::MEMF_FAST : ndk::MEMF_CHIP) | kDisplayMemory;
    const auto pixels = [&](u32 bytes) {
        if (surface.deep) {
            if (const u32 at = graphics.alloc_video_memory(bytes, gfx::VramHeap::Kind::Screen);
                at != 0) {
                return at;
            }
        }
        return exec.alloc_mem(bytes, pixel_type);
    };
    planes = pixels(plane_bytes);
    backdrop_planes = planes != 0 ? pixels(plane_bytes) : 0;
    colors = exec.alloc_mem(color_bytes, kType);
    low_colors = exec.alloc_mem(color_bytes, kType);
    if (planes != 0 && backdrop_planes != 0 && colors != 0 && low_colors != 0) {
        return true;
    }
    release(exec, graphics);
    return false;
}

void Intuition::ScreenBuffers::release(Exec& exec, Graphics& graphics) {
    free_display_pixels(exec, graphics, planes, plane_bytes);
    free_display_pixels(exec, graphics, backdrop_planes, plane_bytes);
    exec.free_mem(colors, color_bytes);
    exec.free_mem(low_colors, color_bytes);
    *this = ScreenBuffers{};
}

bool Intuition::plane_memory_kept(u32 addr, u32 bytes) const {
    // A free that starts in the block is one of its planes, unless it gives
    // the whole block back as the screen itself does.
    const auto inside = [&](u32 block, u32 block_bytes) {
        if (block == 0 || bytes == 0 || addr < block ||
            static_cast<u64>(addr) >= static_cast<u64>(block) + block_bytes) {
            return false;
        }
        return !(addr == block && bytes == block_bytes);
    };
    for (const ScreenRecord& rec : screen_records_) {
        if (inside(rec.planes, rec.planes_bytes) ||
            inside(rec.backdrop_planes, rec.backdrop_planes_bytes)) {
            return true;
        }
    }
    for (const WindowRecord& rec : window_records_) {
        if (inside(rec.planes, rec.planes_bytes)) {
            return true;
        }
    }
    return false;
}

bool Intuition::keeps_plane_memory(void* ctx, u32 addr, u32 bytes) {
    return static_cast<const Intuition*>(ctx)->plane_memory_kept(addr, bytes);
}

bool Intuition::ScreenBuffers::attach(Bus& b, Graphics& graphics, u32 bitmap,
                                      u32 backdrop_bitmap, u32 map, u32 height, u32 depth,
                                      const u32* palette) const {
    bool attached = true;
    if (surface.deep) {
        attached = graphics.attach_deep(bitmap, planes, plane_bytes, bytes_per_row, width,
                                        height, surface.fmt, palette, map) &&
                   graphics.attach_deep(backdrop_bitmap, backdrop_planes, plane_bytes,
                                        bytes_per_row, width, height, surface.fmt, palette, map);
        if (!attached) {
            graphics.detach_deep(bitmap);
            graphics.detach_deep(backdrop_bitmap);
        }
    } else {
        graphics.detach_deep(bitmap);
        graphics.detach_deep(backdrop_bitmap);
        init_planar_bitmap(b, bitmap, bytes_per_row, height, depth, planes);
        init_planar_bitmap(b, backdrop_bitmap, bytes_per_row, height, depth, backdrop_planes);
    }
    if (!attached) {
        return false;
    }
    b.w16(map + ndk::cm_Count, color_count);
    b.w32(map + ndk::cm_ColorTable, colors);
    b.w32(map + ndk::cm_LowColorBits, low_colors);
    return true;
}

void Intuition::ScreenRecord::take(const ScreenBuffers& buffers) {
    planes = buffers.planes;
    planes_bytes = buffers.plane_bytes;
    backdrop_planes = buffers.backdrop_planes;
    backdrop_planes_bytes = buffers.plane_bytes;
    color_count = buffers.color_count;
    colors = buffers.colors;
    colors_bytes = buffers.color_bytes;
    low_colors = buffers.low_colors;
    low_colors_bytes = buffers.color_bytes;
}

Intuition::ViewSize Intuition::view_of(const ScreenRecord& rec) const {
    if (display_ != nullptr && (rec.addr == front_ || rec.surface.deep)) {
        return ViewSize{display_->mode_width, display_->mode_height};
    }
    const display_modes::Mode* mode = display_modes::find(rec.mode_id);
    const u32 width = mode != nullptr ? mode->width : 640;
    const u32 height = mode != nullptr ? mode->height : 400;
    return ViewSize{std::max(width, rec.width), std::max(height, rec.height)};
}

i32 Intuition::clamp_top(const ScreenRecord& rec, i32 top) const {
    const i32 keep = rec.quiet ? 1 : rec.metrics.bar_height() + 1;
    const i32 lowest = std::max(0, static_cast<i32>(view_of(rec).height) - keep);
    return std::clamp(top, 0, lowest);
}

void Intuition::place_screen(ScreenRecord& rec, i32 top) {
    rec.left = 0;
    rec.top = clamp_top(rec, top);
    Bus b(*machine_);
    const u32 vp = rec.addr + ndk::sc_ViewPort;
    b.w16(rec.addr + ndk::sc_LeftEdge, 0);
    b.w16(rec.addr + ndk::sc_TopEdge, static_cast<u32>(rec.top));
    b.w16(vp + ndk::vp_DxOffset, 0);
    b.w16(vp + ndk::vp_DyOffset, static_cast<u32>(rec.top));
    follow_screens_copper();
}

// A screen of the other kind than the front one, planar or deep, is not
// shown, nor one wholly behind those in front of it.
void Intuition::publish_view() {
    if (display_ == nullptr) {
        return;
    }
    ShownScreen list[DisplayState::kMaxShownScreens]{};
    u32 count = 0;
    const ScreenRecord* front = front_ != 0 ? find_screen_record(front_) : nullptr;
    if (front != nullptr) {
        screen_stack::Stacked stacked[DisplayState::kMaxShownScreens]{};
        const u32 rows = std::max<u32>(display_->mode_height, 1);
        for (const u32 screen : screens_) {
            if (count == DisplayState::kMaxShownScreens) {
                break;
            }
            const ScreenRecord* rec = find_screen_record(screen);
            if (rec == nullptr || rec->surface.deep != front->surface.deep) {
                continue;
            }
            const ViewSize view = view_of(*rec);
            stacked[count] = screen_stack::Stacked{static_cast<u32>(rec->top),
                                                   std::max<u32>(view.height, 1)};
            if (screen != front_ && screen_stack::band_of(stacked, count, rows).empty()) {
                continue;
            }
            list[count] = ShownScreen{screen,
                                      rec->shown,
                                      static_cast<u16>(rec->top),
                                      static_cast<u16>(view.width),
                                      static_cast<u16>(view.height),
                                      rec->surface.deep,
                                      rec->surface.fmt,
                                      rec->flash_until != 0 && inverts(*rec)};
            ++count;
        }
    }
    __atomic_fetch_add(&display_->shown_serial, 1, __ATOMIC_ACQ_REL);
    display_->mode_as_view = front != nullptr && exec_->program_shows_views(front->program);
    std::copy(std::begin(list), std::end(list), display_->shown);
    display_->shown_count = count;
    __atomic_fetch_add(&display_->shown_serial, 1, __ATOMIC_ACQ_REL);
    follow_screens_copper();
}

// body of: OpenScreenTagList open_screen open_screen_tag_list
u32 Intuition::open_screen_body(u32 new_screen, u32 tags) {
    Bus b(*machine_);
    if (new_screen == 0 && tags == 0) {
        // No screen description: the run ends as a bus error. The address
        // is even and one past guest memory.
        b.r32((machine_->mem.size + 1) & ~1u);
        return 0;
    }
    OpenArgs a;
    read_new_screen(b, new_screen, a);
    read_tags(b, tags, a);
    if (!b.ok()) {
        return 0;
    }
    // SA_LikeWorkbench goes before the other tags and after the NewScreen. The
    // screen has the size of another mode a tag names, and no more planes
    // than that shows.
    const ScreenRecord* like = a.like_workbench ? find_screen_record(default_screen_) : nullptr;
    const bool as_workbench = like != nullptr;
    bool workbench = wants_workbench_mode(a);
    bool own_depth = true;
    if (as_workbench) {
        OpenArgs given;
        read_tags(b, tags, given);
        const bool own_mode = given.display_id != kInvalidModeId;
        own_depth = given.depth != 0;
        a.display_id = like->mode_id;
        a.width = own_mode ? 0 : like->width;
        a.height = own_mode ? 0 : like->height;
        a.depth = like->depth;
        a.sys_font_given = given.font == 0;
        a.sys_font = 1;
        read_tags(b, tags, a);
        workbench = a.display_id == like->mode_id;
    }
    const display_modes::Mode* mode = display_modes::find(requested_mode_id(a, workbench));
    auto reject = [&](u32 error) -> u32 {
        if (a.error_code != 0) {
            b.w32(a.error_code, error);
        }
        return 0;
    };
    if (mode == nullptr) {
        return reject(ndk::OSERR_UNKNOWNMODE);
    }
    if (wants_standard_size(a.width)) {
        a.width = standard_extent(b, a.dclip, mode->width, ndk::ra_MinX, ndk::ra_MaxX);
    }
    if (wants_standard_size(a.height)) {
        a.height = standard_extent(b, a.dclip, mode->height, ndk::ra_MinY, ndk::ra_MaxY);
    }
    if (a.depth == 0) {
        a.depth = workbench ? 8 : 1;
    }
    // A screen in an Amiga mode keeps to what the machine's chips show; the
    // Workbench kind is Hombre's own screen and keeps the mode's full depth.
    if (!workbench && !display_modes::available(*mode)) {
        return reject(ndk::OSERR_NOCHIPS);
    }
    const u32 deepest = workbench ? mode->max_depth : display_modes::depth_limit(*mode);
    if (!own_depth) {
        a.depth = std::min(a.depth, deepest);
    }
    if (a.depth > deepest) {
        return reject(ndk::OSERR_TOODEEP);
    }
    // A listed HOMBRE mode opens in the format of the depth asked for.
    if (mode->any_depth) {
        mode = display_modes::find(display_modes::resolve(mode->id, a.depth));
        if (mode == nullptr) {
            return reject(ndk::OSERR_UNKNOWNMODE);
        }
    }
    if (!b.ok()) {
        return 0;
    }
    // A HOMBRE mode's screen is deep in the mode's format and has 256 pens,
    // whatever depth was asked for.
    const Surface surface{mode->deep, mode->pixfmt};
    if (surface.deep) {
        a.depth = 8;
    }
    if (a.pub_name != 0 && find_pub_screen(a.pub_name) != 0) {
        return reject(ndk::OSERR_PUBNOTUNIQUE);
    }
    if (a.width > 0xFFFF) {
        a.width = 0xFFFF;
    }
    if (a.height > 0xFFFF) {
        a.height = 0xFFFF;
    }

    if (!screen_records_.reserve()) {
        LogLine().text("intuition: screen limit reached").send();
        return 0;
    }

    ScreenBuffers buffers;
    if (!buffers.size(a.width, a.height, a.depth, surface, a.color_map_entries)) {
        LogLine().text("intuition: screen too large").send();
        return 0;
    }

    u32 screen = 0;
    u32 backdrop_bitmap = 0;
    u32 backdrop_rp = 0;
    u32 map = 0;
    u32 title = 0;
    u32 title_bytes = 0;
    u32 font_attr = 0;
    u32 ras_info = 0;
    u32 pub_node = 0;
    u32 pub_node_bytes = 0;
    auto fail = [&](const char* problem = "intuition: no memory for a screen") -> u32 {
        if (pub_node != 0) {
            exec_->free_mem(pub_node, pub_node_bytes);
        }
        if (font_attr != 0) {
            exec_->free_mem(font_attr, kScreenFontAttrBytes);
        }
        if (ras_info != 0) {
            exec_->free_mem(ras_info, ndk::RasInfo_SIZEOF);
        }
        if (title != 0) {
            exec_->free_mem(title, title_bytes);
        }
        if (map != 0) {
            exec_->free_mem(map, kColorMapBytes);
        }
        if (backdrop_rp != 0) {
            exec_->free_mem(backdrop_rp, ndk::RastPort_SIZEOF);
        }
        if (backdrop_bitmap != 0) {
            exec_->free_mem(backdrop_bitmap, ndk::BitMap_SIZEOF);
        }
        buffers.release(*exec_, *graphics_);
        if (screen != 0) {
            exec_->free_mem(screen, ndk::Screen_SIZEOF);
        }
        LogLine().text(problem).send();
        return 0;
    };

    screen = exec_->alloc_mem(ndk::Screen_SIZEOF, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
    if (screen == 0) {
        return fail();
    }
    exec_->watch_semaphore(screen + ndk::sc_LayerInfo + ndk::li_Lock);
    if (!buffers.allocate(*exec_, *graphics_)) {
        return fail();
    }
    backdrop_bitmap = exec_->alloc_mem(ndk::BitMap_SIZEOF, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
    if (backdrop_bitmap == 0) {
        return fail();
    }
    backdrop_rp = exec_->alloc_mem(ndk::RastPort_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (backdrop_rp == 0) {
        return fail();
    }
    map = exec_->alloc_mem(kColorMapBytes, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
    if (map == 0) {
        return fail();
    }
    if (a.title != 0) {
        title = copy_title(b, *exec_, a.title, title_bytes);
        if (title == 0) {
            return fail();
        }
    }
    font_attr = exec_->alloc_mem(kScreenFontAttrBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (font_attr == 0) {
        return fail();
    }
    ras_info = exec_->alloc_mem(ndk::RasInfo_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (ras_info == 0) {
        return fail();
    }
    if (a.pub_name != 0) {
        pub_node = copy_pub_node(a.pub_name, pub_node_bytes);
        if (pub_node == 0) {
            return fail();
        }
    }

    const u32 bitmap = screen + ndk::sc_BitMap;
    const u32 rp = screen + ndk::sc_RastPort;
    const u32 vp = screen + ndk::sc_ViewPort;
    b.w8(screen + ndk::sc_WBorTop, chrome::kWBorTop);
    b.w8(screen + ndk::sc_WBorLeft, chrome::kBorderLeft);
    b.w8(screen + ndk::sc_WBorRight, chrome::kBorderRight);
    b.w8(screen + ndk::sc_WBorBottom, chrome::kBorderBottom);
    b.w8(screen + ndk::sc_DetailPen, a.detail);
    b.w8(screen + ndk::sc_BlockPen, a.block);
    b.w32(screen + ndk::sc_Title, title);
    b.w32(screen + ndk::sc_DefaultTitle, title);
    b.w32(screen + kScNextScreen, 0);
    b.w16(screen + ndk::sc_Flags, (a.pub_name != 0 ? ndk::PUBLICSCREEN : ndk::CUSTOMSCREEN) |
                                    (a.show_title ? ndk::SHOWTITLE : 0));

    write_screen_size(b, screen, a.width, a.height, *mode);
    write_view_extra(b, screen, map, a.width, a.height, *mode);
    const u32* palette = surface.deep ? graphics_->palette_for(map) : nullptr;
    if (!buffers.attach(b, *graphics_, bitmap, backdrop_bitmap, map, a.height, a.depth,
                        palette)) {
        graphics_->release_palette(map);
        return fail();
    }

    graphics_->init_rastport(rp);
    b.w32(rp + ndk::rp_BitMap, a.bitmap != 0 ? a.bitmap : bitmap);
    graphics_->init_rastport(backdrop_rp);
    b.w32(backdrop_rp + ndk::rp_BitMap, backdrop_bitmap);

    b.w32(vp + ndk::vp_ColorMap, map);
    b.w32(ras_info + ndk::ri_BitMap, a.bitmap != 0 ? a.bitmap : bitmap);
    b.w32(vp + ndk::vp_RasInfo, ras_info);
    b.w8(map + ndk::cm_Flags, 0);
    b.w8(map + ndk::cm_Type, ndk::COLORMAP_TYPE_V39);
    const PlayfieldBases defaults{};
    b.w16(map + ndk::cm_Bp_0_base, defaults.first);
    b.w16(map + ndk::cm_Bp_1_base, defaults.second);
    b.w16(map + ndk::cm_SpriteBase_Even, defaults.sprite_even);
    b.w16(map + ndk::cm_SpriteBase_Odd, defaults.sprite_odd);
    b.w32(map + ndk::cm_vp, vp);
    // The first screen is the one that becomes the default, so it takes the
    // palette IPrefs sent before it opened, as one like it does; other
    // screens keep the default.
    const bool becomes_default = default_screen_ == 0;
    write_default_palette(b, a.depth, buffers.color_count, buffers.colors, buffers.low_colors,
                          becomes_default || as_workbench ? palette_prefs_set_ : nullptr,
                          palette_prefs_);
    if (surface.deep) {
        graphics_->palettes_changed();
    }

    // The screen joins the list under IntuitionBase's lock, and a public one
    // under that of the public screens, where another may have taken its name
    // while this task waited.
    LockSet base(*exec_);
    base.add(ibase_lock_);
    base.add(pub_node != 0 ? pub_list_lock_ : 0);
    const bool had = base.acquire();
    const bool taken = pub_node != 0 && find_pub_screen(a.pub_name) != 0;
    if (!had || taken || !screen_records_.reserve()) {
        graphics_->detach_deep(bitmap);
        graphics_->detach_deep(backdrop_bitmap);
        graphics_->release_palette(map);
        if (taken) {
            (void)reject(ndk::OSERR_PUBNOTUNIQUE);
        }
        return fail("intuition: the screen cannot open now");
    }
    screens_.insert(screens_.begin(), screen);
    front_ = screen;
    display_->front_screen = screen;
    show_front_mode(mode->id);
    display_->palette_dirty = false;
    write_links();
    ScreenRecord* rec = screen_records_.add();
    rec->addr = screen;
    rec->owner = exec_->this_task();
    rec->program = exec_->program_of(rec->owner);
    rec->screen_bytes = ndk::Screen_SIZEOF;
    rec->take(buffers);
    rec->colormap_entries = a.color_map_entries;
    rec->backdrop_bitmap = backdrop_bitmap;
    rec->backdrop_bitmap_bytes = ndk::BitMap_SIZEOF;
    rec->backdrop_rp = backdrop_rp;
    rec->backdrop_rp_bytes = ndk::RastPort_SIZEOF;
    rec->colormap = map;
    rec->colormap_bytes = kColorMapBytes;
    rec->title = title;
    rec->title_bytes = title_bytes;
    rec->font_attr = font_attr;
    rec->width = a.width;
    rec->height = a.height;
    rec->depth = a.depth;
    rec->mode_id = mode->id;
    rec->quiet = a.quiet;
    rec->draggable = a.draggable;
    rec->show_title = a.show_title;
    rec->ras_info = ras_info;
    if (pub_node != 0) {
        // A public screen opens private: PubScreenStatus lets the others in.
        rec->pub_node = pub_node;
        rec->pub_node_bytes = pub_node_bytes;
        rec->pub_private = true;
        rec->pub_sig_bit = a.pub_sig;
        rec->pub_sig_task =
            a.pub_task == 0 && a.pub_sig != kNoPubSignal ? rec->owner : a.pub_task;
        pub_screens_.push_back(screen);
        write_pub_list();
    }
    rec->shown = a.bitmap != 0 ? a.bitmap : bitmap;
    rec->retake = false;
    rec->buffer_count = 0;
    rec->orphan = 0;
    rec->surface = surface;
    rec->palette = palette;
    rec->copper = false;
    rec->copper_full = false;
    rec->copper_beyond = false;
    load_screen_colors(*graphics_, b, vp, a);
    if (a.video_control != 0) {
        graphics_->video_control(map, a.video_control);
    }
    rec->palette_colour0 = (static_cast<u32>(b.r16(rec->colors)) << 16) |
                           (rec->low_colors != 0 ? b.r16(rec->low_colors) : 0);
    record_chrome_pens(*rec);
    rec->chrome_owned = rec->depth >= 5;
    graphics_->set_vp_mode_id(vp, mode->id);
    rec->first_window = 0;
    rec->pending = Rect{0, 0, -1, -1};
    if (chrome::style_for_depth(a.depth) == chrome::Style::Modern) {
        rebuild_shade_tables(*rec);
    }
    // SA_SysFont 1 asks for the screen font of the preferences, which the
    // windows do not take into their RastPorts; SA_SysFont 0 and a screen
    // that names no font get the default font, any other its own.
    const bool preferred = a.sys_font_given && a.sys_font == 1;
    set_screen_font(*rec, preferred ? screen_font_attr() : a.sys_font_given ? 0 : a.font,
                    !preferred);
    place_screen(*rec, static_cast<i16>(a.top));
    give_back_program_list(graphics_);
    publish_view();

    const i32 right = static_cast<i32>(a.width) - 1;
    const i32 bottom = static_cast<i32>(a.height) - 1;
    begin_batch();
    graphics_->set_pens(backdrop_rp, 0, 0, ndk::JAM2);
    graphics_->rect_fill(backdrop_rp, 0, 0, right, bottom);
    // What the program's own bitmap holds stays, under the title bar.
    raster::Bitmap given{};
    raster::Bitmap backdrop{};
    if (a.bitmap != 0 && raster::load_bitmap(b, a.bitmap, given) &&
        raster::load_bitmap(b, backdrop_bitmap, backdrop)) {
        const raster::AccelGuard accel;
        raster::copy_rect(b, given, 0, 0, backdrop, 0, 0, right + 1, bottom + 1);
        // The screen's own BitMap names the same planes.
        for (u32 at = 0; !surface.deep && at < ndk::BitMap_SIZEOF; at += 4) {
            b.w32(bitmap + at, b.r32(a.bitmap + at));
        }
    }
    // A quiet screen shows no title bar: Intuition draws none on it.
    if (!a.quiet) {
        chrome::draw_screen_bar(*graphics_, b, backdrop_rp, a.width, title,
                                screen_pens(b, rec->draw_info, pen_prefs_for(rec->depth)),
                                rec->metrics, screen_depth_held(screen));
    }
    compose(screen, Rect{0, 0, right, bottom});
    end_batch();
    if (becomes_default && chrome::style_for_depth(a.depth) == chrome::Style::Modern) {
        update_chrome_palette(screen);
    }
    // A screen opened while an alert is up goes behind it.
    if (alert_.screen != 0 && alert_.screen != screen) {
        screen_to_front_now(alert_.screen);
    }
    return screen;
}

// body of: CloseScreen close_screen
bool Intuition::close_screen_body(u32 screen) {
    if (!has_screen(screen) || has_windows(screen) || pub_lock_count(screen) != 0) {
        return false;
    }
    LockSet locks(*exec_);
    if (!take_locks(*exec_, locks, removing_ != 0 ? LockWait::WhenFree : LockWait::Block,
                    [&](LockSet& set) { closing_locks(set, screen); })) {
        return false;
    }
    // It may have changed while this task waited.
    const auto at = std::find(screens_.begin(), screens_.end(), screen);
    if (at == screens_.end() || has_windows(screen) || pub_lock_count(screen) != 0) {
        return false;
    }
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return false;
    }
    const bool was_front = at == screens_.begin();
    const bool was_shown = display_shows(*display_, screen);
    const u32 width = rec->width;
    const u32 height = rec->height;

    // What was dragged over the screen goes with it.
    if (icon_drag_.screen == screen) {
        icon_drag_ = IconDrag{};
    }
    if (drag_box_.screen == screen) {
        drag_box_ = DragBox{};
    }
    if (drag_screen_ == screen) {
        drag_ = Drag::None;
        drag_screen_ = 0;
    }
    if (pressed_gadget_screen_ == screen) {
        pressed_gadget_screen_ = 0;
        if (pressed_gadget_ == GadgetKind::ScreenDepth) {
            pressed_gadget_ = GadgetKind::None;
            bar_button_lit_ = false;
        }
    }
    if (input_screen_ == screen) {
        input_screen_ = 0;
    }
    if (alert_closing_ == screen) {
        alert_closing_ = 0;
    }
    // An alert whose screen closes is answered as by the right button. The
    // waiting task is woken at the end: signalling may run patched code.
    u32 alert_waiter = 0;
    if (alert_.screen == screen) {
        alert_.screen = 0;
        alert_.answered = true;
        alert_.left = false;
        alert_waiter = alert_.waiter;
        if (alert_waiter == 0) {
            alert_ = Alert{};
        }
    }
    screens_.erase(at);
    write_links();
    drop_screen_copper(screen);
    drop_pub_node(*rec);
    graphics_->detach_deep(screen + ndk::sc_BitMap);
    graphics_->detach_deep(rec->backdrop_bitmap);
    graphics_->release_palette(rec->colormap);
    if (rec->backdrop_rp != 0) {
        exec_->free_mem(rec->backdrop_rp, rec->backdrop_rp_bytes);
    }
    if (rec->backdrop_planes != 0) {
        free_display_pixels(*exec_, *graphics_, rec->backdrop_planes,
                            rec->backdrop_planes_bytes);
    }
    if (rec->backdrop_bitmap != 0) {
        exec_->free_mem(rec->backdrop_bitmap, rec->backdrop_bitmap_bytes);
    }
    if (rec->planes != 0) {
        free_display_pixels(*exec_, *graphics_, rec->planes, rec->planes_bytes);
    }
    if (rec->low_colors != 0) {
        exec_->free_mem(rec->low_colors, rec->low_colors_bytes);
    }
    if (rec->colors != 0) {
        exec_->free_mem(rec->colors, rec->colors_bytes);
    }
    if (rec->colormap != 0) {
        exec_->free_mem(rec->colormap, rec->colormap_bytes);
    }
    if (rec->title_bytes != 0) {
        exec_->free_mem(rec->title, rec->title_bytes);
    }
    graphics_->close_font(rec->font);
    if (rec->font_attr != 0) {
        exec_->free_mem(rec->font_attr, kScreenFontAttrBytes);
    }
    if (rec->draw_info != 0) {
        exec_->free_mem(rec->draw_info, kDrawInfoBytes);
    }
    if (rec->ras_info != 0) {
        exec_->free_mem(rec->ras_info, ndk::RasInfo_SIZEOF);
    }
    // Each buffer leaves the record before it is freed: freeing may run
    // patched guest code, which must not find it there.
    while (rec->buffer_count > 0) {
        const ScreenRecord::Buffer buffer = rec->buffers[--rec->buffer_count];
        graphics_->free_dbuf_info(buffer.dbi);
        exec_->free_mem(buffer.sb, ndk::ScreenBuffer_SIZEOF);
        if (buffer.owned) {
            graphics_->free_bitmap(buffer.bitmap);
        }
    }
    const u32 orphan = rec->orphan;
    rec->orphan = 0;
    if (orphan != 0) {
        graphics_->free_bitmap(orphan);
    }
    graphics_->clear_vp_mode_id(screen + ndk::sc_ViewPort);
    // Those waiting for the Layer_Info go on without it.
    exec_->unwatch_semaphore(screen + ndk::sc_LayerInfo + ndk::li_Lock);
    exec_->free_mem(screen, rec->screen_bytes);
    screen_records_.remove(rec);
    drop_changes(screen);
    if (default_screen_ == screen) {
        default_screen_ = 0;
    }
    give_back_program_list(graphics_);

    if (was_front) {
        front_ = screens_.empty() ? 0 : screens_.front();
        display_->front_screen = front_;
        show_front_mode(screen_mode_id(front_));
        publish_view();
        display_->palette_dirty = false;
        sync_base();
        if (front_ != 0) {
            refresh_screen(front_);
        } else {
            refresh_full(*display_, *machine_, 0, width, height);
        }
    } else {
        publish_view();
        if (was_shown && front_ != 0) {
            refresh_screen(front_);
        }
    }
    if (alert_waiter != 0) {
        exec_->signal_task(alert_waiter, kAlertSignal);
    }
    return true;
}

// body of: ScreenToFront screen_to_front
void Intuition::screen_to_front_body(u32 screen) {
    ask_change(Change{Change::Kind::ScreenToFront, screen});
}

// body of: MoveScreen move_screen
// The rows to move by go with the change, which adds them to the top the
// screen has when it is made.
void Intuition::move_screen_body(u32 screen, i32, i32 dy) {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec != nullptr && rec->draggable) {
        ask_change(Change{Change::Kind::ScreenMoveBy, screen, 0, dy});
    }
}

void Intuition::screen_to_front_now(u32 screen) {
    const auto at = std::find(screens_.begin(), screens_.end(), screen);
    if (at == screens_.end()) {
        return;
    }
    std::rotate(screens_.begin(), at, at + 1);
    front_ = screen;
    display_->front_screen = screen;
    show_front_mode(screen_mode_id(screen));
    display_->palette_dirty = false;
    write_links();
    give_back_program_list(graphics_);
    publish_view();
    refresh_screen(screen);
}

void Intuition::screen_to_back_now(u32 screen) {
    const auto at = std::find(screens_.begin(), screens_.end(), screen);
    if (at == screens_.end()) {
        return;
    }
    std::rotate(at, at + 1, screens_.end());
    front_ = screens_.front();
    display_->front_screen = front_;
    show_front_mode(screen_mode_id(front_));
    display_->palette_dirty = false;
    write_links();
    give_back_program_list(graphics_);
    publish_view();
    refresh_screen(front_);
}

void Intuition::move_screen_now(u32 screen, i32 top, bool by) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    const i32 before = rec->top;
    const i64 wanted = by ? i64{before} + top : i64{top};
    place_screen(*rec, static_cast<i32>(std::clamp<i64>(wanted, -0x8000'0000LL, 0x7FFF'FFFF)));
    if (rec->top == before) {
        return;
    }
    give_back_program_list(graphics_);
    publish_view();
    write_mouse_position();
    refresh_screen(front_);
}

Intuition::ScreenPoint Intuition::pointer_on(u32 screen) const {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || display_ == nullptr || display_->mode_width == 0 ||
        display_->mode_height == 0) {
        return ScreenPoint{view_x_, view_y_};
    }
    const ViewSize view = view_of(*rec);
    const i32 x = static_cast<i32>(static_cast<i64>(view_x_) * view.width / display_->mode_width);
    const i32 y =
        static_cast<i32>(static_cast<i64>(view_y_) * view.height / display_->mode_height);
    return ScreenPoint{x - rec->left, y - rec->top};
}

bool Intuition::pointer_from_screen(u32 screen, i32& x, i32& y) const {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || display_ == nullptr || display_->mode_width == 0 ||
        display_->mode_height == 0) {
        return false;
    }
    const ViewSize view = view_of(*rec);
    if (view.width == 0 || view.height == 0) {
        return false;
    }
    const i64 screen_x = static_cast<i64>(x) + rec->left;
    const i64 screen_y = static_cast<i64>(y) + rec->top;
    x = static_cast<i32>(screen_x * display_->mode_width / view.width);
    y = static_cast<i32>(screen_y * display_->mode_height / view.height);
    x = std::clamp(x, 0, static_cast<i32>(display_->mode_width) - 1);
    y = std::clamp(y, 0, static_cast<i32>(display_->mode_height) - 1);
    return true;
}

bool Intuition::pointer_move_from_screen(u32 screen, i32 from_x, i32 from_y, i32& x,
                                         i32& y) const {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || display_ == nullptr || display_->mode_width == 0 ||
        display_->mode_height == 0) {
        return false;
    }
    const ViewSize view = view_of(*rec);
    if (view.width == 0 || view.height == 0) {
        return false;
    }
    const i64 screen_x =
        static_cast<i64>(from_x) * view.width / display_->mode_width - rec->left;
    const i64 screen_y =
        static_cast<i64>(from_y) * view.height / display_->mode_height - rec->top;
    x += static_cast<i32>(screen_x);
    y += static_cast<i32>(screen_y);
    return pointer_from_screen(screen, x, y);
}

bool Intuition::pointer_from_tablet(u16 range_x, u16 range_y, u16 value_x, u16 value_y,
                                    i32& x, i32& y) const {
    if (range_x == 0 || range_y == 0 || display_ == nullptr || display_->mode_width == 0 ||
        display_->mode_height == 0) {
        return false;
    }
    x = static_cast<i32>(static_cast<i64>(value_x) * (display_->mode_width - 1) / range_x);
    y = static_cast<i32>(static_cast<i64>(value_y) * (display_->mode_height - 1) / range_y);
    x = std::clamp(x, 0, static_cast<i32>(display_->mode_width) - 1);
    y = std::clamp(y, 0, static_cast<i32>(display_->mode_height) - 1);
    return true;
}

// The screen a pointer event at row view_y of the view goes to: the one
// under it, except while something begun on a screen goes on.
u32 Intuition::pointer_screen(i32 view_y) const {
    const bool busy = buttons_ != 0 || menu_.active || drag_ != Drag::None ||
                      custom_.gadget != 0 || pressed_gadget_ != GadgetKind::None;
    return busy && has_screen(input_screen_) ? input_screen_ : screen_at_row(view_y);
}

u32 Intuition::screen_at_row(i32 view_y) const {
    if (display_ == nullptr || view_y < 0) {
        return front_;
    }
    const u32 count = std::min<u32>(display_->shown_count, DisplayState::kMaxShownScreens);
    screen_stack::Stacked stacked[DisplayState::kMaxShownScreens]{};
    for (u32 i = 0; i < count; ++i) {
        stacked[i] = screen_stack::Stacked{display_->shown[i].top,
                                           std::max<u32>(display_->shown[i].view_height, 1)};
    }
    const u32 at = screen_stack::screen_at(stacked, count, static_cast<u32>(view_y),
                                           std::max<u32>(display_->mode_height, 1));
    return at < count ? display_->shown[at].screen : front_;
}

bool Intuition::screen_in_use(u32 screen) const {
    const auto on = [&](u32 window) {
        const WindowRecord* rec = window != 0 ? find_window_record(window) : nullptr;
        return rec != nullptr && rec->screen == screen;
    };
    return (menu_.active && menu_.screen == screen) ||
           (drag_ != Drag::None && (drag_screen_ == screen || on(drag_window_))) ||
           (pressed_gadget_ != GadgetKind::None &&
            (pressed_gadget_screen_ == screen || on(pressed_gadget_window_))) ||
           (custom_.gadget != 0 && on(custom_.window)) || icon_drag_.screen == screen ||
           drag_box_.screen == screen;
}

// A buffer of the screen's own bitmap with SB_SCREEN_BITMAP; of the bitmap
// given, for a screen whose bitmap the program made; otherwise of a new
// bitmap like the shown one, a copy of it with SB_COPY_BITMAP.
u32 Intuition::alloc_screen_buffer(u32 screen, u32 bitmap, u32 flags) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || machine_ == nullptr ||
        rec->buffer_count == ScreenRecord::kMaxBuffers) {
        return 0;
    }
    unshare_screen_windows(screen);
    const raster::AccelGuard accel;
    ScreenRecord::Buffer buffer{};
    if ((flags & ndk::SB_SCREEN_BITMAP) != 0) {
        buffer.bitmap = rec->shown;
    } else if (bitmap != 0) {
        buffer.bitmap = bitmap;
    } else {
        buffer.bitmap = graphics_->alloc_bitmap(rec->width, rec->height, rec->depth,
                                                ndk::BMF_CLEAR | ndk::BMF_DISPLAYABLE,
                                                rec->shown);
        buffer.owned = true;
        // Patched guest code may have closed the screen meanwhile.
        rec = find_screen_record(screen);
        if (rec == nullptr) {
            if (buffer.bitmap != 0) {
                graphics_->free_bitmap(buffer.bitmap);
            }
            return 0;
        }
    }
    if (buffer.bitmap == 0) {
        return 0;
    }
    Bus b(*machine_);
    // The copy goes into a bitmap the program gave too, never into the
    // shown one itself.
    if ((flags & (ndk::SB_SCREEN_BITMAP | ndk::SB_COPY_BITMAP)) == ndk::SB_COPY_BITMAP &&
        buffer.bitmap != rec->shown) {
        raster::Bitmap from{};
        raster::Bitmap to{};
        if (raster::load_bitmap(b, rec->shown, from) &&
            raster::load_bitmap(b, buffer.bitmap, to)) {
            raster::copy_rect(b, from, 0, 0, to, 0, 0, static_cast<i32>(rec->width),
                              static_cast<i32>(rec->height));
            raster::cpu_access(to);
        }
    }
    buffer.dbi = graphics_->alloc_dbuf_info(screen + ndk::sc_ViewPort);
    buffer.sb = buffer.dbi != 0 ? exec_->alloc_mem(ndk::ScreenBuffer_SIZEOF,
                                                   ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR)
                                : 0;
    // The calls above may have run patched guest code: the screen may be
    // closed or full by now, so it is looked up again before the buffer is
    // kept.
    rec = buffer.sb != 0 ? find_screen_record(screen) : nullptr;
    if (rec == nullptr || rec->buffer_count == ScreenRecord::kMaxBuffers) {
        if (buffer.sb != 0) {
            exec_->free_mem(buffer.sb, ndk::ScreenBuffer_SIZEOF);
        }
        graphics_->free_dbuf_info(buffer.dbi);
        if (buffer.owned) {
            graphics_->free_bitmap(buffer.bitmap);
        }
        return 0;
    }
    if ((flags & ndk::SB_SCREEN_BITMAP) != 0) {
        // The bitmap shown now. One a freed buffer left shown becomes this
        // buffer's, so that showing another does not free it.
        buffer.bitmap = rec->shown;
        if (rec->orphan == buffer.bitmap) {
            buffer.owned = true;
            rec->orphan = 0;
        }
    }
    b.w32(buffer.sb + ndk::sb_BitMap, buffer.bitmap);
    b.w32(buffer.sb + ndk::sb_DBufInfo, buffer.dbi);
    rec->buffers[rec->buffer_count++] = buffer;
    return buffer.sb;
}

// What becomes of the bitmap is decided before the calls that free: they
// may run patched guest code, after which rec is not to be trusted. A
// bitmap another buffer of the screen still names becomes that buffer's.
void Intuition::release_buffer(ScreenRecord& rec, const ScreenRecord::Buffer& buffer) {
    u32 to_free = 0;
    if (buffer.owned) {
        ScreenRecord::Buffer* heir = nullptr;
        for (u32 i = 0; i < rec.buffer_count && heir == nullptr; ++i) {
            if (rec.buffers[i].bitmap == buffer.bitmap) {
                heir = &rec.buffers[i];
            }
        }
        if (heir != nullptr) {
            heir->owned = true;
        } else if (buffer.bitmap == rec.shown) {
            rec.orphan = buffer.bitmap;
        } else {
            to_free = buffer.bitmap;
        }
    }
    graphics_->free_dbuf_info(buffer.dbi);
    exec_->free_mem(buffer.sb, ndk::ScreenBuffer_SIZEOF);
    if (to_free != 0) {
        graphics_->free_bitmap(to_free);
    }
}

void Intuition::free_screen_buffer(u32 screen, u32 sb) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || sb == 0) {
        return;
    }
    for (u32 i = 0; i < rec->buffer_count; ++i) {
        if (rec->buffers[i].sb == sb) {
            const ScreenRecord::Buffer buffer = rec->buffers[i];
            rec->buffers[i] = rec->buffers[--rec->buffer_count];
            release_buffer(*rec, buffer);
            return;
        }
    }
}

// Fails while the user works with the screen's menus or gadgets: they are
// drawn into the bitmap shown.
bool Intuition::change_screen_buffer(u32 screen, u32 sb) {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || sb == 0 || screen_in_use(screen)) {
        return false;
    }
    for (u32 i = 0; i < rec->buffer_count; ++i) {
        if (rec->buffers[i].sb == sb) {
            const u32 bitmap = rec->buffers[i].bitmap;
            const u32 dbi = rec->buffers[i].dbi;
            graphics_->change_vp_bitmap(screen + ndk::sc_ViewPort, bitmap, dbi);
            return true;
        }
    }
    return false;
}

// A screen's ViewPort shows another bitmap: the display shows it at once,
// and compose takes it as it finds it.
bool Intuition::on_vp_bitmap(void* ctx, u32 vp, u32 bitmap) {
    Intuition& self = *static_cast<Intuition*>(ctx);
    ScreenRecord* rec = self.screen_records_.find_if(
        [vp](const ScreenRecord& r) { return r.addr + ndk::sc_ViewPort == vp; });
    if (rec == nullptr) {
        return false;
    }
    if (bitmap == rec->shown) {
        return true;
    }
    const u32 old_bitmap = rec->shown;
    self.unshare_screen_windows(rec->addr);
    Bus b(*self.machine_);
    const u32 old_row = old_bitmap != 0 ? b.r16(old_bitmap + ndk::bm_BytesPerRow) : 0;
    rec->shown = bitmap;
    const u32 new_row = bitmap != 0 ? b.r16(bitmap + ndk::bm_BytesPerRow) : 0;
    if (new_row != old_row && !rec->copper_list.empty()) {
        CopperTable* const table = self.make_copper_table(*rec);
        if (rec->copper) {
            self.show_copper(*rec, table);
        } else {
            delete rec->copper_table;
            rec->copper_table = table;
        }
    }
    rec->retake = true;
    // The orphan no longer shown leaves the record before anything else
    // runs.
    const u32 orphan = rec->orphan != bitmap ? rec->orphan : 0;
    if (orphan != 0) {
        rec->orphan = 0;
    }
    self.publish_view();
    self.refresh_screen(rec->addr);
    if (orphan != 0) {
        self.graphics_->free_bitmap(orphan);
    }
    return true;
}

void Intuition::remake_screen(u32 screen) {
    Bus b(*machine_);
    const ScreenRecord* const rec = find_screen_record(screen);
    const u32 ras_info = rec != nullptr ? b.r32(screen + ndk::sc_ViewPort + ndk::vp_RasInfo) : 0;
    const u32 bitmap = ras_info != 0 ? b.r32(ras_info + ndk::ri_BitMap) : 0;
    if (b.ok() && bitmap != 0 && bitmap != rec->shown) {
        (void)on_vp_bitmap(this, screen + ndk::sc_ViewPort, bitmap);
        return;
    }
    refresh_screen(screen);
}

}
