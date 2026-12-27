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

#include "scroller.hpp"

#include "../../graphics/graphics.hpp"
#include "../../intuition/intuition.hpp"
#include "input.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::ScrollBar;
using Part = ScrollBar::Part;

namespace {

constexpr u32 kSignals = 32;

// A count of a long's: below nothing is nothing.
constexpr u32 count_of(u32 data) { return static_cast<i32>(data) < 0 ? 0 : data; }

}

bool Scroller::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "SCROLLER_GetClass"}};
    records_.clear();
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void Scroller::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Scroller>(ctx).get_class_body());
}

u32 Scroller::SCROLLER_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "SCROLLER_GetClass", get_class_vector, 0,
                                      {},           false,               0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 Scroller::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Scroller& self = owner<Scroller>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    switch (method) {
    case OM_NEW: {
        const u32 made = boopsi.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        if (self.records_.add(made) == nullptr) {
            boopsi.dispose_object(made);
            return 0;
        }
        self.set(b, made, b.r32(msg + 4));
        return made;
    }
    case OM_SET:
    case OM_UPDATE: {
        const Record* r = self.records_.find(object);
        const u32 info = b.r32(msg + 8);
        const u32 flags = b.r16(object + gg_Flags);
        const Record was = r != nullptr ? *r : Record{};
        const u32 count = boopsi.call_super(cl, object, msg);
        const u32 own = self.set(b, object, b.r32(msg + 4));
        r = self.records_.find(object);
        if (r == nullptr) {
            return count;
        }
        if (r->upright != was.upright || r->arrows != was.arrows ||
            b.r16(object + gg_Flags) != flags) {
            self.update(b, object, info, GREDRAW_REDRAW);
        } else if (r->range.top != was.range.top || r->range.visible != was.range.visible ||
                   r->range.total != was.range.total) {
            self.update(b, object, info, GREDRAW_UPDATE);
        }
        return count + own;
    }
    case OM_GET: {
        u32 value = 0;
        if (!self.get(object, b.r32(msg + 4), value)) {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE: {
        const Record* r = self.records_.find(object);
        const u32 font = r != nullptr ? r->common.font : 0;
        self.records_.remove(object);
        self.gone(object);
        if (font != 0) {
            self.graphics_->close_font(font);
        }
        return boopsi.call_super(cl, object, msg);
    }
    case GM_DOMAIN:
        self.domain(b, cl, object, msg);
        return b.ok() ? 1 : 0;
    case GM_RENDER:
        self.render(b, object, msg);
        return 0;
    case GM_HITTEST: {
        const Record* r = self.records_.find(object);
        return r != nullptr && !r->common.read_only ? GMR_GADGETHIT : 0;
    }
    case GM_GOACTIVE:
        return self.go_active(b, object, msg);
    case GM_HANDLEINPUT:
        return self.input(b, object, msg);
    case GM_GOINACTIVE:
        if (Record* r = self.records_.find(object); r != nullptr && r->held != Part::None) {
            r->held = Part::None;
            self.update(b, object, b.r32(msg + gpi_GInfo), GREDRAW_REDRAW);
        }
        return 0;
    case GM_HANDLESCROLL:
        return self.wheel(b, object, msg);
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 Scroller::set(Bus& b, u32 object, u32 list) {
    u32 count = 0;
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        Record* r = records_.find(object);
        if (r == nullptr) {
            break;
        }
        switch (t.tag) {
        case PGA_Top:
        case SCROLLER_Top:
            r->range.top = count_of(t.data);
            break;
        case PGA_Visible:
        case SCROLLER_Visible:
            r->range.visible = count_of(t.data);
            break;
        case PGA_Total:
        case SCROLLER_Total:
            r->range.total = count_of(t.data);
            break;
        case PGA_Freedom:
        case SCROLLER_Orientation:
            r->upright = (t.data & SORIENT_HORIZ) == 0;
            break;
        case SCROLLER_Arrows:
            r->arrows = t.data != 0;
            break;
        case SCROLLER_ArrowDelta:
            r->delta = std::max(1u, count_of(t.data));
            break;
        case SCROLLER_SignalTask:
            r->task = t.data;
            break;
        case SCROLLER_SignalTaskBit:
            r->signals = t.data < kSignals ? 1u << t.data : t.data;
            break;
        default:
            --count;
            r->common.set(t.tag, t.data, font);
            break;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    // The order of the attributes does not matter: the top is fitted last.
    if (Record* r = records_.find(object); r != nullptr) {
        r->range.top = std::min(r->range.top, r->range.most());
    }
    return count;
}

bool Scroller::get(u32 object, u32 attr, u32& value) const {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return false;
    }
    switch (attr) {
    case PGA_Top:
    case SCROLLER_Top:
        value = r->range.top;
        return true;
    case PGA_Visible:
    case SCROLLER_Visible:
        value = r->range.visible;
        return true;
    case PGA_Total:
    case SCROLLER_Total:
        value = r->range.total;
        return true;
    case SCROLLER_Orientation:
        value = r->upright ? SORIENT_VERT : SORIENT_HORIZ;
        return true;
    case SCROLLER_Arrows:
        value = r->arrows ? 1 : 0;
        return true;
    case SCROLLER_ArrowDelta:
        value = r->delta;
        return true;
    case GA_ReadOnly:
        value = r->common.read_only ? 1 : 0;
        return true;
    default:
        return false;
    }
}

ScrollBar Scroller::bar_of(const Record& r, const Rect& box) {
    return ScrollBar{box, r.upright, r.arrows, r.range};
}

void Scroller::domain(Bus& b, u32 cl, u32 object, u32 msg) {
    bool upright = true;
    bool arrows = true;
    if (const Record* r = object != cl ? records_.find(object) : nullptr; r != nullptr) {
        upright = r->upright;
        arrows = r->arrows;
    } else if (object == cl) {
        for (Tags t(b, b.r32(msg + gpd_Attrs)); t.next();) {
            upright = t.tag == SCROLLER_Orientation ? (t.data & SORIENT_HORIZ) == 0 : upright;
            arrows = t.tag == SCROLLER_Arrows ? t.data != 0 : arrows;
        }
    }
    const u32 which = b.r32(msg + gpd_Which);
    const i32 least = sombrero::kScrollLeast * (arrows ? 4 : 2);
    const i32 along = which == GDOMAIN_MAXIMUM   ? sombrero::kNoLimit
                      : which == GDOMAIN_NOMINAL ? least * 2
                                                 : least;
    b.w32(msg + gpd_Domain, 0);
    b.w16(msg + gpd_Domain + 4, static_cast<u32>(upright ? sombrero::kScrollThick : along));
    b.w16(msg + gpd_Domain + 6, static_cast<u32>(upright ? along : sombrero::kScrollThick));
}

void Scroller::render(Bus& b, u32 object, u32 msg) {
    const Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const bool disabled = (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0;
    const Rect box = gadget_box(b, object, info);
    if (r == nullptr || !b.ok()) {
        return;
    }
    const ScrollBar bar = bar_of(*r, box);
    const Part held = r->held;
    const bool only_track = b.r32(msg + gpr_Redraw) == GREDRAW_UPDATE;
    Painter painter(b, *intuition_, *graphics_, rp, draw_info);
    if (painter.ok()) {
        paint_scrollbar(painter.canvas(), bar, held, sombrero::State{false, disabled, false},
                        only_track);
    }
}

void Scroller::update(Bus& b, u32 object, u32 info, u32 how) {
    const u32 rp = info != 0 ? b.r32(info + gi_RastPort) : 0;
    if (!b.ok() || rp == 0 || !shown(object)) {
        return;
    }
    const u32 msg[] = {GM_RENDER, info, rp, how};
    boopsi().send(boopsi().class_of(object), object, msg, 4);
}

void Scroller::notify(Bus& b, u32 object, u32 info, bool interim) {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return;
    }
    if (r->task != 0 && r->signals != 0) {
        exec_->signal_task(r->task, r->signals);
    }
    const u32 pairs[] = {GA_ID, b.r16(object + gg_GadgetID), SCROLLER_Top, r->range.top};
    if (b.ok()) {
        boopsi().notify_attrs(object, pairs, 2, info, interim ? OPUF_INTERIM : 0);
    }
}

bool Scroller::move(Bus& b, u32 object, u32 info, u32 top, bool interim) {
    Record* r = records_.find(object);
    if (r == nullptr || std::min(top, r->range.most()) == r->range.top) {
        return false;
    }
    r->range.top = std::min(top, r->range.most());
    update(b, object, info, GREDRAW_UPDATE);
    notify(b, object, info, interim);
    return true;
}

bool Scroller::step(Bus& b, u32 object, u32 info, i64 by, bool interim) {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return false;
    }
    const i64 to = std::clamp<i64>(i64{r->range.top} + by, 0, r->range.most());
    return move(b, object, info, static_cast<u32>(to), interim);
}

// What the held part does once, while the pointer is on it.
void Scroller::repeat(Bus& b, u32 object, u32 info, i32 x, i32 y) {
    const Record* r = records_.find(object);
    if (r == nullptr || bar_of(*r, gadget_box(b, object, info)).hit(x, y) != r->held) {
        return;
    }
    const i64 page = std::max<i64>(1, i64{r->range.visible} - 1);
    switch (r->held) {
    case Part::Less:
        step(b, object, info, -i64{r->delta}, true);
        break;
    case Part::More:
        step(b, object, info, r->delta, true);
        break;
    case Part::Before:
        step(b, object, info, -page, true);
        break;
    case Part::After:
        step(b, object, info, page, true);
        break;
    default:
        break;
    }
}

u32 Scroller::go_active(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    Record* r = records_.find(object);
    const Rect box = gadget_box(b, object, in.info);
    if (r == nullptr || in.event == 0 || r->common.read_only ||
        (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0 || !b.ok()) {
        return GMR_NOREUSE;
    }
    const ScrollBar bar = bar_of(*r, box);
    const i32 x = box.x0 + in.x;
    const i32 y = box.y0 + in.y;
    r->held = bar.hit(x, y);
    r->grab = bar.along(x, y) - bar.knob_start();
    r->ticks = 0;
    if (r->held == Part::None) {
        return GMR_NOREUSE;
    }
    update(b, object, in.info, GREDRAW_REDRAW);
    repeat(b, object, in.info, x, y);
    return GMR_MEACTIVE;
}

u32 Scroller::input(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    Record* r = records_.find(object);
    if (r == nullptr || !b.ok()) {
        return GMR_NOREUSE;
    }
    const Rect box = gadget_box(b, object, in.info);
    const i32 x = box.x0 + in.x;
    const i32 y = box.y0 + in.y;
    if (in.tick()) {
        if (++r->ticks > kTicksBeforeRepeat) {
            repeat(b, object, in.info, x, y);
        }
        return GMR_MEACTIVE;
    }
    if (!in.pointer()) {
        return GMR_MEACTIVE;
    }
    if (r->held == Part::Knob) {
        const ScrollBar bar = bar_of(*r, box);
        move(b, object, in.info, bar.top_at(bar.along(x, y) - r->grab), true);
    }
    if (in.code != IECODE_RBUTTON && !in.released()) {
        return GMR_MEACTIVE;
    }
    notify(b, object, in.info, false);
    r = records_.find(object);
    if (r == nullptr) {
        return GMR_NOREUSE;
    }
    if (in.code == IECODE_RBUTTON) {
        return GMR_REUSE;
    }
    b.w32(b.r32(msg + gpi_Termination), r->range.top & 0xFFFF);
    return GMR_NOREUSE | GMR_VERIFY;
}

// A notch of the wheel is three arrow clicks, but no more than a quarter of
// what is seen.
u32 Scroller::wheel(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    const Record* r = records_.find(object);
    if (r == nullptr || !b.ok() || r->common.read_only ||
        (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0) {
        return GMR_REUSE;
    }
    const i32 turn = in.wheel_down() != 0 || r->upright ? in.wheel_down() : in.wheel_right();
    if (turn == 0) {
        return GMR_REUSE;
    }
    const i64 by = std::max<i64>(r->delta, std::min<i64>(i64{r->delta} * 3, r->range.visible / 4));
    step(b, object, in.info, turn * by, false);
    return GMR_NOREUSE;
}

}
