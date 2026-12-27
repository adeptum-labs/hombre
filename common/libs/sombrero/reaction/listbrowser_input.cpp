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

#include "../../intuition/intuition.hpp"
#include "../../intuition/intuition_lvo.hpp"
#include "input.hpp"
#include "listbrowser.hpp"

#include <algorithm>

// What the mouse and the keys do to listbrowser.gadget.

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::kNoRow;
using sombrero::ScrollBar;

namespace {

constexpr i32 kPad = 2;
constexpr i32 kAcross = 8;  // the pixels an arrow moves the rows sideways
constexpr i32 kNotch = 3;   // the rows a notch of the wheel moves them
constexpr u32 kMicros = 1000000;

bool within(const Rect& r, i32 x, i32 y) {
    return x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
}

i64 step_of(ScrollBar::Part part, i64 line, i64 page) {
    switch (part) {
    case ScrollBar::Part::Less:
        return -line;
    case ScrollBar::Part::More:
        return line;
    case ScrollBar::Part::Before:
        return -page;
    case ScrollBar::Part::After:
        return page;
    default:
        return 0;
    }
}

}

bool ListBrowser::double_click(u64 before, u64 now) {
    LibraryCall args;
    args.d[0] = static_cast<u32>(before / kMicros);
    args.d[1] = static_cast<u32>(before % kMicros);
    args.d[2] = static_cast<u32>(now / kMicros);
    args.d[3] = static_cast<u32>(now % kMicros);
    u32 result = 0;
    return exec_->call_library(intuition_->intuition_base(), intuition_lvo::DoubleClick, args,
                               result) &&
           result != 0;
}

void ListBrowser::show_change(Bus& b, u32 object, u32 info, const View::Change& change) {
    Record* r = records_.find(object);
    if (r == nullptr) {
        return;
    }
    if (change.scrolled) {
        scrolled(b, object, info, true);
    } else if (change.first != kNoRow) {
        r->first = change.first;
        r->last = change.last;
        update(b, object, info, GREDRAW_UPDATE);
    }
}

void ListBrowser::scrolled(Bus& b, u32 object, u32 info, bool interim) {
    update(b, object, info, GREDRAW_UPDATE);
    tell_bars(b, object, info, interim);
}

// --- pressing -----------------------------------------------------------------------------

u32 ListBrowser::go_active(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    Record* r = records_.find(object);
    if (r == nullptr || r->list == 0 || (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0 ||
        !b.ok()) {
        return GMR_NOREUSE;
    }
    fresh(*r);
    r->edits = false;
    if (in.event != 0) {
        r->focus = r->stays;
        const u32 result = press(b, object, msg);
        r = records_.find(object);
        if (r != nullptr && result != GMR_MEACTIVE) {
            r->focus = false;
        }
        return result;
    }
    if (const i32 node = std::exchange(r->edit_node, -1); node >= 0) {
        const u32 row = row_of_index(*r, static_cast<u32>(node));
        r->focus = r->stays;
        if (r->editable && row != kNoRow && r->edit_column >= 0 &&
            open_editor(b, object, msg, row, static_cast<u32>(r->edit_column))) {
            return GMR_MEACTIVE;
        }
        if (r = records_.find(object); r == nullptr || r->list == 0) {
            return GMR_NOREUSE;
        }
    }
    r->focus = true;
    if (r->view.current() >= r->rows.size() && !r->rows.empty()) {
        r->view.set_current(r->view.top());
    }
    update(b, object, in.info, GREDRAW_UPDATE);
    return GMR_MEACTIVE;
}

u32 ListBrowser::press(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    Record* const found = records_.find(object);
    if (found == nullptr) {
        return GMR_NOREUSE;
    }
    Record& r = *found;
    const Rect box = gadget_box(b, object, in.info);
    const Bars bars = lay(b, r, object, in.info);
    const i32 x = box.x0 + in.x;
    const i32 y = box.y0 + in.y;
    if (!b.ok()) {
        return GMR_NOREUSE;
    }
    r.event = 0;
    r.ticks = 0;
    for (const Bar which : {Bar::Upright, Bar::Level}) {
        const ScrollBar& bar = which == Bar::Upright ? bars.upright : bars.level;
        const ScrollBar::Part part = within(bar.box, x, y) ? bar.hit(x, y) : ScrollBar::Part::None;
        if (part != ScrollBar::Part::None) {
            r.held = Held::Bar;
            r.bar = which;
            r.part = part;
            r.grab = bar.along(x, y) - bar.knob_start();
            update(b, object, in.info, GREDRAW_UPDATE);
            repeat(b, object, in.info, x, y);
            return GMR_MEACTIVE;
        }
    }
    const View::Hit hit = r.view.hit(x, y);
    r.event_column = static_cast<i32>(hit.column);
    r.column = hit.column;
    switch (hit.part) {
    case View::Part::Line:
        r.held = Held::Line;
        return GMR_MEACTIVE;
    case View::Part::Title: {
        const bool sorts = hit.column < r.more.size() &&
                           ((r.more[hit.column].flags & CIF_SORTABLE) != 0 ||
                            r.more[hit.column].auto_sort);
        if (!r.title_clicks && !sorts) {
            return GMR_NOREUSE;
        }
        r.held = Held::Title;
        r.on = true;
        r.view.set_held_title(hit.column);
        update(b, object, in.info, GREDRAW_UPDATE);
        return GMR_MEACTIVE;
    }
    case View::Part::Row:
        return press_row(b, object, msg, hit);
    default:
        return GMR_NOREUSE;
    }
}

u32 ListBrowser::press_row(Bus& b, u32 object, u32 msg, const View::Hit& hit) {
    const Input in(b, msg);
    Record* r = records_.find(object);
    const u32 row = hit.row;
    const lb::Node n = store_.node(r->rows[row].node);
    if (!n || !b.ok()) {
        return GMR_NOREUSE;
    }
    const bool fixed = n.fixed() || r->common.read_only;
    if (hit.column == 0) {
        const Lead lead = lead_of(*r, n);
        const i32 x = hit.x - kPad;
        const bool on_check = lead.check >= 0 && x >= lead.check && x < lead.content;
        const bool on_mark = lead.mark >= 0 && x >= lead.mark && !on_check &&
                             x < (lead.check >= 0 ? lead.check : lead.content);
        if ((on_mark && (n.flags & LBFLG_HASCHILDREN) != 0) || (on_check && !fixed)) {
            turn(b, object, in.info, row, on_check);
            return finish(b, object, msg);
        }
    }
    if (fixed) {
        return GMR_NOREUSE;
    }
    const u64 now = u64{b.r32(in.event + ie_TimeStamp)} * kMicros +
                    b.r32(in.event + ie_TimeStamp + 4);
    const bool again = r->clicked == n.at;
    const bool twice = again && double_click(r->clicked_at, now);
    if (r = records_.find(object); r == nullptr || r->list == 0 || row >= r->rows.size()) {
        return GMR_NOREUSE;
    }
    // A third click begins anew.
    r->clicked = twice ? 0 : n.at;
    r->clicked_at = now;
    const bool same = again && r->clicked_column == hit.column;
    r->clicked_column = hit.column;
    r->held = Held::Rows;
    r->event = twice ? LBRE_DOUBLECLICK : LBRE_NORMAL;
    r->extends = r->multi && (r->persistent || (in.qualifier & kShiftKeys) != 0);
    r->on = !r->extends || !n.selected;
    const bool edits = same && r->editable && r->show_selected &&
                       (r->edit_trigger == LBET_DELAYEDSECOND
                            ? !twice && n.selected && !r->extends
                            : twice);
    if (!twice || !n.selected) {
        choose_row(b, object, in.info, row, r->extends);
    } else {
        move_cursor(b, object, in.info, row);
    }
    r = records_.find(object);
    if (edits && r != nullptr &&
        !open_editor(b, object, msg, row_of_node(*r, n.at), hit.column)) {
        if (r = records_.find(object); r != nullptr) {
            r->held = Held::Rows;
            r->edits = false;
        }
    }
    return records_.find(object) != nullptr ? GMR_MEACTIVE : GMR_NOREUSE;
}

void ListBrowser::move_cursor(Bus& b, u32 object, u32 info, u32 row) {
    Record* r = records_.find(object);
    const u32 from = r->view.current();
    r->view.set_current(row);
    if (r->focus && from != row) {
        r->first = std::min(from, row);
        r->last = std::max(from < r->rows.size() ? from : 0, row);
        update(b, object, info, GREDRAW_UPDATE);
    }
}

void ListBrowser::choose_row(Bus& b, u32 object, u32 info, u32 row, bool extend) {
    Record* r = records_.find(object);
    // A choice that cannot be seen goes as well, which core knows nothing of.
    const bool hides = r->multi && !extend && r->rows.size() != r->total;
    if (hides) {
        store_.select_all(r->list, false);
    }
    const u32 cursor = r->view.current();
    View::Change change = r->view.press(row, extend);
    if (r->focus && cursor != row && cursor < r->rows.size()) {
        // The frame round the cursor moves too.
        change.last = std::max({change.first != kNoRow ? change.last : 0, cursor, row});
        change.first = std::min({change.first, cursor, row});
    }
    r->selected = static_cast<i32>(r->rows[row].index);
    r->selected_node = r->rows[row].node;
    if (hides) {
        update(b, object, info, GREDRAW_UPDATE);
    } else {
        show_change(b, object, info, change);
    }
}

void ListBrowser::drag_rows(Bus& b, u32 object, u32 info, i32 x, i32 y) {
    Record* const found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    Record& r = *found;
    View& view = r.view;
    const Rect all = view.rows_box();
    const u32 from = view.current();
    if (!r.extends) {
        const View::Change change = view.drag(x, y);
        if (const u32 now = view.current(); now != from && now < r.rows.size()) {
            r.event = LBRE_NORMAL;
            r.selected = static_cast<i32>(r.rows[now].index);
            r.selected_node = r.rows[now].node;
        }
        show_change(b, object, info, change);
        return;
    }
    View::Change change;
    u32 row = kNoRow;
    if (y < all.y0) {
        change.scrolled = view.scroll_by(-1);
        row = view.top();
    } else if (y > all.y1) {
        change.scrolled = view.scroll_by(1);
        row = view.top() + view.shown() - 1;
    } else {
        row = view.hit(std::clamp(x, all.x0, all.x1), y).row;
    }
    if (row < r.rows.size() && row != from && from < r.rows.size()) {
        change.first = std::min(from, row);
        change.last = std::max(from, row);
        for (u32 i = change.first; i <= change.last; ++i) {
            if (const lb::Node n = store_.node(r.rows[i].node); n && !n.fixed()) {
                store_.set_selected(n.at, r.on);
            }
        }
        r.event = LBRE_NORMAL;
        view.set_current(row);
        r.selected = static_cast<i32>(r.rows[row].index);
        r.selected_node = r.rows[row].node;
    }
    show_change(b, object, info, change);
}

void ListBrowser::turn(Bus& b, u32 object, u32 info, u32 row, bool check) {
    Record* const found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    Record& r = *found;
    const lb::Node n = store_.node(r.rows[row].node);
    r.view.set_current(row);
    if (check) {
        store_.set_checked(n.at, !n.checked);
        r.event = n.checked ? LBRE_UNCHECKED : LBRE_CHECKED;
        // The cursor may have left another row.
        r.first = r.focus ? kNone : row;
        r.last = row;
        update(b, object, info, GREDRAW_UPDATE);
        return;
    }
    const bool open = (n.flags & LBFLG_SHOWCHILDREN) != 0;
    if (open) {
        store_.hide_children(n.at);
    } else {
        store_.show_children(n.at, 1);
    }
    r.event = open ? LBRE_HIDECHILDREN : LBRE_SHOWCHILDREN;
    r.stale = true;
    scrolled(b, object, info, false);
}

void ListBrowser::click_title(Bus& b, u32 object, u32 info, u32 column) {
    Record* r = records_.find(object);
    r->event = LBRE_TITLECLICK;
    if (column < r->more.size() && r->more[column].auto_sort) {
        const ColumnMore more = r->more[column];
        const bool again = r->sort_column == static_cast<i32>(column);
        const u32 direction = !again                                 ? more.direction
                              : more.direction == LBMSORT_REVERSE ? LBMSORT_FORWARD
                                                                  : LBMSORT_REVERSE;
        sort(object, column, direction, more.hook);
    }
    if (r = records_.find(object); r != nullptr) {
        r->view.set_held_title(kNoRow);
        update(b, object, info, GREDRAW_UPDATE);
    }
}

// --- holding and letting go ------------------------------------------------------------------

void ListBrowser::repeat(Bus& b, u32 object, u32 info, i32 x, i32 y) {
    Record* r = records_.find(object);
    if (r == nullptr || r->held != Held::Bar) {
        return;
    }
    const Bars bars = lay(b, *r, object, info);
    const ScrollBar& bar = r->bar == Bar::Upright ? bars.upright : bars.level;
    if (bar.hit(x, y) != r->part) {
        return;
    }
    const i64 page = std::max<i64>(1, i64{bar.range.visible} - 1);
    const bool upright = r->bar == Bar::Upright;
    const i64 by = step_of(r->part, upright ? 1 : kAcross, page);
    const i64 to = std::clamp<i64>(i64{bar.range.top} + by, 0, bar.range.most());
    if (by != 0 && (upright ? r->view.set_top(static_cast<u32>(to))
                            : r->view.set_left(static_cast<i32>(to)))) {
        scrolled(b, object, info, true);
    }
}

u32 ListBrowser::let_go(Bus& b, u32 object, u32 info, u32 result) {
    Record* r = records_.find(object);
    if (r == nullptr) {
        return GMR_NOREUSE;
    }
    const bool redraws = r->held == Held::Bar || r->held == Held::Title;
    r->held = Held::None;
    r->view.set_held_title(kNoRow);
    if (redraws) {
        update(b, object, info, GREDRAW_UPDATE);
        r = records_.find(object);
    }
    return r != nullptr && r->focus ? GMR_MEACTIVE : result;
}

u32 ListBrowser::finish(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    if (Record* r = records_.find(object); r != nullptr) {
        r->mouse_x = in.x;
        r->mouse_y = in.y;
    }
    const u32 result = let_go(b, object, in.info, GMR_NOREUSE | GMR_VERIFY);
    tell_choice(b, object, in.info);
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return GMR_NOREUSE;
    }
    if (result != GMR_MEACTIVE) {
        if (const u32 code = b.r32(msg + gpi_Termination); code != 0) {
            b.w32(code, static_cast<u32>(r->selected) & 0xFFFF);
        }
    }
    return result;
}

u32 ListBrowser::release(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    Record* r = records_.find(object);
    switch (r->held) {
    case Held::Bar:
        // The last word on where it is, though it may have been said.
        r->told[0] = kNone;
        tell_bars(b, object, in.info, false);
        return let_go(b, object, in.info, GMR_NOREUSE);
    case Held::Line:
        for (u32 i = 0; i < r->columns.size() && i <= r->column; ++i) {
            store_.note_width(r->column_info, i, r->columns[i].width);
        }
        r->event = LBRE_COLUMNADJUST;
        return finish(b, object, msg);
    case Held::Title: {
        const Rect box = gadget_box(b, object, in.info);
        const View::Hit hit = r->view.hit(box.x0 + in.x, box.y0 + in.y);
        const bool on = hit.part != View::Part::None && hit.part != View::Part::Row &&
                        hit.part != View::Part::Below && hit.column == r->column;
        if (!on) {
            return let_go(b, object, in.info, GMR_NOREUSE);
        }
        click_title(b, object, in.info, r->column);
        return finish(b, object, msg);
    }
    default:
        return finish(b, object, msg);
    }
}

u32 ListBrowser::input(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    Record* r = records_.find(object);
    if (r == nullptr || !b.ok() || r->list == 0) {
        return GMR_NOREUSE;
    }
    fresh(*r);
    const bool wheels =
        in.kind == IECLASS_RAWKEY && (in.wheel_down() != 0 || in.wheel_right() != 0);
    if (r->editor.object != 0 && !wheels) {
        return edit_input(b, object, msg);
    }
    if (std::exchange(r->edits, false) && !r->focus) {
        // The field it was active for was taken away.
        clean_up(b, object, in.info);
        return in.pointer() && in.code == IECODE_LBUTTON ? GMR_REUSE : GMR_NOREUSE;
    }
    if (in.kind == IECLASS_RAWKEY) {
        if (in.wheel_down() != 0 || in.wheel_right() != 0) {
            wheel(b, object, msg);
            return records_.find(object) != nullptr ? GMR_MEACTIVE : GMR_NOREUSE;
        }
        return r->focus && r->held == Held::None ? input_key(b, object, msg) : GMR_MEACTIVE;
    }
    const Rect box = gadget_box(b, object, in.info);
    const i32 x = box.x0 + in.x;
    const i32 y = box.y0 + in.y;
    if (in.tick()) {
        if (r->held == Held::Rows) {
            drag_rows(b, object, in.info, x, y);
        } else if (r->held == Held::Bar && ++r->ticks > kTicksBeforeRepeat) {
            repeat(b, object, in.info, x, y);
        }
        return records_.find(object) != nullptr ? GMR_MEACTIVE : GMR_NOREUSE;
    }
    if (!in.pointer()) {
        return GMR_MEACTIVE;
    }
    if (r->held == Held::None) {
        // The keys have it, and the mouse may use it or leave it.
        if (in.code == IECODE_LBUTTON && within(box, x, y)) {
            press(b, object, msg);
            r = records_.find(object);
            return r != nullptr ? GMR_MEACTIVE : GMR_NOREUSE;
        }
        return in.code == IECODE_LBUTTON || in.code == IECODE_RBUTTON ? GMR_REUSE : GMR_MEACTIVE;
    }
    if (in.code == IECODE_RBUTTON) {
        return let_go(b, object, in.info, GMR_REUSE);
    }
    switch (r->held) {
    case Held::Bar:
        if (r->part == ScrollBar::Part::Knob) {
            const Bars bars = lay(b, *r, object, in.info);
            const bool upright = r->bar == Bar::Upright;
            const ScrollBar& bar = upright ? bars.upright : bars.level;
            const u32 to = bar.top_at(bar.along(x, y) - r->grab);
            if (upright ? r->view.set_top(to) : r->view.set_left(static_cast<i32>(to))) {
                scrolled(b, object, in.info, true);
            }
        }
        break;
    case Held::Line:
        if (r->view.drag_column(r->column, x)) {
            for (u32 i = 0; i < r->columns.size() && i <= r->column; ++i) {
                r->columns[i].width = r->view.column(i).width;
                r->columns[i].weight = 0;
            }
            scrolled(b, object, in.info, true);
        }
        break;
    case Held::Title: {
        const View::Hit hit = r->view.hit(x, y);
        const bool on = y <= r->view.title_box().y1 && hit.part != View::Part::None &&
                        hit.column == r->column;
        if (on != r->on) {
            r->on = on;
            r->view.set_held_title(on ? r->column : kNoRow);
            update(b, object, in.info, GREDRAW_UPDATE);
        }
        break;
    }
    case Held::Rows:
        drag_rows(b, object, in.info, x, y);
        break;
    default:
        break;
    }
    if (r = records_.find(object); r == nullptr) {
        return GMR_NOREUSE;
    }
    return in.released() ? release(b, object, msg) : GMR_MEACTIVE;
}

// --- keys and wheel -----------------------------------------------------------------------------

u32 ListBrowser::input_key(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    Record* r = records_.find(object);
    View& view = r->view;
    if ((in.code & IECODE_UP_PREFIX) != 0) {
        return GMR_MEACTIVE;
    }
    const u32 count = r->rows.size();
    const u32 last = count - 1;
    const u32 at = std::min(view.current(), last);
    const u32 page = std::max(1u, view.shown());
    const bool shift = (in.qualifier & kShiftKeys) != 0;
    const bool far = (in.qualifier & (kControlKey | kAltKeys)) != 0;
    const lb::Node n = count != 0 ? store_.node(r->rows[at].node) : lb::Node{};
    const bool fixed = !n || n.fixed() || r->common.read_only;
    const bool parent = r->hierarchical && n && (n.flags & LBFLG_HASCHILDREN) != 0;
    const bool open = (n.flags & LBFLG_SHOWCHILDREN) != 0;
    u32 to = at;
    switch (in.code) {
    case kRawTab:
        return GMR_NOREUSE | (shift ? GMR_PREVACTIVE : GMR_NEXTACTIVE);
    case kRawEscape:
        return GMR_NOREUSE;
    case kRawUp:
        to = far ? 0 : at - std::min(at, shift ? page : 1);
        break;
    case kRawDown:
        to = far ? last : at + std::min(last - at, shift ? page : 1);
        break;
    case kRawPageUp:
        to = at - std::min(at, page);
        break;
    case kRawPageDown:
        to = at + std::min(last - at, page);
        break;
    case kRawHome:
        to = 0;
        break;
    case kRawEnd:
        to = last;
        break;
    case kRawLeft:
    case kRawRight: {
        const bool right = in.code == kRawRight;
        if (parent && open != right) {
            turn(b, object, in.info, at, false);
            return finish(b, object, msg);
        }
        if (view.set_left(view.left() + (right ? kAcross : -kAcross))) {
            scrolled(b, object, in.info, false);
        }
        return records_.find(object) != nullptr ? GMR_MEACTIVE : GMR_NOREUSE;
    }
    case kRawSpace:
    case kRawReturn:
    case kRawEnter: {
        const bool space = in.code == kRawSpace;
        if (space && n && n.check_box && !fixed) {
            turn(b, object, in.info, at, true);
        } else if (parent && fixed) {
            turn(b, object, in.info, at, false);
        } else if (fixed) {
            return GMR_MEACTIVE;
        } else {
            const bool extend = r->multi && (r->persistent || shift);
            r->event = space ? LBRE_NORMAL : LBRE_DOUBLECLICK;
            r->event_column = 0;
            if (space || !n.selected) {
                choose_row(b, object, in.info, at, extend);
            }
        }
        return finish(b, object, msg);
    }
    default:
        // Shift and its like are of no use alone.
        return r->stays || in.code >= 0x60 ? GMR_MEACTIVE : GMR_REUSE;
    }
    if (count == 0) {
        return GMR_MEACTIVE;
    }
    if (r->common.read_only) {
        // Without a choice to make, the keys move the view.
        to = in.code == kRawUp && !far ? view.top() - std::min(view.top(), shift ? page : 1)
             : in.code == kRawDown && !far ? view.top() + (shift ? page : 1)
                                           : to;
        if (view.set_top(to)) {
            view.set_current(view.top());
            scrolled(b, object, in.info, false);
        }
        return records_.find(object) != nullptr ? GMR_MEACTIVE : GMR_NOREUSE;
    }
    if (to == view.current()) {
        return GMR_MEACTIVE;
    }
    r->event = 0;
    if (view.show_row(to)) {
        view.set_current(to);
        scrolled(b, object, in.info, false);
    } else {
        move_cursor(b, object, in.info, to);
    }
    tell_choice(b, object, in.info);
    return records_.find(object) != nullptr ? GMR_MEACTIVE : GMR_NOREUSE;
}

u32 ListBrowser::wheel(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    Record* r = records_.find(object);
    if (r == nullptr || !b.ok() || r->list == 0 || !r->wheels ||
        (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0) {
        return GMR_REUSE;
    }
    const i32 down = in.wheel_down();
    const bool across = down == 0 || (in.qualifier & kShiftKeys) != 0;
    const i32 turn = down != 0 ? down : in.wheel_right();
    if (turn == 0) {
        return GMR_REUSE;
    }
    lay(b, *r, object, in.info);
    View& view = r->view;
    const i32 rows = std::clamp(static_cast<i32>(view.shown() / 4), 1, kNotch);
    if (across ? view.set_left(view.left() + turn * kNotch * kAcross)
               : view.scroll_by(turn * rows)) {
        scrolled(b, object, in.info, false);
    }
    return GMR_NOREUSE;
}

}
