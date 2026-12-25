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

#include "gadtools_internal.hpp"

#include "../chrome/chrome_amiga.hpp"
#include "../chrome/chrome_skins.hpp"

namespace hombre {

using namespace gadtools_detail;

namespace {

// The largest arrow, in pixels, painted in the look of the sliders' knobs.
constexpr u32 kMaxArrowPixels = 64 * 16;

// The 3.1 default pens of a pressed button: FILLPEN and FILLTEXTPEN.
constexpr u32 kFillPen = 3;
constexpr u32 kFillTextPen = 2;
constexpr u32 kBackgroundPen = 0;

// Blocks of 68000 code a display function may run for one level.
constexpr u64 kLevelFuncBlocks = 1ull << 20;
// Blocks of 68000 code a list view's hook may run for one row.
constexpr u64 kRowHookBlocks = 1ull << 20;
// The characters of a level's text kept, as many as a format can usefully give.
constexpr u32 kMaxLevelText = 128;


// Up to max characters of the text at addr, without the underscore
// character that marks a keyboard shortcut.
u32 read_label(Bus& b, u32 addr, u8 underscore, char* out, u32 max) {
    u32 n = 0;
    for (u32 i = 0; addr != 0 && n < max && i < 255; ++i) {
        const u8 c = static_cast<u8>(b.r8(addr + i));
        if (!b.ok() || c == 0) {
            break;
        }
        if (underscore != 0 && c == underscore) {
            continue;
        }
        out[n++] = static_cast<char>(c);
    }
    return n;
}

// Where text starts, and its baseline, when it is placed per a PLACETEXT_
// flag on a gadget: beside the whole of it, or for PLACETEXT_IN centred in
// its box, which is inner_width wide.
struct TextOrigin {
    i32 x;
    i32 y;
};

TextOrigin text_origin(u32 place, i32 span, const Rect& whole, i32 inner_width, i32 baseline,
                       const Graphics::FontMetrics& cell) {
    if ((place & PLACETEXT_IN) != 0) {
        return {whole.x0 + (inner_width - span) / 2, baseline};
    }
    if ((place & PLACETEXT_RIGHT) != 0) {
        return {whole.x1 + 1 + kGadgetLabelGap, baseline};
    }
    const i32 centred = whole.x0 + (whole.x1 - whole.x0 + 1 - span) / 2;
    if ((place & PLACETEXT_ABOVE) != 0) {
        return {centred, whole.y0 - 4 - (cell.y_size - cell.baseline)};
    }
    if ((place & PLACETEXT_BELOW) != 0) {
        return {centred, whole.y1 + 3 + cell.baseline};
    }
    return {whole.x0 - span - kGadgetLabelGap, baseline};
}

// Whether the first conversion of the RawDoFmt format at fmt takes a word,
// as %d does, rather than a long, as %ld does.
bool format_takes_word(Bus& b, u32 fmt) {
    for (u32 c = b.r8(fmt); c != 0 && b.ok(); c = b.r8(++fmt)) {
        if (c != '%') {
            continue;
        }
        do {
            c = b.r8(++fmt);
        } while (c == '-' || c == '.' || (c >= '0' && c <= '9'));
        if (c != '%') {
            return c != 'l';
        }
    }
    return false;
}


// The cycle glyph, a loop with its arrow, 12 by 7 pixels.
constexpr const char* kCycleGlyph[] = {
    "..XXXXXX....",
    ".X......X...",
    "X........X..",
    "X......XXXXX",
    "X.......XXX.",
    ".X.......X..",
    "..XXXX......",
};
constexpr i32 kCycleGlyphWidth = 12;
constexpr i32 kCycleGlyphHeight = 7;
// The part of a cycle gadget left of its separator.
constexpr i32 kCycleKnob = 20;

// struct Hook: the code that is called.
constexpr u32 h_Entry = 8;

// struct LVDrawMsg, the message to a list view's hook, and its values.
constexpr u32 lvdm_MethodID = 0;
constexpr u32 lvdm_RastPort = 4;
constexpr u32 lvdm_DrawInfo = 8;
constexpr u32 lvdm_Bounds = 12;
constexpr u32 lvdm_State = 20;
constexpr u32 LVDrawMsg_SIZEOF = 24;
constexpr u32 LV_DRAW = 0x202;
constexpr u32 LVCB_UNKNOWN = 1;
constexpr u32 LVR_NORMAL = 0;
constexpr u32 LVR_SELECTED = 1;
constexpr u32 LVR_NORMALDISABLED = 2;
constexpr u32 LVR_SELECTEDDISABLED = 8;

// A palette's cells: the area they fill and how many columns and rows,
// chosen so a cell is as near square as the area allows.
struct PaletteGrid {
    i32 x = 0;
    i32 y = 0;
    i32 columns = 1;
    i32 rows = 1;
    i32 cell_w = 0;
    i32 cell_h = 0;
    i32 colors = 0;
};

PaletteGrid palette_grid(Bus& b, u32 gadget, i32 left, i32 top, i32 right, i32 bottom) {
    PaletteGrid g;
    g.colors = static_cast<i32>(b.r16(gadget + gt_Count));
    // GTPA_IndicatorWidth and GTPA_IndicatorHeight ask for a box of the
    // current colour, which gadtools stopped drawing with version 39.
    const i32 x0 = left + 2;
    const i32 y0 = top + 1;
    const i32 x1 = right - 2;
    const i32 y1 = bottom - 1;
    const i32 w = x1 - x0 + 1;
    const i32 h = y1 - y0 + 1;
    g.x = x0;
    g.y = y0;
    if (g.colors <= 0 || w <= 0 || h <= 0) {
        g.colors = 0;
        return g;
    }
    i32 best = -1;
    for (i32 columns = 1; columns <= g.colors; ++columns) {
        const i32 rows = (g.colors + columns - 1) / columns;
        const i32 cw = w / columns;
        const i32 ch = h / rows;
        if (cw < 1 || ch < 1) {
            continue;
        }
        const i32 score = cw > ch ? cw - ch : ch - cw;
        if (best < 0 || score < best) {
            best = score;
            g.columns = columns;
            g.rows = rows;
            g.cell_w = cw;
            g.cell_h = ch;
        }
    }
    if (best < 0) {
        g.colors = 0;
    }
    return g;
}

// The pen of the palette's colour number index.
u32 palette_pen(Bus& b, u32 gadget, i32 index) {
    const u32 table = b.r32(gadget + gt_ColorTable);
    return table != 0 ? b.r8(table + static_cast<u32>(index))
                      : b.r16(gadget + gt_ColorOffset) + static_cast<u32>(index);
}

}

chrome::Skin GadTools::gadget_skin(u32 rp) const {
    if (intuition_ != nullptr && rp != 0) {
        return intuition_->gadget_skin(rp);
    }
    if (machine_ == nullptr) {
        return chrome::Skin::Classic;
    }
    Bus b(*machine_);
    return chrome::skin_for_depth(chrome::rastport_depth(b, rp));
}

// One pass over a list view's rows by the hook of its program. The hook
// draws through a copy of the window's RastPort, made anew for each row, so
// the window's own stays as the program left it.
class GadTools::RowHook {
public:
    RowHook(GadTools& g, Bus& b, u32 window, u32 rp, u32 gadget)
        : g_(g),
          b_(b),
          window_(window),
          rp_(rp),
          gadget_(gadget),
          font_(b.r32(gadget + gt_Font)),
          disabled_((b.r16(gadget + gg_Flags) & ndk::GFLG_DISABLED) != 0) {
        const Machine& m = *g_.machine_;
        hook_ = b_.r32(gadget + gt_CallBack);
        // A hook that cannot be read is one that cannot be called.
        if (!b_.ok() || (hook_ & 1) != 0 ||
            !m.mem.read32(native::guest_address(m, hook_ + h_Entry), entry_) || entry_ == 0) {
            entry_ = 0;
            return;
        }
        draw_info_ = g_.intuition_->screen_draw_info(b_.r32(window + ndk::wd_WScreen));
        message_ = draw_info_ != 0
                       ? g_.exec_->alloc_mem(LVDrawMsg_SIZEOF + ndk::RastPort_SIZEOF,
                                             ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR)
                       : 0;
    }
    ~RowHook() {
        if (message_ != 0) {
            g_.exec_->free_mem(message_, LVDrawMsg_SIZEOF + ndk::RastPort_SIZEOF);
        }
    }
    RowHook(const RowHook&) = delete;
    RowHook& operator=(const RowHook&) = delete;

    bool disabled() const { return disabled_; }

    // Whether the list view and its window are still there: the hook may do
    // away with either.
    bool alive() const {
        return b_.ok() && g_.hooked_list(gadget_) != nullptr &&
               g_.intuition_->window_open(window_);
    }

    // True when the hook drew the row of the node in the box.
    bool draw(u32 node, const Rect& box, bool chosen) {
        Machine& m = *g_.machine_;
        // After a run that ended in the hook no more of the program runs.
        if (message_ == 0 || m.cpu.exit != m68k::ExitReason::None) {
            return false;
        }
        fill_message(box, chosen);
        if (!b_.ok() || !g_.exec_->enter_nested_run()) {
            return false;
        }
        u32 d[8];
        u32 a[8];
        for (u32 i = 0; i < 8; ++i) {
            d[i] = m.cpu.d[i];
            a[i] = m.cpu.a[i];
        }
        m.cpu.a[0] = hook_;
        m.cpu.a[1] = message_;
        m.cpu.a[2] = node;
        m68k::ExitReason why = m68k::ExitReason::None;
        {
            const GuestRun guest(*g_.exec_);
            why = m.jit->call_guest(entry_, kRowHookBlocks);
        }
        g_.exec_->leave_nested_run();
        if (why != m68k::ExitReason::Returned) {
            return false;
        }
        const u32 answer = m.cpu.d[0];
        for (u32 i = 0; i < 8; ++i) {
            m.cpu.d[i] = d[i];
            m.cpu.a[i] = a[i];
        }
        // Palette's hook draws the row and returns whatever is in D0.
        return answer != LVCB_UNKNOWN;
    }

private:
    void fill_message(const Rect& box, bool chosen) {
        const u32 rp = message_ + LVDrawMsg_SIZEOF;
        for (u32 at = 0; at < ndk::RastPort_SIZEOF; at += 2) {
            b_.w16(rp + at, b_.r16(rp_ + at));
        }
        b_.w32(rp + ndk::rp_AreaPtrn, 0);
        b_.w8(rp + ndk::rp_AreaPtSz, 0);
        b_.w8(rp + ndk::rp_Mask, 0xFF);
        b_.w8(rp + ndk::rp_AlgoStyle, 0);
        b_.w16(rp + ndk::rp_TxSpacing, 0);
        g_.graphics_->set_pens(rp, kTextPen, kBackgroundPen, ndk::JAM2);
        g_.graphics_->set_font(rp, font_);
        const u32 state = disabled_ ? (chosen ? LVR_SELECTEDDISABLED : LVR_NORMALDISABLED)
                                    : (chosen ? LVR_SELECTED : LVR_NORMAL);
        b_.w32(message_ + lvdm_MethodID, LV_DRAW);
        b_.w32(message_ + lvdm_RastPort, rp);
        b_.w32(message_ + lvdm_DrawInfo, draw_info_);
        b_.w16(message_ + lvdm_Bounds, static_cast<u16>(box.x0));
        b_.w16(message_ + lvdm_Bounds + 2, static_cast<u16>(box.y0));
        b_.w16(message_ + lvdm_Bounds + 4, static_cast<u16>(box.x1));
        b_.w16(message_ + lvdm_Bounds + 6, static_cast<u16>(box.y1));
        b_.w32(message_ + lvdm_State, state);
    }

    GadTools& g_;
    Bus& b_;
    u32 window_;
    u32 rp_;
    u32 gadget_;
    u32 font_;
    bool disabled_;
    u32 hook_ = 0;
    u32 entry_ = 0;
    u32 draw_info_ = 0;
    // The LVDrawMsg and the RastPort after it, 0 when no hook can be called.
    u32 message_ = 0;
};

// A list view's rows: the names of its nodes a row each from its top
// ordinal on, as many as it has rows for. The selected one shows in the
// fill pens when GTLV_ShowSelected was given. With a hook each row is the
// hook's to draw, its background too, and those it leaves are drawn here,
// over the background, as is what is left below the last.
void GadTools::draw_list(Bus& b, u32 rp, u32 gadget, i32 left, i32 top, i32 right,
                         i32 bottom, u32 font, RowHook* hook) {
    Graphics& gfx = *graphics_;
    const u32 list = b.r32(gadget + gt_Text);
    const u32 first = b.r32(gadget + gt_Total);
    const bool shows = (b.r16(gadget + gt_Options) & kOptShowSelected) != 0;
    const u32 selected = shows ? b.r32(gadget + gt_Number) : kNoOrdinal;
    const i32 row_h = static_cast<i32>(b.r16(gadget + gt_RowHeight));
    const u32 rows = b.r16(gadget + gt_Visible);
    const Graphics::FontMetrics cell = gfx.font_metrics(font);
    const i32 room = right - left - 6;
    i32 y = top + kListViewFrame;
    const auto clear = [&](i32 y1) {
        if (hook != nullptr && y <= y1 && left + 2 <= right - 2) {
            gfx.set_pens(rp, kBackgroundPen, 0, ndk::JAM1);
            gfx.rect_fill(rp, left + 2, y, right - 2, y1);
        }
    };
    const auto dot = [&](i32 y1) {
        if (hook != nullptr && hook->disabled()) {
            ghost(rp, ndk::GFLG_DISABLED, left + 2, y, right - 2, y1);
        }
    };
    if (list == 0 || room < cell.x_size || row_h <= 0) {
        clear(bottom - kListViewFrame);
        dot(bottom - kListViewFrame);
        return;
    }
    const chrome::Skin skin = gadget_skin(rp);
    const chrome::Look look{chrome::rastport_depth(b, rp)};
    const bool themed = skin == chrome::Skin::OS4 || skin == chrome::Skin::Elementary;
    u32 ordinal = 0;
    for (u32 node = b.r32(list); node != 0 && b.r32(node) != 0 && ordinal < kMaxListNodes &&
                                 b.ok();
         node = b.r32(node), ++ordinal) {
        if (ordinal < first) {
            continue;
        }
        if (ordinal - first >= rows || y + row_h - 1 > bottom - kListViewFrame) {
            break;
        }
        const bool chosen = ordinal == selected;
        if (hook != nullptr) {
            const Rect box{left + 2, y, right - 2, y + row_h - 1};
            const bool drawn = hook->draw(node, box, chosen);
            if (!hook->alive()) {
                return;
            }
            if (drawn) {
                y += row_h;
                continue;
            }
            clear(y + row_h - 1);
        }
        if (chosen) {
            gfx.set_pens(rp, themed ? look(chrome::kActiveBar4) : kFillPen, 0, ndk::JAM1);
            gfx.rect_fill(rp, left + 2, y, right - 2, y + row_h - 1);
        }
        char name[256];
        const u32 length = read_label(b, b.r32(node + ndk::LN_NAME), 0, name, sizeof name);
        const u8* chars = reinterpret_cast<const u8*>(name);
        const u32 shown = gfx.text_fit(font, chars, length, room);
        if (shown > 0) {
            // The text sits in the middle of a row higher than the font,
            // the odd line above it.
            const i32 text_top = y + (row_h - cell.y_size + 1) / 2;
            const u8 ink = chosen ? (themed ? look(chrome::kMenuLitPen) : kFillTextPen)
                                  : kTextPen;
            gfx.set_pens(rp, ink, 0, ndk::JAM1);
            gfx.move(rp, left + 4, text_top + cell.baseline);
            gfx.plain_text_in(rp, font, chars, shown);
        }
        dot(y + row_h - 1);
        y += row_h;
    }
    clear(bottom - kListViewFrame);
    dot(bottom - kListViewFrame);
}

// The rows alone of a list view of the window, by its hook.
void GadTools::draw_list_rows(Bus& b, u32 window, u32 rp, u32 gadget) {
    const i32 left = static_cast<i16>(b.r16(gadget + ndk::gg_LeftEdge));
    const i32 top = static_cast<i16>(b.r16(gadget + ndk::gg_TopEdge));
    const i32 width = static_cast<i16>(b.r16(gadget + ndk::gg_Width));
    const i32 height = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
    if (rp == 0 || !b.ok() || width <= 0 || height <= 0) {
        return;
    }
    RowHook hook(*this, b, window, rp, gadget);
    draw_list(b, rp, gadget, left, top, left + width - 1, top + height - 1,
              b.r32(gadget + gt_Font), &hook);
}

// The background between a list view's rows and its box, under its frame.
void GadTools::draw_list_edge(u32 rp, i32 left, i32 top, i32 right, i32 bottom) {
    if (right - left < 2 * kListViewFrame || bottom - top < 2 * kListViewFrame) {
        return;
    }
    Graphics& gfx = *graphics_;
    gfx.set_pens(rp, kBackgroundPen, 0, ndk::JAM1);
    gfx.rect_fill(rp, left, top, right, top + kListViewFrame - 1);
    gfx.rect_fill(rp, left, bottom - kListViewFrame + 1, right, bottom);
    gfx.rect_fill(rp, left, top, left + kListViewFrame - 1, bottom);
    gfx.rect_fill(rp, right - kListViewFrame + 1, top, right, bottom);
}

GadTools::HookedList* GadTools::hooked_list(u32 list) {
    for (HookedList& h : hooked_lists_) {
        if (h.list == list) {
            return &h;
        }
    }
    return nullptr;
}

// Notes a list view just made that has a hook. Those a program left behind
// when it ended go: their memory holds no such list view any more.
void GadTools::keep_hooked_list(Bus& b, u32 list) {
    std::erase_if(hooked_lists_, [&](const HookedList& h) {
        return h.list == list || b.r16(h.list + gt_Kind) != LISTVIEW_KIND ||
               b.r32(h.list + gt_CallBack) == 0 || b.r32(h.list + gt_Scroller) != h.scroller ||
               b.r32(h.scroller + gt_Owner) != h.list;
    });
    if (b.r32(list + gt_CallBack) != 0 && b.ok()) {
        hooked_lists_.push_back(HookedList{list, b.r32(list + gt_Scroller), 0, 0});
    }
}

// A list view, or the scroller of one, is about to be freed: a message of
// the scroller still waiting would name whatever its memory holds next.
void GadTools::forget_hooked_list(u32 gadget) {
    for (usize i = 0; i < hooked_lists_.size(); ++i) {
        const HookedList h = hooked_lists_[i];
        if (h.list != gadget && h.scroller != gadget) {
            continue;
        }
        hooked_lists_.erase(hooked_lists_.begin() + i);
        if (h.told != 0 && intuition_ != nullptr) {
            intuition_->drop_gadget_messages(h.told, h.scroller);
        }
        return;
    }
}

// The rows of the list view are to be drawn when its program next fetches a
// message. The message sent wakes it when it waits for one; until the rows
// are drawn it needs no second.
void GadTools::queue_list(u32 window, u32 list) {
    HookedList* h = hooked_list(list);
    if (h == nullptr) {
        return;
    }
    const bool waits =
        h->window == window && intuition_->gadget_message_waiting(window, h->scroller);
    h->window = window;
    if (!waits) {
        h->told = window;
        intuition_->post_gadget_message(window, h->scroller);
    }
}

bool GadTools::is_list_message(Bus& b, u32 message) const {
    const Machine& m = b.machine();
    u32 idcmp_class = 0;
    u32 address = 0;
    if (message == 0 || (message & 1) != 0 || hooked_lists_.empty() ||
        !m.mem.read32(native::guest_address(m, message + ndk::im_Class), idcmp_class) ||
        !m.mem.read32(native::guest_address(m, message + ndk::im_IAddress), address)) {
        return false;
    }
    // Only the message is read: its IAddress is compared with the scrollers
    // gadtools made and, for one of a program that ended, what it holds now.
    if (idcmp_class != ndk::IDCMP_GADGETUP && idcmp_class != ndk::IDCMP_GADGETDOWN &&
        idcmp_class != ndk::IDCMP_MOUSEMOVE) {
        return false;
    }
    for (const HookedList& h : hooked_lists_) {
        if (h.scroller == address) {
            return (b.r16(address + ndk::gg_GadgetType) & ndk::GTYP_GADTOOLS) != 0 &&
                   b.r16(address + gt_Kind) == kListScrollerKind &&
                   b.r32(address + gt_Owner) == h.list;
        }
    }
    return false;
}

// Draws the rows queue_list noted for the windows whose messages go to
// port. The program calls, so its hooks may run; rows noted meanwhile wait
// for the next pass.
void GadTools::draw_pending_lists(Bus& b, u32 port) {
    struct Due {
        u32 window;
        u32 list;
    };
    std::vector<Due> due;
    for (HookedList& h : hooked_lists_) {
        if (h.window == 0) {
            continue;
        }
        if (!intuition_->window_open(h.window)) {
            h.window = 0;
        } else if (b.r32(h.window + ndk::wd_UserPort) == port) {
            due.push_back(Due{h.window, h.list});
            h.window = 0;
        }
    }
    for (const Due& d : due) {
        if (machine_->cpu.exit != m68k::ExitReason::None || !b.ok()) {
            return;
        }
        if (hooked_list(d.list) == nullptr || !intuition_->window_open(d.window)) {
            continue;
        }
        // One taken out of the window meanwhile is not drawn.
        u32 gadget = b.r32(d.window + ndk::wd_FirstGadget);
        for (ListLoop loop; gadget != 0 && gadget != d.list && b.ok() && !loop.met(gadget);) {
            gadget = b.r32(gadget + gg_NextGadget);
        }
        if (gadget != d.list || !b.ok()) {
            continue;
        }
        const u32 rp = b.r32(d.window + ndk::wd_RPort);
        RastPortState keep(b, rp);
        draw_list_rows(b, d.window, rp, d.list);
        if (!intuition_->window_open(d.window)) {
            keep.forget();
        }
    }
}

// An arrow of a list view or scroller, in the look of the sliders' knobs on a
// screen of the modern look and the system image's on a classic one, in the
// default pens; an arrow too large for that takes the system image's too.
void GadTools::draw_arrow(Bus& b, u32 rp, i32 left, i32 top, i32 width, i32 height,
                          chrome::Arrow arrow, bool pressed) {
    Graphics& gfx = *graphics_;
    chrome::DrawInfoPens drawinfo;
    sysimage::read_pens(b, 0, drawinfo.pen);
    const chrome::Skin skin = gadget_skin(rp);
    if (static_cast<u32>(width) * static_cast<u32>(height) > kMaxArrowPixels) {
        const u32 image = arrow == chrome::Arrow::Up     ? ndk::UPIMAGE
                          : arrow == chrome::Arrow::Down ? ndk::DOWNIMAGE
                          : arrow == chrome::Arrow::Left ? ndk::LEFTIMAGE
                                                         : ndk::RIGHTIMAGE;
        sysimage::draw(gfx, b, rp, image,
                       Rect{left, top, left + width - 1, top + height - 1},
                       pressed ? ndk::IDS_SELECTED : ndk::IDS_NORMAL, drawinfo.pen, skin);
        return;
    }
    const u32 bitmap = b.r32(rp + ndk::rp_BitMap);
    const u32 depth = bitmap != 0 ? b.r8(bitmap + ndk::bm_Depth) : 0;
    u8 pens[kMaxArrowPixels];
    chrome::paint_arrow_button(pens, width, height, arrow, pressed, skin, depth, drawinfo);
    // Row by row, each run of one pen a line.
    for (i32 y = 0; y < height; ++y) {
        for (i32 x = 0; x < width;) {
            const u8 pen = pens[y * width + x];
            i32 end = x;
            while (end + 1 < width && pens[y * width + end + 1] == pen) {
                ++end;
            }
            gfx.set_pens(rp, pen, 0, ndk::JAM1);
            gfx.rect_fill(rp, left + x, top + y, left + end, top + y);
            x = end + 1;
        }
    }
}

// A list view drawn again after its labels, top or selection changed: its
// rows, its scroller and its arrows.
void GadTools::draw_list_view(Bus& b, u32 window, u32 gadget, bool in_program) {
    if (window == 0) {
        return;
    }
    const bool hooked = hooked_list(gadget) != nullptr;
    draw_gadget(window, b.r32(window + ndk::wd_RPort), gadget, in_program);
    // The program's hook may have closed the window or freed the list view.
    if (hooked && (hooked_list(gadget) == nullptr || intuition_ == nullptr ||
                   !intuition_->window_open(window))) {
        return;
    }
    const u32 scroller = b.r32(gadget + gt_Scroller);
    if (scroller != 0 && intuition_ != nullptr && b.ok()) {
        intuition_->refresh_glist(scroller, window, 3);
    }
}

void GadTools::draw_cycle(Bus& b, u32 rp, u32 gadget, i32 left, i32 top, i32 right,
                          i32 bottom, i32 baseline, bool selected, u32 font, bool disabled) {
    Graphics& gfx = *graphics_;
    const chrome::Skin skin = gadget_skin(rp);
    const chrome::Look look{chrome::rastport_depth(b, rp)};
    const bool themed = skin == chrome::Skin::OS4 || skin == chrome::Skin::Elementary;
    const u8 ink = themed ? look(disabled ? chrome::kMenuGhostPen : chrome::kFrameDark)
                          : static_cast<u8>(selected ? kFillTextPen : kTextPen);
    const i32 gx = left + 4;
    const i32 gy = top + (bottom - top + 1 - kCycleGlyphHeight) / 2;
    gfx.set_pens(rp, ink, 0, ndk::JAM1);
    for (i32 row = 0; row < kCycleGlyphHeight; ++row) {
        for (i32 col = 0; col < kCycleGlyphWidth; ++col) {
            if (kCycleGlyph[row][col] == 'X') {
                gfx.rect_fill(rp, gx + col, gy + row, gx + col, gy + row);
            }
        }
    }
    // The separator, a groove between the glyph and the choice.
    const i32 sx = left + kCycleKnob - 2;
    if (themed) {
        gfx.set_pens(rp, look(chrome::kTrack), 0, ndk::JAM1);
        if (skin == chrome::Skin::OS4) {
            gfx.rect_fill(rp, sx, top + 2, sx, bottom - 2);
            gfx.set_pens(rp, look(chrome::kFrameLight), 0, ndk::JAM1);
            gfx.rect_fill(rp, sx + 1, top + 2, sx + 1, bottom - 2);
        } else {
            gfx.rect_fill(rp, sx, top + 3, sx, bottom - 3);
        }
    } else {
        gfx.set_pens(rp, kShadowPen, 0, ndk::JAM1);
        gfx.rect_fill(rp, sx, top + 2, sx, bottom - 2);
        gfx.set_pens(rp, kShinePen, 0, ndk::JAM1);
        gfx.rect_fill(rp, sx + 1, top + 2, sx + 1, bottom - 2);
    }
    const u32 labels = b.r32(gadget + gt_Text);
    const u32 count = b.r16(gadget + gt_Count);
    const u32 active = b.r32(gadget + gt_Number);
    if (labels == 0 || active >= count) {
        return;
    }
    char text[128];
    const u32 length = read_label(b, b.r32(labels + active * 4), 0, text, sizeof text);
    const i32 x0 = left + kCycleKnob;
    const u8* chars = reinterpret_cast<const u8*>(text);
    const u32 shown = gfx.text_fit(font, chars, length, right - 3 - x0);
    if (shown == 0) {
        return;
    }
    const i32 span = static_cast<i32>(gfx.text_width(font, chars, shown));
    gfx.set_pens(rp, ink, 0, ndk::JAM1);
    gfx.move(rp, x0 + (right - 3 - x0 - span) / 2, baseline);
    gfx.plain_text_in(rp, font, chars, shown);
}

void GadTools::draw_palette(Bus& b, u32 rp, u32 gadget, i32 left, i32 top, i32 right,
                            i32 bottom) {
    Graphics& gfx = *graphics_;
    const PaletteGrid g = palette_grid(b, gadget, left, top, right, bottom);
    const u32 color = b.r32(gadget + gt_Number);
    for (i32 i = 0; i < g.colors; ++i) {
        const i32 cx = g.x + (i % g.columns) * g.cell_w;
        const i32 cy = g.y + (i / g.columns) * g.cell_h;
        const i32 x1 = cx + g.cell_w - 1;
        const i32 y1 = cy + g.cell_h - 1;
        const u32 pen = palette_pen(b, gadget, i);
        if (g.cell_w <= 6 || g.cell_h <= 4) {
            gfx.set_pens(rp, pen, 0, ndk::JAM1);
            gfx.rect_fill(rp, cx, cy, x1, y1);
            continue;
        }
        if (pen == color) {
            // The chosen colour is sunk in.
            gfx.set_pens(rp, kShadowPen, 0, ndk::JAM1);
            gfx.rect_fill(rp, cx, cy, x1, cy);
            gfx.rect_fill(rp, cx, cy, cx + 1, y1);
            gfx.set_pens(rp, kShinePen, 0, ndk::JAM1);
            gfx.rect_fill(rp, x1, cy, x1, y1);
            gfx.rect_fill(rp, cx + 1, y1, x1, y1);
        }
        gfx.set_pens(rp, pen, 0, ndk::JAM1);
        gfx.rect_fill(rp, cx + 2, cy + 1, x1 - 1, y1 - 1);
    }
}

// A set of radio buttons: each button as sysiclass's MXIMAGE in the default
// pens, the chosen one holding its dot, with its label to its left or, with
// PLACETEXT_RIGHT, to its right; the title, when it has one, beside them all.
void GadTools::draw_mx(Bus& b, u32 rp, u32 gadget, i32 left, i32 top, i32 width, u32 font,
                       chrome::Skin skin) {
    Graphics& gfx = *graphics_;
    u16 pens[sysimage::kPenCount];
    sysimage::read_pens(b, 0, pens);
    const Graphics::FontMetrics cell = gfx.font_metrics(font);
    const u32 count = b.r16(gadget + gt_Count);
    const u32 active = b.r32(gadget + gt_Number);
    const u32 labels = b.r32(gadget + gt_Text);
    const i32 pitch = static_cast<i16>(b.r16(gadget + gt_RowHeight));
    const i32 height = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
    const u8 underscore = static_cast<u8>(b.r8(gadget + gt_Underscore));
    const u32 place = (b.r16(gadget + gt_Place) & PLACETEXT_RIGHT) != 0 ? PLACETEXT_RIGHT
                                                                         : PLACETEXT_LEFT;
    if (count == 0 || !b.ok()) {
        return;
    }
    const i32 button_height = height - static_cast<i32>(count - 1) * pitch;
    char label[128];
    for (u32 i = 0; i < count && b.ok(); ++i) {
        const i32 y = top + static_cast<i32>(i) * pitch;
        const Rect box{left, y, left + width - 1, y + button_height - 1};
        sysimage::draw(gfx, b, rp, ndk::MXIMAGE, box,
                       i == active ? ndk::IDS_SELECTED : ndk::IDS_NORMAL, pens, skin);
        const u32 chars = read_label(b, b.r32(labels + i * 4), underscore, label, sizeof label);
        if (chars == 0) {
            continue;
        }
        const u8* text = reinterpret_cast<const u8*>(label);
        const i32 span = static_cast<i32>(gfx.text_width(font, text, chars));
        const i32 baseline = y + (button_height - cell.y_size) / 2 + cell.baseline;
        const TextOrigin at = text_origin(place, span, box, width, baseline, cell);
        gfx.set_pens(rp, kTextPen, 0, ndk::JAM1);
        gfx.move(rp, at.x, at.y);
        gfx.plain_text_in(rp, font, text, chars);
    }
    const u32 title_place = b.r16(gadget + gt_LevelPlace);
    const u32 title_chars =
        read_label(b, b.r32(gadget + gt_Label), underscore, label, sizeof label);
    if (title_place == 0 || title_chars == 0) {
        return;
    }
    const u8* title = reinterpret_cast<const u8*>(label);
    const i32 span = static_cast<i32>(gfx.text_width(font, title, title_chars));
    const Rect whole{left, top, left + width - 1, top + height - 1};
    const i32 baseline = top + (button_height - cell.y_size) / 2 + cell.baseline;
    const TextOrigin at = text_origin(title_place, span, whole, width, baseline, cell);
    gfx.set_pens(rp, kTextPen, 0, ndk::JAM1);
    gfx.move(rp, at.x, at.y);
    gfx.plain_text_in(rp, font, title, title_chars);
}

bool GadTools::press(u32 window, u32 gadget, i32, i32 y, u16& code) {
    if (machine_ == nullptr || gadget == 0) {
        return true;
    }
    Bus b(*machine_);
    if (b.r16(gadget + gt_Kind) != MX_KIND) {
        return b.ok();
    }
    // The button of the row under the pointer, the last for a click below
    // the last button's top.
    const u32 count = b.r16(gadget + gt_Count);
    const i32 pitch = static_cast<i16>(b.r16(gadget + gt_RowHeight));
    if (count == 0 || pitch <= 0 || !b.ok()) {
        return false;
    }
    const i32 row = y < 0 ? 0 : y / pitch;
    const u32 chosen = static_cast<u32>(row) < count ? static_cast<u32>(row) : count - 1;
    b.w32(gadget + gt_Number, chosen);
    code = static_cast<u16>(chosen);
    if (window != 0) {
        render(window, b.r32(window + ndk::wd_RPort), gadget);
    }
    return b.ok();
}

// A checkbox: a raised box filled with the background, and a check mark
// in the text pen when selected.
void GadTools::draw_checkbox(u32 rp, i32 left, i32 top, i32 right, i32 bottom,
                             bool selected, chrome::Skin skin) {
    // The checkbox looks as sysiclass's CHECKIMAGE, in the default pens.
    Bus b(*machine_);
    u16 pens[sysimage::kPenCount];
    sysimage::read_pens(b, 0, pens);
    sysimage::draw(*graphics_, b, rp, ndk::CHECKIMAGE, Rect{left, top, right, bottom},
                   selected ? ndk::IDS_SELECTED : ndk::IDS_NORMAL, pens, skin);
}

// A scroller Intuition moved: its top from the knob's place, which its
// messages carry.
u16 GadTools::prop_code(u32 gadget) {
    if (machine_ == nullptr || gadget == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 kind = b.r16(gadget + gt_Kind);
    if (kind != SCROLLER_KIND && kind != SLIDER_KIND && kind != kListScrollerKind) {
        return 0;
    }
    const u32 pi = gadget + gt_PropInfo;
    const bool across = b.r16(gadget + gt_Freedom) == LORIENT_HORIZ;
    u64 old_top = 0;
    u64 total = 0;
    u64 visible = 0;
    GadToolsNatives::scroller_span(b, gadget, old_top, total, visible);
    const u64 pot = across ? b.r16(pi + ndk::pi_HorizPot) : b.r16(pi + ndk::pi_VertPot);
    const u64 range = total > visible ? total - visible : 0;
    const u32 top = static_cast<u32>((pot * range + ndk::MAXPOT / 2) / ndk::MAXPOT);
    if (kind == SLIDER_KIND) {
        // A slider's messages carry its level.
        const i32 level = static_cast<i16>(b.r16(gadget + gt_Min)) + static_cast<i32>(top);
        b.w32(gadget + gt_Number, static_cast<u32>(level));
        return static_cast<u16>(level);
    }
    b.w32(gadget + gt_Number, top);
    return static_cast<u16>(top);
}

// A prop gadget of the window Intuition moved: the code its message
// carries. False for a list view's scroller, which moves the list's rows
// and whose messages no program is to see.
bool GadTools::prop_moved(u32 window, u32 gadget, u16& code) {
    code = prop_code(gadget);
    if (machine_ == nullptr || gadget == 0) {
        return true;
    }
    Bus b(*machine_);
    const u32 kind = b.r16(gadget + gt_Kind);
    if (kind == SLIDER_KIND && window != 0) {
        if (b.r32(gadget + gt_LevelFunc) == 0) {
            draw_slider_level(b, b.r32(window + ndk::wd_RPort), gadget);
        } else {
            PendingLevel* queued = nullptr;
            for (PendingLevel& p : pending_levels_) {
                if (p.gadget == gadget) {
                    queued = &p;
                    break;
                }
            }
            if (queued != nullptr) {
                queued->window = window;
            } else if (pending_levels_.size() < kPendingLevels) {
                pending_levels_.push_back(PendingLevel{window, gadget});
            }
        }
    }
    if (kind != kListScrollerKind) {
        return true;
    }
    const u32 list = b.r32(gadget + gt_Owner);
    if (list != 0 && b.r32(list + gt_Total) != code && b.ok()) {
        b.w32(list + gt_Total, code);
        if (window != 0) {
            render(window, b.r32(window + ndk::wd_RPort), list);
        }
    }
    return false;
}

// A click let go over the gadget at x, y of its box: a cycle gadget moves
// on to its next choice, a palette takes the colour under the pointer, a
// checkbox turns over, a list view takes the row under the pointer and one
// of its arrows moves it a row. The code its IDCMP_GADGETUP carries; false
// when the click is to send none, as one on a list view's arrow or below
// its last label.
// Moves a scroller's top, or a slider's level, by steps within its range and
// draws it there. Whether it moved, with the code its messages carry.
bool GadTools::scroll_by(Bus& b, u32 window, u32 gadget, i32 steps, u16& code) {
    u64 top = 0;
    u64 total = 0;
    u64 visible = 0;
    GadToolsNatives::scroller_span(b, gadget, top, total, visible);
    const i64 range = total > visible ? static_cast<i64>(total - visible) : 0;
    i64 moved = static_cast<i64>(top) + steps;
    moved = moved < 0 ? 0 : moved > range ? range : moved;
    const bool slider = b.r16(gadget + gt_Kind) == SLIDER_KIND;
    const i32 min = slider ? static_cast<i16>(b.r16(gadget + gt_Min)) : 0;
    code = static_cast<u16>(min + static_cast<i32>(moved));
    if (!b.ok() || static_cast<u64>(moved) == top) {
        return false;
    }
    b.w32(gadget + gt_Number, static_cast<u32>(min + static_cast<i32>(moved)));
    GadToolsNatives::sync_scroller(b, gadget);
    if (window != 0 && intuition_ != nullptr) {
        intuition_->refresh_glist(gadget, window, 1);
    }
    return b.ok();
}

// Moves the list of a list view's arrow a row. Past the last row the list
// stays where its labels end.
void GadTools::step_list(Bus& b, u32 window, u32 arrow) {
    const bool down = b.r16(arrow + gt_Kind) == kListDownKind;
    const u32 list = b.r32(arrow + gt_Owner);
    const u32 top = list != 0 ? b.r32(list + gt_Total) : 0;
    if (list == 0 || !b.ok() || (!down && top == 0)) {
        return;
    }
    b.w32(list + gt_Total, down ? top + 1 : top - 1);
    GadToolsNatives::sync_list(b, list);
    if (b.r32(list + gt_Total) != top) {
        draw_list_view(b, window, list, false);
    }
}

bool GadTools::arrow(u32 window, u32 gadget, bool step, ArrowReport& report) {
    if (machine_ == nullptr || gadget == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 kind = b.r16(gadget + gt_Kind);
    if (kind == kListUpKind || kind == kListDownKind) {
        if (step) {
            step_list(b, window, gadget);
        }
        return b.ok();
    }
    const u32 scroller = b.r32(gadget + gt_Owner);
    if ((kind != kScrollLessKind && kind != kScrollMoreKind) || scroller == 0 || !b.ok()) {
        return false;
    }
    const i32 steps = !step ? 0 : kind == kScrollMoreKind ? 1 : -1;
    const u32 options = b.r16(scroller + gt_Options);
    report.gadget = scroller;
    report.moved = scroll_by(b, window, scroller, steps, report.code);
    report.immediate = (options & kOptImmediate) != 0;
    report.verify = (options & kOptRelVerify) != 0;
    return b.ok();
}

bool GadTools::wheel(u32 window, u32 gadget, i32 steps, u16& code, bool& report) {
    report = false;
    if (machine_ == nullptr || gadget == 0 || steps == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 kind = b.r16(gadget + gt_Kind);
    if (kind == SLIDER_KIND || kind == SCROLLER_KIND) {
        if (scroll_by(b, window, gadget, kind == SLIDER_KIND ? steps : -steps, code)) {
            prop_moved(window, gadget, code);
            report = b.ok();
        }
        return b.ok();
    }
    const u32 list = kind == LISTVIEW_KIND ? gadget
                     : kind == kListScrollerKind || kind == kListUpKind || kind == kListDownKind
                         ? b.r32(gadget + gt_Owner)
                         : 0;
    if (list == 0 || !b.ok()) {
        return false;
    }
    const u32 top = b.r32(list + gt_Total);
    const i64 moved = static_cast<i64>(top) - steps;
    // Past the last row sync_list puts the list back where its labels end.
    b.w32(list + gt_Total, moved < 0 ? 0u : moved > 0xFFFF ? 0xFFFFu : static_cast<u32>(moved));
    GadToolsNatives::sync_list(b, list);
    if (b.r32(list + gt_Total) != top) {
        draw_list_view(b, window, list, false);
    }
    return b.ok();
}

bool GadTools::release(u32 window, u32 gadget, i32 x, i32 y, u16& code) {
    if (machine_ == nullptr || gadget == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 kind = b.r16(gadget + gt_Kind);
    if (kind == CHECKBOX_KIND) {
        const u32 flags = b.r16(gadget + gg_Flags);
        const bool selected = (flags & ndk::GFLG_SELECTED) == 0;
        b.w16(gadget + gg_Flags,
              selected ? flags | ndk::GFLG_SELECTED : flags & ~ndk::GFLG_SELECTED);
        code = selected ? 1 : 0;
        if (window != 0) {
            render(window, b.r32(window + ndk::wd_RPort), gadget);
        }
        return b.ok();
    }
    if (kind == CYCLE_KIND) {
        const u32 count = b.r16(gadget + gt_Count);
        const u32 active = b.r32(gadget + gt_Number);
        const u32 next = count != 0 ? (active + 1) % count : 0;
        b.w32(gadget + gt_Number, next);
        code = static_cast<u16>(next);
        return b.ok();
    }
    if (kind == PALETTE_KIND) {
        const i32 width = static_cast<i16>(b.r16(gadget + ndk::gg_Width));
        const i32 height = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
        const PaletteGrid g = palette_grid(b, gadget, 0, 0, width - 1, height - 1);
        u32 color = b.r32(gadget + gt_Number);
        if (g.colors > 0 && x >= g.x && y >= g.y) {
            const i32 col = (x - g.x) / g.cell_w;
            const i32 row = (y - g.y) / g.cell_h;
            const i32 index = row * g.columns + col;
            if (col < g.columns && index < g.colors) {
                color = palette_pen(b, gadget, index);
            }
        }
        b.w32(gadget + gt_Number, color);
        code = static_cast<u16>(color);
        return b.ok();
    }
    if (kind == LISTVIEW_KIND) {
        // The row under the pointer, counted from the list's top.
        const i32 row_h = static_cast<i32>(b.r16(gadget + gt_RowHeight));
        const i32 row = row_h > 0 && y >= kListViewFrame ? (y - kListViewFrame) / row_h : -1;
        const u32 count = list_count(b, b.r32(gadget + gt_Text));
        const u32 ordinal = b.r32(gadget + gt_Total) + static_cast<u32>(row < 0 ? 0 : row);
        if (row < 0 || static_cast<u32>(row) >= b.r16(gadget + gt_Visible) || ordinal >= count) {
            return false;
        }
        b.w32(gadget + gt_Number, ordinal);
        code = static_cast<u16>(ordinal);
        GadToolsNatives::show_selected(*this, b, window, gadget);
        if (window != 0) {
            render(window, b.r32(window + ndk::wd_RPort), gadget);
        }
        return b.ok();
    }
    if (kind == kListUpKind || kind == kListDownKind) {
        step_list(b, window, gadget);
        return false;
    }
    return true;
}

// What GTSL_DispFunc makes of a level: the function is called as C code is,
// with the gadget and then the level on the stack, and answers in D0. The
// level itself shows when there is no function or the call does not return.
void GadTools::draw_pending_levels(Bus& b, u32 port) {
    // Levels queued while one draws wait for the next pass.
    usize end = pending_levels_.size();
    for (usize i = 0; i < end;) {
        const PendingLevel& p = pending_levels_[i];
        if (b.r32(p.window + ndk::wd_UserPort) != port) {
            ++i;
            continue;
        }
        const PendingLevel level = p;
        pending_levels_.erase(pending_levels_.begin() + i);
        --end;
        draw_slider_level(b, b.r32(level.window + ndk::wd_RPort), level.gadget);
    }
}

i32 GadTools::displayed_level(Bus& b, u32 gadget, i32 level) {
    const u32 func = b.r32(gadget + gt_LevelFunc);
    if (func == 0 || !b.ok() || !exec_->enter_nested_run()) {
        return level;
    }
    m68k::CpuState& cpu = machine_->cpu;
    u32 d[8];
    u32 a[8];
    for (u32 i = 0; i < 8; ++i) {
        d[i] = cpu.d[i];
        a[i] = cpu.a[i];
    }
    const u32 args = a[7] - 8;
    b.w32(args, gadget);
    b.w32(args + 4, static_cast<u32>(level));
    m68k::ExitReason why = m68k::ExitReason::BusError;
    if (b.ok()) {
        cpu.a[7] = args;
        const GuestRun guest(*exec_);
        why = machine_->jit->call_guest(func, kLevelFuncBlocks);
    }
    exec_->leave_nested_run();
    if (why != m68k::ExitReason::Returned) {
        return level;
    }
    const i32 shown = static_cast<i32>(cpu.d[0]);
    for (u32 i = 0; i < 8; ++i) {
        cpu.d[i] = d[i];
        cpu.a[i] = a[i];
    }
    return shown;
}

// A slider's level as text, formatted with GTSL_LevelFormat. The format
// takes the level as a word for %d and %u and as a long for %ld and %lu.
u32 GadTools::level_text(Bus& b, u32 gadget, i32 level, char* out, u32 capacity) {
    struct Sink {
        char* out;
        u32 capacity;
        u32 length = 0;

        bool put(u32 c) {
            if (length >= capacity) {
                return false;
            }
            out[length++] = static_cast<char>(c);
            return true;
        }
    } sink{out, capacity};
    const u32 format = b.r32(gadget + gt_LevelFormat);
    const u32 argument = static_cast<u32>(displayed_level(b, gadget, level));
    const u32 stream = gadget + gt_LevelArg;
    if (format_takes_word(b, format)) {
        b.w16(stream, argument);
    } else {
        b.w32(stream, argument);
    }
    u32 data = stream;
    exec_->format_text(b, format, data, FormatSink(sink));
    return sink.length;
}

// A slider's level, when GTSL_LevelFormat was given, in a field of
// GTSL_MaxLevelLen characters beside its box. The field is cleared first,
// except for PLACETEXT_IN, whose field is the box itself, which Intuition
// has drawn again by the time the level is.
namespace {

// text, a whole number of length digits, as a number of M (1048576) or K
// (1024) when it is a whole number of them: "16777216" becomes "16M".
// The new length, or 0 when it has no shorter form.
u32 shorter_level(char* text, u32 length, u32 capacity) {
    u64 value = 0;
    for (u32 i = 0; i < length; ++i) {
        if (text[i] < '0' || text[i] > '9' || value > 0xFFFFFFFFu) {
            return 0;
        }
        value = value * 10 + static_cast<u32>(text[i] - '0');
    }
    for (const auto& [unit, suffix] : {std::pair<u64, char>{1u << 20, 'M'},
                                       std::pair<u64, char>{1u << 10, 'K'}}) {
        if (length == 0 || value < unit || value % unit != 0) {
            continue;
        }
        char digits[24];
        u32 n = 0;
        for (u64 v = value / unit; v != 0 || n == 0; v /= 10) {
            digits[n++] = static_cast<char>('0' + v % 10);
        }
        if (n + 2 > capacity) {
            return 0;
        }
        for (u32 i = 0; i < n; ++i) {
            text[i] = digits[n - 1 - i];
        }
        text[n] = suffix;
        text[n + 1] = '\0';
        return n + 1;
    }
    return 0;
}

}

void GadTools::draw_slider_level(Bus& b, u32 rp, u32 gadget) {
    if (rp == 0 || machine_ == nullptr || graphics_ == nullptr ||
        b.r32(gadget + gt_LevelFormat) == 0 || !b.ok()) {
        return;
    }
    const i32 left = static_cast<i16>(b.r16(gadget + ndk::gg_LeftEdge));
    const i32 top = static_cast<i16>(b.r16(gadget + ndk::gg_TopEdge));
    const i32 width = static_cast<i16>(b.r16(gadget + ndk::gg_Width));
    const i32 height = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
    const u32 place = b.r16(gadget + gt_LevelPlace);
    const u32 font = b.r32(gadget + gt_Font);
    Graphics& gfx = *graphics_;
    const Graphics::FontMetrics cell = gfx.font_metrics(font);
    u64 offset = 0;
    u64 total = 0;
    u64 visible = 0;
    GadToolsNatives::scroller_span(b, gadget, offset, total, visible);
    const i32 level = static_cast<i16>(b.r16(gadget + gt_Min)) + static_cast<i32>(offset);
    char text[kMaxLevelText];
    const u32 length = level_text(b, gadget, level, text, sizeof text);
    // GTSL_MaxLevelLen bounds the string; the text itself is what is drawn,
    // flush against the slider for LEFT, with the background pen behind
    // it so a fixed-width format such as "%3lu" covers the last level.
    const u8* chars = reinterpret_cast<const u8*>(text);
    const i32 limit = static_cast<i32>(b.r16(gadget + gt_LevelLen)) * cell.x_size;
    u32 shown = gfx.text_fit(font, chars, length, limit);
    i32 span = gfx.text_width(font, chars, shown);
    const i32 baseline = top + (height - cell.y_size) / 2 + cell.baseline;
    const Rect box{left, top, left + width - 1, top + height - 1};
    TextOrigin at = text_origin(place, span, box, width, baseline, cell);
    // To the left, the level's field ends where its text does and is as
    // wide as GTSL_MaxLevelLen allows, short of the label's text.
    const bool left_of = (place & 0x1F) == PLACETEXT_LEFT;
    const i32 field_right = at.x + span;
    i32 field_left = field_right - limit;
    // A label to the left leaves the level the room after its text, spaces
    // and all: a level wider than that, as millions of colours where a
    // program planned for 256, is shown in K or M so the label stays clear.
    const u32 label_place = b.r16(gadget + gt_Place);
    if ((place & 0x1F) == PLACETEXT_LEFT && (label_place & 0x1F) == PLACETEXT_LEFT) {
        char label[128];
        u32 label_chars = read_label(b, b.r32(gadget + gt_Label),
                                     static_cast<u8>(b.r8(gadget + gt_Underscore)), label,
                                     sizeof label);
        const u8* label_text = reinterpret_cast<const u8*>(label);
        const i32 label_span = gfx.text_width(font, label_text, label_chars);
        const i32 label_x =
            text_origin(label_place, label_span, box, width, baseline, cell).x;
        while (label_chars > 0 && label[label_chars - 1] == ' ') {
            --label_chars;
        }
        const i32 text_end = label_x + gfx.text_width(font, label_text, label_chars);
        const i32 room = field_right - text_end - cell.x_size;
        if (label_chars > 0 && field_left < text_end) {
            field_left = text_end;
        }
        if (label_chars > 0 && span > room) {
            const u32 shorter = shorter_level(text, shown, sizeof text);
            if (shorter != 0) {
                shown = shorter;
                span = gfx.text_width(font, chars, shown);
                at = text_origin(place, span, box, width, baseline, cell);
            }
        }
    }
    if (!b.ok() || shown == 0) {
        return;
    }
    const RastPortState keep(b, rp);
    // What a wider level left of the text goes first.
    if (left_of && field_left < at.x) {
        const i32 cell_top = baseline - cell.baseline;
        gfx.set_pens(rp, kBackgroundPen, 0, ndk::JAM1);
        gfx.rect_fill(rp, field_left, cell_top, at.x - 1, cell_top + cell.y_size - 1);
    }
    const bool inside = (place & PLACETEXT_IN) != 0;
    gfx.set_pens(rp, kTextPen, kBackgroundPen, inside ? ndk::JAM1 : ndk::JAM2);
    gfx.move(rp, at.x, at.y);
    gfx.plain_text_in(rp, font, chars, shown);
}

bool GadTools::draw_gadget(u32 window, u32 rp, u32 gadget, bool in_program) {
    if (machine_ == nullptr || graphics_ == nullptr || rp == 0 || gadget == 0) {
        return true;
    }
    Bus b(*machine_);
    const i32 left = static_cast<i16>(b.r16(gadget + ndk::gg_LeftEdge));
    const i32 top = static_cast<i16>(b.r16(gadget + ndk::gg_TopEdge));
    const i32 width = static_cast<i16>(b.r16(gadget + ndk::gg_Width));
    const i32 height = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
    const u32 flags = b.r16(gadget + gg_Flags);
    const u32 kind = b.r16(gadget + gt_Kind);
    if (kind == GENERIC_KIND) {
        return false;
    }
    const u32 place = b.r16(gadget + gt_Place);
    const u32 options = b.r16(gadget + gt_Options);
    const u8 underscore = static_cast<u8>(b.r8(gadget + gt_Underscore));
    if (!b.ok() || width <= 0 || height <= 0) {
        return true;
    }
    RastPortState keep(b, rp);
    Graphics& gfx = *graphics_;
    const i32 right = left + width - 1;
    const i32 bottom = top + height - 1;
    const chrome::Skin skin = gadget_skin(rp);
    if (kind == MX_KIND) {
        draw_mx(b, rp, gadget, left, top, width, b.r32(gadget + gt_Font), skin);
        ghost(rp, flags, left, top, right, bottom);
        return true;
    }
    if (kind == kListUpKind || kind == kListDownKind || kind == kScrollLessKind ||
        kind == kScrollMoreKind) {
        const bool more = kind == kListDownKind || kind == kScrollMoreKind;
        const bool across = (kind == kScrollLessKind || kind == kScrollMoreKind) &&
                            b.r16(gadget + gt_Freedom) == LORIENT_HORIZ;
        const chrome::Arrow arrow = across ? (more ? chrome::Arrow::Right : chrome::Arrow::Left)
                                           : (more ? chrome::Arrow::Down : chrome::Arrow::Up);
        draw_arrow(b, rp, left, top, width, height, arrow, (flags & ndk::GFLG_SELECTED) != 0);
        ghost(rp, flags, left, top, right, bottom);
        return true;
    }
    // A list view held down looks as it did: it has rows to pick, and is
    // no button.
    const bool selected = (flags & ndk::GFLG_SELECTED) != 0 && kind != LISTVIEW_KIND;
    const bool disabled = (flags & ndk::GFLG_DISABLED) != 0;
    const bool framed = kind == BUTTON_KIND || (options & kOptBorder) != 0 ||
                        (kind != TEXT_KIND && kind != NUMBER_KIND);
    // A list view to pick from is raised, one only to read recessed.
    const bool recessed = kind == TEXT_KIND || kind == NUMBER_KIND ||
                          kind == STRING_KIND || kind == INTEGER_KIND ||
                          kind == SCROLLER_KIND || kind == SLIDER_KIND ||
                          (kind == LISTVIEW_KIND && (options & kOptReadOnly) != 0) || selected;
    // The inside first, then the frame around it. Intuition draws a
    // scroller's or slider's box and knob, over which this would paint.
    const bool prop = kind == SCROLLER_KIND || kind == SLIDER_KIND || kind == kListScrollerKind;
    const u32 depth = chrome::rastport_depth(b, rp);
    const chrome::Look look{depth};
    const bool elementary = skin == chrome::Skin::Elementary;
    const bool themed = skin == chrome::Skin::OS4 || elementary;
    chrome::AmigaSurface surface_state{gfx, rp};
    const chrome::Surface surface = chrome::amiga_surface(surface_state, depth);
    const Rect box{left, top, right, bottom};
    // Rows a hook draws are not cleared first: they stay until it does.
    const bool hooked = kind == LISTVIEW_KIND && window != 0 && intuition_ != nullptr &&
                        b.r32(gadget + gt_CallBack) != 0;
    if (hooked) {
        draw_list_edge(rp, left, top, right, bottom);
    }
    gfx.set_pens(rp, themed ? 0 : (selected ? kFillPen : 0), 0, ndk::JAM1);
    if (prop) {
        if (intuition_ != nullptr && window != 0) {
            intuition_->refresh_glist(gadget, window, 1);
        }
    } else if (kind == CHECKBOX_KIND) {
        if (themed) {
            gfx.set_pens(rp, 0, 0, ndk::JAM1);
            gfx.rect_fill(rp, left, top, right, bottom);
        }
        draw_checkbox(rp, left, top, right, bottom, selected, skin);
    } else if (themed) {
        if (!hooked) {
            gfx.set_pens(rp, 0, 0, ndk::JAM1);
            gfx.rect_fill(rp, left, top, right, bottom);
        }
        if (kind == BUTTON_KIND || kind == CYCLE_KIND) {
            const bool pressed = selected && !disabled;
            if (elementary) {
                chrome::el_face(surface, look, box,
                                disabled ? chrome::ElState::Disabled
                                         : pressed ? chrome::ElState::Pressed
                                                   : chrome::ElState::Normal,
                                chrome::ElAa{false, 0});
            } else {
                chrome::os4_face(surface, look, box,
                                 pressed ? chrome::Os4State::Pressed
                                         : chrome::Os4State::Normal);
            }
        } else if (framed) {
            if (elementary) {
                chrome::el_field(surface, look, box);
            } else {
                chrome::os4_field(surface, look, box, false, 0);
            }
        }
    } else if (framed && width > 2 && height > 2) {
        if (!hooked) {
            gfx.rect_fill(rp, left + 1, top + 1, right - 1, bottom - 1);
        }
        gfx.set_pens(rp, recessed ? kShadowPen : kShinePen, 0, ndk::JAM1);
        gfx.move(rp, left, bottom);
        gfx.draw_line(rp, left, top);
        gfx.draw_line(rp, right, top);
        gfx.set_pens(rp, recessed ? kShinePen : kShadowPen, 0, ndk::JAM1);
        gfx.move(rp, right, top + 1);
        gfx.draw_line(rp, right, bottom);
        gfx.draw_line(rp, left + 1, bottom);
    } else {
        gfx.rect_fill(rp, left, top, right, bottom);
    }
    const u32 font = b.r32(gadget + gt_Font);
    const Graphics::FontMetrics cell = gfx.font_metrics(font);
    const i32 baseline = top + (height - cell.y_size) / 2 + cell.baseline;
    const i32 room = width - (framed ? 8 : 0);

    // What a display shows, cut to fit inside it.
    char text[256];
    u32 length = 0;
    // A string gadget shows its text from its display position on;
    // Intuition draws the cursor over it while it is being edited.
    if (kind == TEXT_KIND) {
        length = read_label(b, b.r32(gadget + gt_Text), 0, text, sizeof text);
    } else if (kind == STRING_KIND || kind == INTEGER_KIND) {
        const u32 si = gadget + gt_StringInfo;
        const u32 disp = b.r16(si + ndk::si_DispPos);
        const u32 count = b.r16(si + ndk::si_NumChars);
        const u32 buffer = b.r32(si + ndk::si_Buffer);
        for (u32 i = disp; buffer != 0 && i < count && length < sizeof text; ++i) {
            text[length++] = static_cast<char>(b.r8(buffer + i));
        }
    } else if (kind == NUMBER_KIND) {
        length = format_number(static_cast<i32>(b.r32(gadget + gt_Number)), text);
    } else if (kind == CYCLE_KIND) {
        draw_cycle(b, rp, gadget, left, top, right, bottom, baseline, selected, font, disabled);
    } else if (kind == PALETTE_KIND) {
        draw_palette(b, rp, gadget, left, top, right, bottom);
    } else if (hooked && !in_program) {
        queue_list(window, gadget);
    } else if (hooked) {
        draw_list_rows(b, window, rp, gadget);
        // The hook may have done away with either.
        if (!intuition_->window_open(window)) {
            keep.forget();
            return true;
        }
        if (hooked_list(gadget) == nullptr) {
            return true;
        }
    } else if (kind == LISTVIEW_KIND) {
        draw_list(b, rp, gadget, left, top, right, bottom, font, nullptr);
    }
    const u32 shown = gfx.text_fit(font, reinterpret_cast<const u8*>(text), length, room);
    if (shown != 0) {
        gfx.set_pens(rp, kTextPen, 0, ndk::JAM1);
        gfx.move(rp, left + (framed ? 4 : 0), baseline);
        gfx.plain_text_in(rp, font, reinterpret_cast<const u8*>(text), shown);
    }
    if (kind == SLIDER_KIND) {
        draw_slider_level(b, rp, gadget);
    }

    // A themed button shows that it is disabled in the ink of its text, and
    // a display is never disabled. The dots leave the frame of a slider or a
    // string gadget clear, and a little inside it.
    // Rows a hook draws have their dots already.
    const bool dotted = kind != TEXT_KIND && kind != NUMBER_KIND && !hooked &&
                        (!themed || (kind != BUTTON_KIND && kind != CYCLE_KIND));
    const bool typed = kind == STRING_KIND || kind == INTEGER_KIND;
    const i32 clear_x = typed ? 6 : prop ? 4 : 0;
    const i32 clear_y = typed ? 3 : prop ? 2 : 0;
    const Rect dots{left + clear_x, top + clear_y, right - clear_x, bottom - clear_y};

    // The label, inside a button or beside the gadget.
    char label[128];
    const u32 label_chars = read_label(b, b.r32(gadget + gt_Label), underscore, label,
                                       sizeof label);
    if (label_chars == 0) {
        if (dotted) {
            ghost(rp, flags, dots.x0, dots.y0, dots.x1, dots.y1);
        }
        return true;
    }
    const u8* label_text = reinterpret_cast<const u8*>(label);
    const i32 span = static_cast<i32>(gfx.text_width(font, label_text, label_chars));
    // A list view's label is placed by the whole of it, the scroller and
    // the gadget that shows its selected label included.
    i32 full_width = width;
    i32 full_bottom = bottom;
    if (kind == LISTVIEW_KIND) {
        const u32 show = b.r32(gadget + gt_Show);
        full_width += static_cast<i32>(b.r16(gadget + gt_ScrollWidth));
        full_bottom += show != 0 ? static_cast<i16>(b.r16(show + ndk::gg_Height)) : 0;
    }
    const Rect whole{left, top, left + full_width - 1, full_bottom};
    const TextOrigin at = text_origin(place, span, whole, width, baseline, cell);
    const bool inside = (place & PLACETEXT_IN) != 0;
    u8 ink = inside && selected ? kFillTextPen : kTextPen;
    if (themed && inside) {
        ink = look(disabled ? chrome::kMenuGhostPen : chrome::kFrameDark);
    }
    gfx.set_pens(rp, ink, 0, ndk::JAM1);
    gfx.move(rp, at.x, at.y);
    gfx.plain_text_in(rp, font, label_text, label_chars);
    if (dotted) {
        ghost(rp, flags, dots.x0, dots.y0, dots.x1, dots.y1);
    }
    return true;
}

// A disabled gadget is drawn over with a dot of the text pen at every fourth
// pixel of the window, two columns further on in every other row, as
// Intuition ghosts its gadgets. In a themed look the dots are of the grey
// that a disabled button's text has.
void GadTools::ghost(u32 rp, u32 flags, i32 left, i32 top, i32 right, i32 bottom) {
    if ((flags & ndk::GFLG_DISABLED) == 0) {
        return;
    }
    Graphics& gfx = *graphics_;
    const chrome::Skin skin = gadget_skin(rp);
    const bool themed = skin == chrome::Skin::OS4 || skin == chrome::Skin::Elementary;
    Bus b(*machine_);
    const chrome::Look look{chrome::rastport_depth(b, rp)};
    const u32 ink = themed ? look(chrome::kMenuGhostPen) : kTextPen;
    gfx.set_pens(rp, ink, 0, ndk::JAM1);
    for (i32 y = top; y <= bottom; ++y) {
        const i32 first = (y & 1) == 0 ? 1 : 3;
        for (i32 x = left + ((first - left) & 3); x <= right; x += 4) {
            gfx.rect_fill(rp, x, y, x, y);
        }
    }
}

}
