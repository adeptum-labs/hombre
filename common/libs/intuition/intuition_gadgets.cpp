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

#include "../graphics/lock_set.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

// The pens, draw mode and pen position of a RastPort, put back when it goes
// out of scope: what Intuition draws with the program's RastPort is not to
// change what the program draws with it next.
class RastPortKeeper {
public:
    RastPortKeeper(Bus& b, Graphics& graphics, u32 rp)
        : b_(b), graphics_(graphics), rp_(rp), fg_(b.r8(rp + ndk::rp_FgPen)),
          bg_(b.r8(rp + ndk::rp_BgPen)), mode_(b.r8(rp + ndk::rp_DrawMode)),
          x_(b.r16(rp + ndk::rp_cp_x)), y_(b.r16(rp + ndk::rp_cp_y)) {}

    ~RastPortKeeper() {
        graphics_.set_pens(rp_, fg_, bg_, mode_);
        b_.w16(rp_ + ndk::rp_cp_x, x_);
        b_.w16(rp_ + ndk::rp_cp_y, y_);
    }

    RastPortKeeper(const RastPortKeeper&) = delete;
    RastPortKeeper& operator=(const RastPortKeeper&) = delete;

private:
    Bus& b_;
    Graphics& graphics_;
    u32 rp_;
    u32 fg_;
    u32 bg_;
    u32 mode_;
    u32 x_;
    u32 y_;
};

}

void Intuition::draw_gadget_list(Bus& b, u32 window, u32 first, u32 max_count,
                                 bool border_only, bool laid_out_only) {
    if (window == 0 || first == 0 || max_count == 0 || !window_open(window)) {
        return;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::RefreshGadgets, window});
        return;
    }
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || !window_open(window)) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    WindowView w = gadget_view(b, window, first);
    if (srec == nullptr || !w.ok) {
        return;
    }
    w.rp = rec->rp;
    const Block block = gadget_request(b, window, first);
    const RequestClip clip(b, w.rp, block.box, block.clip, block.clip_region,
                           [&] { return window_open(window); });
    const chrome::DrawInfoPens pens = screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth));
    const RastPortKeeper keeper(b, *graphics_, w.rp);
    u32 gadget = first;
    ListLoop loop;
    for (u32 step = 0; step < max_count && gadget != 0 && !loop.met(gadget); ++step) {
        u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        // A custom-typed gadget that is no object is a plain gadget of the
        // old kind, drawn from its borders and text.
        if (gtype == ndk::GTYP_CUSTOMGADGET && boopsi_.custom_dispatcher(gadget) == 0) {
            gtype = ndk::GTYP_BOOLGADGET;
        }
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        constexpr u32 kBorders = ndk::GACT_RIGHTBORDER | ndk::GACT_LEFTBORDER |
                                 ndk::GACT_TOPBORDER | ndk::GACT_BOTTOMBORDER;
        // A gadget that lies in the borders counts as one of theirs, whether
        // or not it says so.
        const bool in_border = (b.r16(gadget + ndk::gg_Activation) & kBorders) != 0 ||
                               in_window_border(w, resolve_gadget_box(b, w, gadget));
        if (!b.ok()) {
            return;
        }
        constexpr u32 kRelative = ndk::GFLG_RELRIGHT | ndk::GFLG_RELBOTTOM |
                                  ndk::GFLG_RELWIDTH | ndk::GFLG_RELHEIGHT |
                                  ndk::GFLG_RELSPECIAL;
        const bool unplaced = laid_out_only && gtype == ndk::GTYP_CUSTOMGADGET &&
                              (b.r16(gadget + ndk::gg_Flags) & kRelative) != 0;
        if ((border_only && !in_border) || unplaced) {
            // Not in the borders, or not laid out for the window's size yet:
            // left as it is.
        } else if (gtype == ndk::GTYP_PROPGADGET) {
            draw_prop_gadget(*graphics_, b, w, gadget, pens);
            ghost_disabled(b, w, gadget, load_prop_geometry(b, w, gadget).box);
        } else if (gtype == ndk::GTYP_BOOLGADGET) {
            draw_bool_gadget(b, window, w.rp, gadget);
        } else if (gtype == ndk::GTYP_CUSTOMGADGET) {
            draw_custom_gadget(b, window, gadget);
        } else if (gtype == ndk::GTYP_STRGADGET) {
            const Rect box = resolve_gadget_box(b, w, gadget);
            if ((b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GADTOOLS) == 0 &&
                !empty_rect(box)) {
                draw_gadget_imagery(b, w.rp, gadget, b.r32(gadget + ndk::gg_GadgetRender), box);
            }
            draw_string_gadget(b, window, w.rp, gadget);
            ghost_disabled(b, w, gadget, box);
        } else {
            log_unhandled_gadget_type(gtype);
        }
        gadget = next;
    }
}

// A boolean gadget as it stands: gadtools draws its own; any other shows
// its image, the select image while selected with GFLG_GADGHIMAGE, and
// its box complemented while selected with GFLG_GADGHCOMP.
void Intuition::draw_bool_gadget(Bus& b, u32 window, u32 rp, u32 gadget) {
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    if (!b.ok() || rp == 0 || gadtools_draws(b, window, rp, gadget)) {
        return;
    }
    const WindowView w = gadget_view(b, window, gadget);
    const Rect box = resolve_gadget_box(b, w, gadget);
    if (!w.ok || box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    const RastPortKeeper keeper(b, *graphics_, rp);
    const bool selected = (flags & ndk::GFLG_SELECTED) != 0;
    const u32 highlight = flags & ndk::GFLG_GADGHIGHBITS;
    const u32 select = b.r32(gadget + ndk::gg_SelectRender);
    const bool high = selected && highlight == ndk::GFLG_GADGHIMAGE && select != 0;
    draw_gadget_imagery(b, rp, gadget, high ? select : b.r32(gadget + ndk::gg_GadgetRender), box);
    if (selected && highlight == ndk::GFLG_GADGHCOMP) {
        complement_gadget(b, window, rp, gadget);
    }
    if ((flags & ndk::GFLG_DISABLED) != 0) {
        ghost_box(b, window, rp, box);
    }
}

// What a program gave a gadget to show: its Image or Border, and its texts.
void Intuition::draw_gadget_imagery(Bus& b, u32 rp, u32 gadget, u32 render, const Rect& box) {
    if (render != 0 && b.ok()) {
        if ((b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_GADGIMAGE) != 0) {
            draw_image(rp, render, box.x0, box.y0);
        } else {
            IntuitionNatives::border_chain(*this, b, rp, render, box.x0, box.y0);
        }
    }
    IntuitionNatives::itext_chain(*this, b, rp, b.r32(gadget + ndk::gg_GadgetText), box.x0,
                                  box.y0, raster::TextStyle{});
}

// A boolean gadget whose flags were old_flags, as its flags now have it.
void Intuition::redraw_bool_gadget(Bus& b, u32 window, u32 rp, u32 gadget, u32 old_flags) {
    if (gadtools_draws(b, window, rp, gadget)) {
        return;
    }
    const bool unselected = (old_flags & ndk::GFLG_SELECTED) != 0 &&
                            (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_SELECTED) == 0;
    if (unselected && (old_flags & ndk::GFLG_GADGHIGHBITS) == ndk::GFLG_GADGHCOMP &&
        (old_flags & ndk::GFLG_GADGIMAGE) == 0) {
        // Complementing the box again puts back what was under it.
        complement_gadget(b, window, rp, gadget);
    } else {
        draw_bool_gadget(b, window, rp, gadget);
    }
}

// A disabled gadget's box under a dot of the window's detail pen, the screen's
// when the window has none, on every fourth pixel of the window: at x mod 4 = 1
// in the even rows and 3 in the odd ones. The RastPort's pens, draw mode and
// area pattern stay the program's.
void Intuition::ghost_box(Bus& b, u32 window, u32 rp, const Rect& box) {
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || rp == 0) {
        return;
    }
    u32 ghost = b.r8(window + ndk::wd_DetailPen);
    if (ghost == 0xFF) {
        ghost = b.r8(rec->screen + ndk::sc_DetailPen);
    }
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    const u32 pattern = b.r32(rp + ndk::rp_AreaPtrn);
    if (!b.ok()) {
        return;
    }
    begin_batch();
    b.w32(rp + ndk::rp_AreaPtrn, 0);
    graphics_->set_pens(rp, ghost, 0, ndk::JAM1);
    for (i32 y = box.y0; y <= box.y1; ++y) {
        const i32 first = (y & 1) == 0 ? 1 : 3;
        for (i32 x = box.x0 + ((first - box.x0) & 3); x <= box.x1; x += 4) {
            graphics_->rect_fill(rp, x, y, x, y);
        }
    }
    graphics_->set_pens(rp, fg, bg, mode);
    b.w32(rp + ndk::rp_AreaPtrn, pattern);
    end_batch();
}

// A disabled string or proportional gadget is ghosted as a boolean one is.
// gadtools shows its own as disabled itself.
void Intuition::ghost_disabled(Bus& b, const WindowView& w, u32 gadget, const Rect& box) {
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    const u32 type = b.r16(gadget + ndk::gg_GadgetType);
    if (b.ok() && (flags & ndk::GFLG_DISABLED) != 0 && (type & ndk::GTYP_GADTOOLS) == 0) {
        ghost_box(b, w.window, w.rp, box);
    }
}

// A gadtools gadget gadtools draws; true when it did. It places them in
// windows only, so one in a requester is drawn as a plain gadget.
bool Intuition::gadtools_draws(Bus& b, u32 window, u32 rp, u32 gadget) {
    const u32 type = b.r16(gadget + ndk::gg_GadgetType);
    return b.ok() && (type & ndk::GTYP_GADTOOLS) != 0 && gadget_renderer_ != nullptr &&
           gadget_request(b, window, gadget).window == 0 &&
           gadget_renderer_(gadget_renderer_ctx_, window, rp, gadget);
}

// Complements the gadget's box; the program's pens and draw mode stay as
// they were.
void Intuition::complement_gadget(Bus& b, u32 window, u32 rp, u32 gadget) {
    const WindowView w = gadget_view(b, window, gadget);
    const Rect box = resolve_gadget_box(b, w, gadget);
    if (!w.ok || box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    complement_box(b, rp, box);
}

// Intuition's own highlight: the box complemented in the two low planes
// alone, so pen n becomes n ^ 3. Four-colour imagery swaps 0 with 3 and 1
// with 2 as on two planes, whatever the depth, and a higher pen keeps its
// upper bits, as pens 4..7 swap among themselves. The RastPort's pens,
// draw mode, mask and area pattern stay the program's.
void Intuition::complement_box(Bus& b, u32 rp, const Rect& box) {
    if (rp == 0 || box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    const u32 mask = b.r8(rp + ndk::rp_Mask);
    const u32 pattern = b.r32(rp + ndk::rp_AreaPtrn);
    if (!b.ok()) {
        return;
    }
    b.w8(rp + ndk::rp_Mask, kHighlightPlanes);
    b.w32(rp + ndk::rp_AreaPtrn, 0);
    graphics_->set_pens(rp, 0xFF, 0, ndk::COMPLEMENT);
    graphics_->rect_fill(rp, box.x0, box.y0, box.x1, box.y1);
    graphics_->set_pens(rp, fg, bg, mode);
    b.w8(rp + ndk::rp_Mask, mask);
    b.w32(rp + ndk::rp_AreaPtrn, pattern);
}

bool Intuition::hit_bool_gadget(Bus& b, u32 window, i32 x, i32 y) {
    const WindowRecord* rec = find_window_record(window);
    const WindowView w = load_window(b, window);
    if (rec == nullptr || !w.ok) {
        return false;
    }
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    u32 gadget = w.first_gadget;
    for (ListLoop loop; gadget != 0 && !loop.met(gadget);) {
        const u32 gflags = b.r16(gadget + ndk::gg_Flags);
        const u32 activation = b.r16(gadget + ndk::gg_Activation);
        const u32 type = b.r16(gadget + ndk::gg_GadgetType);
        u32 gtype = type & ndk::GTYP_GTYPEMASK;
        if (gtype == ndk::GTYP_CUSTOMGADGET && boopsi_.custom_dispatcher(gadget) == 0) {
            gtype = ndk::GTYP_BOOLGADGET;
        }
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return false;
        }
        if (gtype != ndk::GTYP_BOOLGADGET || (gflags & ndk::GFLG_DISABLED) != 0 ||
            (activation & (ndk::GACT_RELVERIFY | ndk::GACT_IMMEDIATE |
                           ndk::GACT_TOGGLESELECT)) == 0 ||
            !in_rect(resolve_gadget_box(b, w, gadget), wx, wy)) {
            gadget = next;
            continue;
        }
        LockSet locks(*exec_);
        if (!take_window(locks, window) ||
            (rec = find_window_record(window)) == nullptr || !window_open(window)) {
            return false;
        }
        if (locks.waited()) {
            return hit_bool_gadget(b, window, x, y);
        }
        // A gadtools gadget takes what the press chooses before it is drawn,
        // and gives the code of its GADGETDOWN.
        u16 code = 0;
        bool reports = true;
        if ((type & ndk::GTYP_GADTOOLS) != 0 && gadget_press_ != nullptr) {
            const Rect box = resolve_gadget_box(b, w, gadget);
            reports = gadget_press_(gadget_renderer_ctx_, window, gadget, wx - box.x0,
                                    wy - box.y0, code);
        }
        // A gadtools gadget that toggles takes its state when let go; its
        // release callback turns GFLG_SELECTED over.
        const bool toggles = (activation & ndk::GACT_TOGGLESELECT) != 0;
        if (!toggles || (type & ndk::GTYP_GADTOOLS) == 0) {
            b.w16(gadget + ndk::gg_Flags, pressed_flags(gflags, activation));
            redraw_bool_gadget(b, window, rec->rp, gadget, gflags);
        }
        pressed_gadget_window_ = window;
        pressed_gadget_ = GadgetKind::Bool;
        pressed_bool_gadget_ = gadget;
        // An arrow moves its scroller at once, and again while it is held.
        ArrowReport arrow;
        arrow_held_ = (type & ndk::GTYP_GADTOOLS) != 0 && step_arrow(window, gadget, true, arrow);
        arrow_ticks_ = 0;
        if (arrow.gadget != 0) {
            post_intuimessage(window,
                              arrow.immediate ? ndk::IDCMP_GADGETDOWN : ndk::IDCMP_MOUSEMOVE,
                              arrow.code, arrow.gadget);
        }
        if ((activation & ndk::GACT_IMMEDIATE) != 0 && reports) {
            post_intuimessage(window, ndk::IDCMP_GADGETDOWN, code, gadget);
        }
        return true;
    }
    return false;
}

bool Intuition::step_arrow(u32 window, u32 gadget, bool step, ArrowReport& report) {
    return gadget_arrow_ != nullptr &&
           gadget_arrow_(gadget_renderer_ctx_, window, gadget, step, report);
}

// A tick with an arrow held down: past the first half second the arrow steps
// again while the pointer is over it.
void Intuition::repeat_arrow() {
    constexpr u32 kDelayTicks = 5;
    if (!arrow_held_ || pressed_bool_gadget_ == 0 || !window_open(pressed_gadget_window_) ||
        ++arrow_ticks_ <= kDelayTicks) {
        return;
    }
    const u32 window = pressed_gadget_window_;
    const u32 gadget = pressed_bool_gadget_;
    LockSet locks(*exec_);
    if (!take_window(locks, window) || !arrow_held_ || pressed_bool_gadget_ != gadget) {
        return;
    }
    Bus b(*machine_);
    const WindowView w = load_window(b, window);
    // A program may have taken the arrow out of the window or disabled it.
    ListLoop loop;
    u32 linked = w.ok ? w.first_gadget : 0;
    while (linked != 0 && linked != gadget && !loop.met(linked)) {
        linked = b.r32(linked + ndk::gg_NextGadget);
    }
    if (!b.ok() || linked != gadget) {
        pressed_bool_gadget_ = 0;
        arrow_held_ = false;
        return;
    }
    if ((b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_DISABLED) != 0 ||
        !in_rect(resolve_gadget_box(b, w, gadget), mouse_x_ - w.left, mouse_y_ - w.top)) {
        return;
    }
    ArrowReport arrow;
    begin_batch();
    step_arrow(window, gadget, true, arrow);
    end_batch();
    if (arrow.gadget != 0 && arrow.moved) {
        post_intuimessage(window, ndk::IDCMP_MOUSEMOVE, arrow.code, arrow.gadget);
    }
}

// The left button let go of the boolean gadget it held: the gadget is
// drawn as it now stands, a release over it reports GADGETUP, and one that
// does not toggle its own state shows unselected.
void Intuition::release_bool_gadget(Bus& b, u32 window, i32 x, i32 y) {
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        wake_held_waiters();
        return;
    }
    const u32 gadget = pressed_bool_gadget_;
    const bool arrow_held = arrow_held_;
    pressed_bool_gadget_ = 0;
    arrow_held_ = false;
    const WindowRecord* rec = find_window_record(window);
    if (gadget == 0 || rec == nullptr || !window_open(window)) {
        wake_held_waiters();
        return;
    }
    const WindowView w = load_window(b, window);
    const u32 gflags = b.r16(gadget + ndk::gg_Flags);
    const u32 activation = b.r16(gadget + ndk::gg_Activation);
    const u32 type = b.r16(gadget + ndk::gg_GadgetType);
    if (!w.ok || !b.ok()) {
        wake_held_waiters();
        return;
    }
    // A gadget with no GACT_RELVERIFY has no release to verify: it stays
    // as the press left it, selected for its program to unselect, as a
    // program that keeps one of a row of gadgets chosen expects.
    if ((activation & ndk::GACT_RELVERIFY) == 0) {
        wake_held_waiters();
        return;
    }
    const Rect box = resolve_gadget_box(b, w, gadget);
    const bool inside = window_at(x, y) == window && in_rect(box, x - w.left, y - w.top);
    const bool toggles = (activation & ndk::GACT_TOGGLESELECT) != 0;
    const bool gadtools = (type & ndk::GTYP_GADTOOLS) != 0;
    // A gadtools gadget takes its new state before it is drawn again, and
    // says whether the click sends a GADGETUP.
    u16 code = 0;
    bool reports = true;
    ArrowReport arrow;
    if (arrow_held) {
        // It has moved already.
        reports = false;
        step_arrow(window, gadget, false, arrow);
    } else if (inside && gadtools && gadget_release_ != nullptr) {
        reports = gadget_release_(gadget_renderer_ctx_, window, gadget, x - w.left - box.x0,
                                  y - w.top - box.y0, code);
    }
    if (!toggles || !gadtools) {
        b.w16(gadget + ndk::gg_Flags, released_flags(gflags, activation, inside));
    }
    rec = find_window_record(window);
    if (rec == nullptr) {
        wake_held_waiters();
        return;
    }
    // A toggled gadget let go over itself stands as the press drew it.
    if (gadtools || !toggles || !inside) {
        redraw_bool_gadget(b, window, rec->rp, gadget,
                           toggles ? gflags : gflags | ndk::GFLG_SELECTED);
    }
    if (inside && reports && (activation & ndk::GACT_RELVERIFY) != 0) {
        post_intuimessage(window, ndk::IDCMP_GADGETUP, code, gadget);
    }
    if (inside && arrow.gadget != 0 && arrow.verify) {
        post_intuimessage(window, ndk::IDCMP_GADGETUP, arrow.code, arrow.gadget);
    }
    wake_held_waiters();
}

// body of: AddGList add_glist
u32 Intuition::add_glist_body(u32 window, u32 gadget, i32 position, i32 count) {
    if (window == 0 || gadget == 0 || count == 0 || !window_open(window)) {
        return 0xFFFFFFFF;
    }
    Bus b(*machine_);
    const u32 add_limit = count < 0 ? kAllGadgets : static_cast<u32>(count);
    u32 last = gadget;
    u32 added = 1;
    ListLoop adding;
    adding.met(last);
    while (added < add_limit) {
        const u32 next = b.r32(last + ndk::gg_NextGadget);
        if (!b.ok() || adding.met(next)) {
            return 0xFFFFFFFF;
        }
        if (next == 0) {
            break;
        }
        last = next;
        ++added;
    }

    u32 cur = b.r32(window + ndk::wd_FirstGadget);
    if (!b.ok()) {
        return 0xFFFFFFFF;
    }
    u32 prev = 0;
    u32 pos = 0;
    const u32 target = position < 0 ? kAllGadgets : static_cast<u32>(position);
    ListLoop present;
    while (cur != 0 && pos < target) {
        if (present.met(cur)) {
            return 0xFFFFFFFF;
        }
        prev = cur;
        cur = b.r32(cur + ndk::gg_NextGadget);
        if (!b.ok()) {
            return 0xFFFFFFFF;
        }
        ++pos;
    }

    b.w32(last + ndk::gg_NextGadget, cur);
    if (prev == 0) {
        b.w32(window + ndk::wd_FirstGadget, gadget);
    } else {
        b.w32(prev + ndk::gg_NextGadget, gadget);
    }
    if (!b.ok()) {
        return 0xFFFFFFFF;
    }
    u32 linked = gadget;
    for (u32 step = 0; step < added && linked != 0; ++step) {
        const u32 masked = native::guest_address(*machine_, linked);
        for (GadgetHookEntry& entry : gadget_hooks_) {
            if (native::guest_address(*machine_, entry.gadget) == masked) {
                entry.window = window;
            }
        }
        linked = b.r32(linked + ndk::gg_NextGadget);
        if (!b.ok()) {
            break;
        }
    }
    layout_gadgets(b, window, gadget, added, true);
    return pos;
}

// body of: RemoveGList remove_glist
u32 Intuition::remove_glist_body(u32 window, u32 gadget, i32 count) {
    if (window == 0 || gadget == 0 || count == 0 || !window_open(window)) {
        return 0xFFFFFFFF;
    }
    Bus b(*machine_);
    const u32 target = native::guest_address(*machine_, gadget);
    const u32 rem_limit = count < 0 ? kAllGadgets : static_cast<u32>(count);
    // The active gadget, when it is one of those to go, is ended first,
    // while it is still in the window.
    if (custom_.gadget != 0 && custom_.window == window && custom_calls_ == 0) {
        const u32 active = native::guest_address(*machine_, custom_.gadget);
        bool going = false;
        bool from_target = false;
        u32 taken = 0;
        u32 at = b.r32(window + ndk::wd_FirstGadget);
        for (ListLoop loop; at != 0 && b.ok() && taken < rem_limit && !loop.met(at);) {
            from_target = from_target || native::guest_address(*machine_, at) == target;
            if (from_target) {
                going = going || native::guest_address(*machine_, at) == active;
                ++taken;
            }
            at = b.r32(at + ndk::gg_NextGadget);
        }
        if (going && b.ok()) {
            abort_custom_gadget();
            if (!window_open(window)) {
                return 0xFFFFFFFF;
            }
        }
    }
    u32 prev = 0;
    u32 cur = b.r32(window + ndk::wd_FirstGadget);
    if (!b.ok()) {
        return 0xFFFFFFFF;
    }
    ListLoop loop;
    for (u32 pos = 0; cur != 0 && !loop.met(cur); ++pos) {
        if (native::guest_address(*machine_, cur) == target) {
            u32 tail = cur;
            u32 after = b.r32(tail + ndk::gg_NextGadget);
            if (!b.ok()) {
                return 0xFFFFFFFF;
            }
            u32 removed = 1;
            ListLoop removing;
            while (removed < rem_limit && after != 0) {
                if (removing.met(after)) {
                    return 0xFFFFFFFF;
                }
                tail = after;
                after = b.r32(tail + ndk::gg_NextGadget);
                if (!b.ok()) {
                    return 0xFFFFFFFF;
                }
                ++removed;
            }
            if (prev == 0) {
                b.w32(window + ndk::wd_FirstGadget, after);
            } else {
                b.w32(prev + ndk::gg_NextGadget, after);
            }
            b.w32(tail + ndk::gg_NextGadget, 0);
            if (!b.ok()) {
                return 0xFFFFFFFF;
            }
            u32 rem = cur;
            for (u32 step = 0; step < removed && rem != 0; ++step) {
                if (drag_ == Drag::Prop && drag_window_ == window &&
                    native::guest_address(*machine_, drag_gadget_) ==
                        native::guest_address(*machine_, rem)) {
                    drag_ = Drag::None;
                    drag_window_ = 0;
                    drag_gadget_ = 0;
                }
                if (pressed_bool_gadget_ != 0 && pressed_gadget_window_ == window &&
                    native::guest_address(*machine_, pressed_bool_gadget_) ==
                        native::guest_address(*machine_, rem)) {
                    pressed_gadget_ = GadgetKind::None;
                    pressed_gadget_window_ = 0;
                    pressed_bool_gadget_ = 0;
                    arrow_held_ = false;
                    wake_held_waiters();
                }
                if (custom_.gadget != 0 && custom_.window == window &&
                    native::guest_address(*machine_, custom_.gadget) ==
                        native::guest_address(*machine_, rem)) {
                    drop_custom_gadget();
                }
                clear_gadget_hook(rem);
                rem = b.r32(rem + ndk::gg_NextGadget);
                if (!b.ok()) {
                    break;
                }
            }
            return pos;
        }
        prev = cur;
        cur = b.r32(cur + ndk::gg_NextGadget);
        if (!b.ok()) {
            return 0xFFFFFFFF;
        }
    }
    return 0xFFFFFFFF;
}

// body of: RefreshGList refresh_glist
void Intuition::refresh_glist_body(u32 gadget, u32 window, i32 count) {
    if (window == 0 || gadget == 0 || count == 0 || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    const u32 max_count = count < 0 ? kAllGadgets : static_cast<u32>(count);
    begin_batch();
    draw_gadget_list(b, window, gadget, max_count);
    end_batch();
}

// body of: NewModifyProp new_modify_prop
void Intuition::new_modify_prop_body(u32 gadget, u32 window, u32 flags, u32 hpot, u32 vpot,
                                     u32 hbody, u32 vbody, i32 count) {
    if (window == 0 || gadget == 0 || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    const u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
    if (!b.ok() || gtype != ndk::GTYP_PROPGADGET) {
        return;
    }
    const u32 pi = b.r32(gadget + ndk::gg_SpecialInfo);
    if (!b.ok() || pi == 0) {
        return;
    }
    u32 new_flags = flags & 0xFFFF;
    if (drag_ == Drag::Prop && drag_window_ == window &&
        native::guest_address(*machine_, drag_gadget_) ==
            native::guest_address(*machine_, gadget)) {
        new_flags |= ndk::KNOBHIT;
    }
    b.w16(pi + ndk::pi_Flags, new_flags);
    b.w16(pi + ndk::pi_HorizPot, hpot & 0xFFFF);
    b.w16(pi + ndk::pi_VertPot, vpot & 0xFFFF);
    b.w16(pi + ndk::pi_HorizBody, hbody & 0xFFFF);
    b.w16(pi + ndk::pi_VertBody, vbody & 0xFFFF);
    if (!b.ok()) {
        return;
    }
    refresh_glist(gadget, window, count);
}

void Intuition::set_gadget_disabled(u32 gadget, u32 window, bool disabled) {
    if (window == 0 || gadget == 0 || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    if (!b.ok()) {
        return;
    }
    const u32 updated = disabled ? (flags | ndk::GFLG_DISABLED) : (flags & ~ndk::GFLG_DISABLED);
    b.w16(gadget + ndk::gg_Flags, updated);
    if (b.ok()) {
        // As on an Amiga, the gadgets after it in the list are drawn too.
        refresh_glist(gadget, window, -1);
    }
}

// body of: OnGadget on_gadget
void Intuition::on_gadget_body(u32 gadget, u32 window) {
    set_gadget_disabled(gadget, window, false);
}

// body of: OffGadget off_gadget
void Intuition::off_gadget_body(u32 gadget, u32 window) {
    set_gadget_disabled(gadget, window, true);
}

bool Intuition::hit_prop_gadget(Bus& b, u32 window, i32 x, i32 y) {
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return false;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    const WindowView w = press_view(b, window);
    if (srec == nullptr || !w.ok) {
        return false;
    }
    const chrome::DrawInfoPens pens = screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth));
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    if (w.requester != 0 && !in_rect(w.clip, wx, wy)) {
        return false;
    }
    u32 gadget = w.first_gadget;
    for (ListLoop loop; gadget != 0 && !loop.met(gadget);) {
        const u32 gflags = b.r16(gadget + ndk::gg_Flags);
        const u32 activation = b.r16(gadget + ndk::gg_Activation);
        const u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return false;
        }
        if (gtype != ndk::GTYP_PROPGADGET) {
            if (gtype != ndk::GTYP_BOOLGADGET && gtype != ndk::GTYP_CUSTOMGADGET &&
                gtype != ndk::GTYP_STRGADGET) {
                log_unhandled_gadget_type(gtype);
            }
            gadget = next;
            continue;
        }
        if ((gflags & ndk::GFLG_DISABLED) != 0) {
            gadget = next;
            continue;
        }
        const PropGeometry g = load_prop_geometry(b, w, gadget);
        if (!g.ok || !in_rect(g.box, wx, wy)) {
            gadget = next;
            continue;
        }
        LockSet locks(*exec_);
        if (!take_window(locks, window) || (rec = find_window_record(window)) == nullptr ||
            !window_open(window)) {
            return false;
        }
        if (locks.waited()) {
            return hit_prop_gadget(b, window, x, y);
        }
        if (g.knob.x0 <= g.knob.x1 && g.knob.y0 <= g.knob.y1 && in_rect(g.knob, wx, wy)) {
            b.w16(g.pi + ndk::pi_Flags, g.pflags | ndk::KNOBHIT);
            b.w16(gadget + ndk::gg_Flags, gflags | ndk::GFLG_SELECTED);
            drag_ = Drag::Prop;
            drag_window_ = window;
            drag_gadget_ = gadget;
            grab_x_ = wx - g.knob.x0;
            grab_y_ = wy - g.knob.y0;
            WindowView draw_w = w;
            draw_w.rp = rec->rp;
            const Block block = gadget_request(b, window, gadget);
            const RequestClip clip(b, draw_w.rp, block.box, block.clip, block.clip_region,
                                   [&] { return window_open(window); });
            draw_prop_gadget(*graphics_, b, draw_w, gadget, pens);
            if ((activation & ndk::GACT_IMMEDIATE) != 0) {
                post_prop_message(b, window, ndk::IDCMP_GADGETDOWN, gadget);
            }
            return true;
        }
        u32 new_hpot = g.hpot;
        u32 new_vpot = g.vpot;
        if ((g.pflags & ndk::FREEVERT) != 0 && g.knob.y0 <= g.knob.y1) {
            if (wy < g.knob.y0) {
                const i32 dec = static_cast<i32>(g.vpot) - static_cast<i32>(g.vbody);
                new_vpot = dec < 0 ? 0 : static_cast<u32>(dec);
            } else if (wy > g.knob.y1) {
                const u32 inc = static_cast<u32>(g.vpot) + static_cast<u32>(g.vbody);
                new_vpot = inc > ndk::MAXPOT ? ndk::MAXPOT : inc;
            }
        }
        if ((g.pflags & ndk::FREEHORIZ) != 0 && g.knob.x0 <= g.knob.x1) {
            if (wx < g.knob.x0) {
                const i32 dec = static_cast<i32>(g.hpot) - static_cast<i32>(g.hbody);
                new_hpot = dec < 0 ? 0 : static_cast<u32>(dec);
            } else if (wx > g.knob.x1) {
                const u32 inc = static_cast<u32>(g.hpot) + static_cast<u32>(g.hbody);
                new_hpot = inc > ndk::MAXPOT ? ndk::MAXPOT : inc;
            }
        }
        b.w16(g.pi + ndk::pi_HorizPot, new_hpot);
        b.w16(g.pi + ndk::pi_VertPot, new_vpot);
        WindowView draw_w = w;
        draw_w.rp = rec->rp;
        const Block block = gadget_request(b, window, gadget);
        const RequestClip clip(b, draw_w.rp, block.box, block.clip, block.clip_region,
                               [&] { return window_open(window); });
        draw_prop_gadget(*graphics_, b, draw_w, gadget, pens);
        call_gadget_hook(gadget, new_vpot);
        if (window_open(window)) {
            if ((activation & ndk::GACT_IMMEDIATE) != 0) {
                post_prop_message(b, window, ndk::IDCMP_GADGETDOWN, gadget);
            }
            if ((activation & ndk::GACT_RELVERIFY) != 0) {
                post_prop_message(b, window, ndk::IDCMP_GADGETUP, gadget);
            }
            pressed_gadget_window_ = window;
            pressed_gadget_ = GadgetKind::Prop;
            end_gadget_request(b, window, gadget);
        }
        return true;
    }
    return false;
}

void Intuition::drag_prop(i32 x, i32 y) {
    LockSet locks(*exec_);
    if (!take_window(locks, drag_window_)) {
        return;
    }
    if (drag_window_ == 0 || drag_gadget_ == 0 || !window_open(drag_window_)) {
        drag_ = Drag::None;
        drag_window_ = 0;
        drag_gadget_ = 0;
        return;
    }
    const WindowRecord* rec = find_window_record(drag_window_);
    if (rec == nullptr) {
        drag_ = Drag::None;
        drag_window_ = 0;
        drag_gadget_ = 0;
        return;
    }
    Bus b(*machine_);
    const u32 gtype = b.r16(drag_gadget_ + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
    const u32 gflags = b.r16(drag_gadget_ + ndk::gg_Flags);
    if (!b.ok() || gtype != ndk::GTYP_PROPGADGET || (gflags & ndk::GFLG_DISABLED) != 0) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    WindowView w = gadget_view(b, drag_window_, drag_gadget_);
    if (srec == nullptr || !w.ok) {
        return;
    }
    w.rp = rec->rp;
    const PropGeometry g = load_prop_geometry(b, w, drag_gadget_);
    const u32 activation = b.r16(drag_gadget_ + ndk::gg_Activation);
    if (!g.ok || !b.ok()) {
        return;
    }
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    u16 new_hpot = g.hpot;
    u16 new_vpot = g.vpot;
    if ((g.pflags & ndk::FREEHORIZ) != 0 && g.travel_x > 0) {
        new_hpot = pot_from_offset((wx - grab_x_) - g.inner.x0, g.travel_x);
    }
    if ((g.pflags & ndk::FREEVERT) != 0 && g.travel_y > 0) {
        new_vpot = pot_from_offset((wy - grab_y_) - g.inner.y0, g.travel_y);
    }
    const u32 window = drag_window_;
    const u32 gadget = drag_gadget_;
    if (new_hpot != g.hpot || new_vpot != g.vpot) {
        b.w16(g.pi + ndk::pi_HorizPot, new_hpot);
        b.w16(g.pi + ndk::pi_VertPot, new_vpot);
        const Block block = gadget_request(b, window, gadget);
        const RequestClip clip(b, w.rp, block.box, block.clip, block.clip_region,
                               [&] { return window_open(window); });
        draw_prop_gadget(*graphics_, b, w, gadget,
                         screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth)));
        call_gadget_hook(gadget, new_vpot);
    }
    if (window_open(window) && (activation & ndk::GACT_FOLLOWMOUSE) != 0) {
        post_prop_message(b, window, ndk::IDCMP_MOUSEMOVE, gadget);
    }
}

void Intuition::end_prop_drag() {
    LockSet locks(*exec_);
    if (!take_window(locks, drag_window_)) {
        return;
    }
    const u32 window = drag_window_;
    const u32 gadget = drag_gadget_;
    drag_ = Drag::None;
    drag_window_ = 0;
    drag_gadget_ = 0;
    if (window == 0 || gadget == 0 || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    const u32 gflags = b.r16(gadget + ndk::gg_Flags);
    const u32 activation = b.r16(gadget + ndk::gg_Activation);
    const u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
    const u32 pi = b.r32(gadget + ndk::gg_SpecialInfo);
    if (!b.ok()) {
        return;
    }
    b.w16(gadget + ndk::gg_Flags, gflags & ~ndk::GFLG_SELECTED);
    if (gtype == ndk::GTYP_PROPGADGET && pi != 0) {
        const u32 pflags = b.r16(pi + ndk::pi_Flags);
        if (b.ok()) {
            b.w16(pi + ndk::pi_Flags, pflags & ~ndk::KNOBHIT);
        }
        const WindowRecord* rec = find_window_record(window);
        const ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
        if (srec != nullptr) {
            WindowView w = gadget_view(b, window, gadget);
            if (w.ok) {
                w.rp = rec->rp;
                const Block block = gadget_request(b, window, gadget);
                const RequestClip clip(b, w.rp, block.box, block.clip, block.clip_region,
                                       [&] { return window_open(window); });
                draw_prop_gadget(*graphics_, b, w, gadget,
                                 screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth)));
            }
        }
    }
    if ((gflags & ndk::GFLG_DISABLED) != 0) {
        return;
    }
    if ((activation & ndk::GACT_RELVERIFY) != 0) {
        post_prop_message(b, window, ndk::IDCMP_GADGETUP, gadget);
    }
    end_gadget_request(b, window, gadget);
}

// Lets go of the held knob without a word, as its requester ends. The
// button is still down, and its release is nobody's.
void Intuition::drop_prop_drag(Bus& b) {
    const u32 gadget = drag_gadget_;
    const u32 pi = b.r32(gadget + ndk::gg_SpecialInfo);
    b.w16(gadget + ndk::gg_Flags, b.r16(gadget + ndk::gg_Flags) & ~ndk::GFLG_SELECTED);
    if (b.ok() && pi != 0) {
        b.w16(pi + ndk::pi_Flags, b.r16(pi + ndk::pi_Flags) & ~ndk::KNOBHIT);
    }
    pressed_gadget_window_ = drag_window_;
    pressed_gadget_ = GadgetKind::Taken;
    drag_ = Drag::None;
    drag_window_ = 0;
    drag_gadget_ = 0;
}

}
