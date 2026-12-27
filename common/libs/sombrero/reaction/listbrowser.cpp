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

#include "listbrowser.hpp"

#include "../../graphics/graphics.hpp"
#include "../../intuition/intuition.hpp"

#include <algorithm>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::kNoRow;

namespace {

constexpr u32 kDetached = 0xFFFFFFFF;
constexpr i32 kLineScroll = 8;  // LBP_SHIFTLEFT and LBP_SHIFTRIGHT
constexpr u32 kLeastRows = 3;
constexpr u32 kNominalRows = 8;
constexpr i32 kLeastWidth = 40;
constexpr i32 kNominalWidth = 160;
// What a title has round it, and a cell round its contents.
constexpr i32 kTitleExtra = 10;
constexpr i32 kSortExtra = 12;
constexpr i32 kCellExtra = 5;

i32 count_word(u32 data) { return static_cast<__INT16_TYPE__>(data & 0xFFFF); }

template <typename R>
bool R::* flag_of(u32 tag) {
    switch (tag) {
    case LISTBROWSER_MultiSelect:
        return &R::multi;
    case LISTBROWSER_PersistSelect:
        return &R::persistent;
    case LISTBROWSER_ShowSelected:
        return &R::show_selected;
    case LISTBROWSER_VertSeparators:
        return &R::separators;
    case LISTBROWSER_HorizSeparators:
        return &R::lines;
    case LISTBROWSER_Borderless:
        return &R::borderless;
    case LISTBROWSER_VerticalProp:
        return &R::upright_bar;
    case LISTBROWSER_HorizontalProp:
        return &R::level_bar;
    case LISTBROWSER_ColumnTitles:
        return &R::show_titles;
    case LISTBROWSER_TitleClickable:
        return &R::title_clicks;
    case LISTBROWSER_Hierarchical:
        return &R::hierarchical;
    case LISTBROWSER_WrapText:
        return &R::wraps;
    case LISTBROWSER_AutoWheel:
        return &R::wheels;
    case LISTBROWSER_StayActive:
        return &R::stays;
    case LISTBROWSER_Editable:
        return &R::editable;
    case LISTBROWSER_AutoFit:
        return &R::auto_fit;
    default:
        return nullptr;
    }
}

template <typename R>
u32 R::* pointer_of(u32 tag) {
    switch (tag) {
    case LISTBROWSER_EditTags:
        return &R::edit_tags;
    case LISTBROWSER_ShowImage:
        return &R::show_image;
    case LISTBROWSER_HideImage:
        return &R::hide_image;
    case LISTBROWSER_LeafImage:
        return &R::leaf_image;
    case LISTBROWSER_CheckImage:
        return &R::check_image;
    case LISTBROWSER_UncheckedImage:
        return &R::uncheck_image;
    default:
        return nullptr;
    }
}

}

u32 ListBrowser::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    ListBrowser& self = owner<ListBrowser>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    switch (method) {
    case OM_NEW:
        return self.make(b, cl, object, msg);
    case OM_SET:
    case OM_UPDATE: {
        const u32 info = b.r32(msg + 8);
        const u32 flags = b.r16(object + gg_Flags);
        const u32 count = boopsi.call_super(cl, object, msg);
        Changed changed = Changed::Nothing;
        const u32 own = self.set(b, object, b.r32(msg + 4), info, changed);
        if (self.records_.find(object) == nullptr || info == 0) {
            return count + own;
        }
        if (changed == Changed::All || b.r16(object + gg_Flags) != flags) {
            self.update(b, object, info, GREDRAW_REDRAW);
        } else if (changed == Changed::Rows) {
            self.update(b, object, info, GREDRAW_UPDATE);
        }
        self.tell_bars(b, object, info, false);
        return count + own;
    }
    case OM_GET: {
        u32 value = 0;
        Bus probe(*self.machine_);
        if (!self.get(probe, object, b.r32(msg + 4), value)) {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE:
        self.dispose(object);
        return boopsi.call_super(cl, object, msg);
    case GM_DOMAIN:
        self.domain(b, cl, object, msg);
        return b.ok() ? 1 : 0;
    case GM_LAYOUT:
        self.tell_bars(b, object, b.r32(msg + gpi_GInfo), false);
        return 0;
    case GM_RENDER:
        self.render(b, object, msg);
        return 0;
    case GM_HITTEST:
        return self.records_.find(object) != nullptr ? GMR_GADGETHIT : 0;
    case GM_GOACTIVE:
        return self.go_active(b, object, msg);
    case GM_HANDLEINPUT:
        return self.input(b, object, msg);
    case GM_GOINACTIVE:
        if (Record* r = self.records_.find(object); r != nullptr && r->editor.object != 0) {
            self.stop_editor(b, object, b.r32(msg + gpi_GInfo));
        }
        if (Record* r = self.records_.find(object); r != nullptr) {
            r->edits = false;
            const bool redraws = r->focus || r->held == Held::Bar || r->held == Held::Title;
            r->held = Held::None;
            r->focus = false;
            r->view.set_held_title(kNoRow);
            if (redraws) {
                self.update(b, object, b.r32(msg + gpi_GInfo), GREDRAW_UPDATE);
            }
        }
        return 0;
    case GM_HANDLESCROLL:
        return self.wheel(b, object, msg);
    case LBM_ADDNODE:
        return self.add_node(b, object, msg);
    case LBM_REMNODE:
        return self.remove_node(b, object, msg);
    case LBM_EDITNODE:
        return self.edit_node(b, object, msg);
    case LBM_SHOWCHILDREN:
        return self.show_generations(b, object, msg, true);
    case LBM_HIDECHILDREN:
        return self.show_generations(b, object, msg, false);
    case LBM_SORT: {
        const u32 info = b.r32(msg + lbm_GInfo);
        const bool sorted = self.sort(object, b.r32(msg + lbs_Column), b.r32(msg + lbs_Direction),
                                      b.r32(msg + lbs_CompareHook));
        if (sorted) {
            self.update(b, object, info, GREDRAW_UPDATE);
        }
        return sorted ? 1 : 0;
    }
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 ListBrowser::make(Bus& b, u32 cl, u32 object, u32 msg) {
    const u32 made = boopsi().call_super(cl, object, msg);
    if (made == 0) {
        return 0;
    }
    Record* const r = records_.add(made);
    if (r == nullptr) {
        boopsi().dispose_object(made);
        return 0;
    }
    r->owner = this;
    bind(*r);
    Changed ignored = Changed::Nothing;
    set(b, made, b.r32(msg + 4), 0, ignored);
    return made;
}

void ListBrowser::dispose(u32 object) {
    Record* const r = records_.find(object);
    const u32 font = r != nullptr ? r->common.font : 0;
    const Editor editor = r != nullptr ? std::exchange(r->editor, {}) : Editor{};
    records_.remove(object);
    gone(object);
    put_away(editor);
    if (font != 0) {
        graphics_->close_font(font);
    }
}

// --- the list ----------------------------------------------------------------------------

void ListBrowser::attach(Record& r, u32 labels) {
    if (r.list != 0) {
        fresh(r);
        r.want_top = r.want_top == kNone ? r.view.top() : r.want_top;
        if (const u32 row = r.view.current(); row < r.rows.size()) {
            r.want_cursor = r.rows[row].index;
        }
    }
    r.labels = labels;
    r.list = labels != kDetached ? labels : 0;
    r.held = r.held == Held::Rows ? Held::None : r.held;
    r.clicked = 0;
    read_rows(r);
}

void ListBrowser::read_rows(Record& r) {
    const u32 cursor = r.view.current();
    const u32 cursor_node = cursor < r.rows.size() ? r.rows[cursor].node : 0;
    r.stale = false;
    r.rows.clear();
    r.total = 0;
    r.selected_node = 0;
    // The generation of the nearest node above whose children are hidden.
    i32 closed = sombrero::kNoLimit;
    store_.each(r.list, [&](const lb::Node& n) {
        const u32 index = r.total++;
        const bool last_chosen = static_cast<i32>(index) == r.selected;
        if (!r.multi && n.selected != last_chosen) {
            store_.set_selected(n.at, last_chosen);
        }
        r.selected_node = last_chosen ? n.at : r.selected_node;
        if (r.hierarchical) {
            if (n.generation > closed) {
                return true;
            }
            closed = sombrero::kNoLimit;
            if ((n.flags & LBFLG_HIDDEN) != 0) {
                closed = n.generation;
                return true;
            }
            if ((n.flags & (LBFLG_HASCHILDREN | LBFLG_SHOWCHILDREN)) == LBFLG_HASCHILDREN) {
                closed = n.generation;
            }
        }
        return r.rows.push_back(Row{n.at, index});
    });
    if (cursor_node != 0) {
        r.view.set_current(row_of_node(r, cursor_node));
    }
    if (r.list != 0) {
        r.view.rows_changed();
    }
}

u32 ListBrowser::row_of_index(const Record& r, u32 index) {
    const Row* const at = std::lower_bound(r.rows.begin(), r.rows.end(), index,
                                           [](const Row& row, u32 i) { return row.index < i; });
    return at != r.rows.end() && at->index == index ? static_cast<u32>(at - r.rows.begin())
                                                    : kNoRow;
}

u32 ListBrowser::row_of_node(const Record& r, u32 node) {
    // Most often it is the last one, to which others are added.
    for (u32 i = r.rows.size(); i > 0; --i) {
        if (r.rows[i - 1].node == node) {
            return i - 1;
        }
    }
    return kNoRow;
}

u32 ListBrowser::node_of_index(const Record& r, u32 index) const {
    if (const u32 row = row_of_index(r, index); row != kNoRow) {
        return r.rows[row].node;
    }
    u32 found = 0;
    u32 left = index;
    if (r.hierarchical) {
        store_.each(r.list, [&](const lb::Node& n) {
            found = left == 0 ? n.at : 0;
            return left-- != 0;
        });
    }
    return found;
}

u32 ListBrowser::index_of_node(const Record& r, u32 node) const {
    if (const u32 row = row_of_node(r, node); row != kNoRow) {
        return r.rows[row].index;
    }
    u32 index = 0;
    bool found = false;
    if (r.hierarchical) {
        store_.each(r.list, [&](const lb::Node& n) {
            found = n.at == node;
            index += found ? 0 : 1;
            return !found;
        });
    }
    return found ? index : kNone;
}

bool ListBrowser::holds(const Record& r, u32 node) const {
    return node != 0 && r.list != 0 && index_of_node(r, node) != kNone && store_.node(node);
}

void ListBrowser::choose_index(Record& r, i32 index) {
    if (!r.multi && r.selected_node != 0) {
        store_.set_selected(r.selected_node, false);
    }
    r.selected = index < 0 ? -1 : index;
    r.selected_node = index >= 0 && r.list != 0 ? node_of_index(r, static_cast<u32>(index)) : 0;
    if (r.selected_node != 0) {
        store_.set_selected(r.selected_node, true);
        if (const u32 row = row_of_index(r, static_cast<u32>(index)); row != kNoRow) {
            r.view.set_current(row);
        }
    }
}

u32 ListBrowser::count_selected(const Record& r) const {
    u32 count = 0;
    store_.each(r.list, [&](const lb::Node& n) {
        count += n.selected ? 1 : 0;
        return true;
    });
    return count;
}

// --- columns --------------------------------------------------------------------------------

void ListBrowser::read_columns(Record& r, u32 info) {
    r.column_info = info;
    NothrowArray<sombrero::Column> columns;
    NothrowArray<ColumnMore> more;
    sombrero::Chars titles;
    const u32 count = store_.count_columns(info);
    u32 length = 0;
    bool good = columns.reserve(count) && more.reserve(count);
    // The titles stay the program's, and it may change them: they are read
    // twice, first for their length.
    u8* to = nullptr;
    for (u32 pass = 0; pass < 2 && good; ++pass) {
        u32 at = 0;
        for (u32 i = 0; i < count; ++i) {
            lb::Store::ColumnInfo from;
            sombrero::Chars title;
            Bus b(*machine_);
            if (!store_.column(info, i, from)) {
                break;
            }
            (void)read_text(b, from.title, title);
            if (pass == 0) {
                length += title.size();
                continue;
            }
            const u32 shown = std::min(title.size(), length - at);
            std::copy(title.data(), title.data() + shown, to + at);
            const bool fixed = (from.flags & CIF_FIXED) != 0;
            sombrero::Column c;
            c.weight = fixed ? 0 : static_cast<u32>(std::max(0, from.width));
            c.width = fixed ? std::max(0, from.width) : 0;
            c.title = to + at;
            c.title_length = shown;
            c.title_align = (from.flags & CIF_RIGHT) != 0    ? sombrero::Align::End
                            : (from.flags & CIF_CENTER) != 0 ? sombrero::Align::Centre
                                                             : sombrero::Align::Start;
            c.draggable = (from.flags & CIF_DRAGGABLE) != 0;
            (void)columns.push_back(c);
            (void)more.push_back(
                ColumnMore{from.flags, from.direction, from.hook, from.auto_sort, from.arrow});
            at += shown;
        }
        good = pass == 1 || length == 0 || titles.start(length, to);
        static u8 none = 0;
        to = to == nullptr ? &none : to;
    }
    if (!good) {
        columns.clear();
        more.clear();
    }
    r.columns = std::move(columns);
    r.more = std::move(more);
    r.titles = std::move(titles);
    show_columns(r);
}

void ListBrowser::show_columns(Record& r) {
    for (u32 i = 0; i < r.columns.size(); ++i) {
        sombrero::Column& c = r.columns[i];
        const ColumnMore& more = r.more[i];
        c.line = r.separators && i + 1 < r.columns.size() && (more.flags & CIF_NOSEPARATORS) == 0;
        c.sorted = !more.arrow || r.sort_column != static_cast<i32>(i) ? sombrero::Sorted::No
                   : more.direction == LBMSORT_REVERSE                 ? sombrero::Sorted::Up
                                                                       : sombrero::Sorted::Down;
    }
    (void)r.view.set_columns(r.columns.begin(), r.columns.size());
}

// Makes each column as wide as the widest of its cells and its title.
void ListBrowser::fit_columns(Record& r) {
    const u32 count = r.columns.size();
    for (u32 i = 0; i < count; ++i) {
        sombrero::Column& c = r.columns[i];
        c.weight = 0;
        const u32 title = graphics_->text_width(r.font.id, c.title, c.title_length);
        c.width = r.show_titles ? static_cast<i32>(title) + kTitleExtra +
                                      (r.more[i].arrow ? kSortExtra : 0)
                                : 1;
    }
    store_.each(r.list, [&](const lb::Node& n) {
        for (u32 i = 0; i < std::min(count, n.columns); ++i) {
            const i32 width = width_of_cell(r, store_.cell(n, i)) + kCellExtra +
                              (i == 0 ? lead_of(r, n).content : 0);
            r.columns[i].width = std::max(r.columns[i].width, width);
        }
        return true;
    });
    if (count != 0) {
        // The last one takes what is left of a wider view.
        r.columns[count - 1].weight = 100;
        r.columns[count - 1].least = r.columns[count - 1].width;
    }
    show_columns(r);
}

// --- attributes ----------------------------------------------------------------------------

u32 ListBrowser::set(Bus& b, u32 object, u32 list, u32 info, Changed& changed) {
    u32 count = 0;
    u32 labels = kNone;
    u32 columns = kNone;
    u32 position = 0;
    i32 choose = -1;
    bool attaches = false;
    bool describes = false;
    bool chooses = false;
    bool rereads = false;
    bool sorts = false;
    u32 choose_node = 0;
    const auto change = [&changed](Changed how) { changed = std::max(changed, how); };
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        Record* r = records_.find(object);
        if (r == nullptr) {
            return count;
        }
        if (bool Record::* const flag = flag_of<Record>(t.tag); flag != nullptr) {
            r->*flag = t.data != 0;
            rereads |= t.tag == LISTBROWSER_Hierarchical || t.tag == LISTBROWSER_MultiSelect;
            describes |= t.tag == LISTBROWSER_VertSeparators;
            r->fit |= t.tag == LISTBROWSER_AutoFit && t.data != 0;
            change(Changed::All);
            continue;
        }
        if (u32 Record::* const pointer = pointer_of<Record>(t.tag); pointer != nullptr) {
            r->*pointer = t.data;
            change(Changed::Rows);
            continue;
        }
        const i32 number = static_cast<i32>(t.data);
        switch (t.tag) {
        case LISTBROWSER_Labels:
            labels = t.data;
            attaches = true;
            break;
        case LISTBROWSER_ColumnInfo:
            columns = t.data;
            describes = true;
            change(Changed::All);
            break;
        case LISTBROWSER_EditColumn:
            r->edit_column = count_word(t.data);
            break;
        case LISTBROWSER_EditTrigger:
            r->edit_trigger = t.data;
            break;
        case LISTBROWSER_EditNode:
            r->edit_node = number;
            [[fallthrough]];
        case LISTBROWSER_Selected:
            choose = number;
            choose_node = 0;
            chooses = true;
            change(Changed::Rows);
            break;
        case LISTBROWSER_SelectedNode:
            choose = -1;
            choose_node = t.data;
            chooses = true;
            change(Changed::Rows);
            break;
        case LISTBROWSER_Top:
        case LISTBROWSER_VPropTop:
            r->want_top = static_cast<u32>(std::max(0, number));
            change(Changed::Rows);
            break;
        case LISTBROWSER_MakeVisible:
        case LISTBROWSER_Bottom:
            r->want_visible = number >= 0 ? t.data : kNone;
            change(Changed::Rows);
            break;
        case LISTBROWSER_MakeNodeVisible:
            r->want_visible = index_of_node(*r, t.data);
            change(Changed::Rows);
            break;
        case LISTBROWSER_CursorSelect:
            r->want_cursor = t.data;
            change(Changed::Rows);
            break;
        case LISTBROWSER_Left:
        case LISTBROWSER_HPropTop:
            r->want_left = std::max(0, number);
            change(Changed::Rows);
            break;
        case LISTBROWSER_Position:
            position = t.data;
            change(Changed::Rows);
            break;
        case LISTBROWSER_VirtualWidth:
            r->virtual_width = std::max(0, count_word(t.data));
            change(Changed::All);
            break;
        case LISTBROWSER_Spacing:
            r->spacing = std::max(0, count_word(t.data));
            change(Changed::All);
            break;
        case LISTBROWSER_MinVisible:
            r->least_rows = std::min(t.data, 0x7FFFu);
            break;
        case LISTBROWSER_Striping:
            r->striped = (t.data & LBS_ROWS) != 0;
            change(Changed::All);
            break;
        case LISTBROWSER_SortColumn:
            r->sort_column = count_word(t.data);
            describes = true;
            sorts = true;
            change(Changed::All);
            break;
        default:
            --count;
            if (r->common.set(b, t, font)) {
                change(Changed::All);
            }
            break;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    Record* r = records_.find(object);
    if (r == nullptr) {
        return count;
    }
    if (describes) {
        if (columns != kNone) {
            read_columns(*r, columns);
            r->fit |= r->auto_fit;
        } else {
            show_columns(*r);
        }
    }
    if (attaches) {
        drop_editor(object);
        if (r = records_.find(object); r == nullptr) {
            return count;
        }
        attach(*r, labels);
        // A list that is taken off for a while stays on display.
        change(r->list != 0 ? Changed::Rows : Changed::Nothing);
        sorts = true;
    } else if (rereads) {
        r->stale = true;
        fresh(*r);
    }
    if (chooses) {
        fresh(*r);
        choose_index(*r, choose_node != 0 ? static_cast<i32>(index_of_node(*r, choose_node))
                                          : choose);
    }
    if (position != 0) {
        lay(b, *r, object, info);
        move_to(*r, position);
    }
    const u32 by = static_cast<u32>(r->sort_column);
    if (sorts && r->list != 0 && r->sort_column >= 0 && by < r->more.size() &&
        r->more[by].auto_sort) {
        sort(object, by, r->more[by].direction, r->more[by].hook);
    }
    return count;
}

void ListBrowser::move_to(Record& r, u32 position) {
    View& view = r.view;
    const i32 page = static_cast<i32>(std::max(1u, view.shown()));
    const i32 wide = std::max(1, width_of(view.box()));
    switch (position) {
    case LBP_LINEUP:
        view.scroll_by(-1);
        break;
    case LBP_LINEDOWN:
        view.scroll_by(1);
        break;
    case LBP_PAGEUP:
        view.scroll_by(-page);
        break;
    case LBP_PAGEDOWN:
        view.scroll_by(page);
        break;
    case LBP_TOP:
        view.set_top(0);
        break;
    case LBP_BOTTOM:
        view.set_top(kNoRow - 1);
        break;
    case LBP_SHIFTLEFT:
        view.set_left(view.left() - kLineScroll);
        break;
    case LBP_SHIFTRIGHT:
        view.set_left(view.left() + kLineScroll);
        break;
    case LBP_LEFTEDGE:
        view.set_left(0);
        break;
    case LBP_RIGHTEDGE:
        view.set_left(view.content_width());
        break;
    case LBP_PAGELEFT:
        view.set_left(view.left() - wide);
        break;
    case LBP_PAGERIGHT:
        view.set_left(view.left() + wide);
        break;
    default:
        break;
    }
}

bool ListBrowser::get(Bus&, u32 object, u32 attr, u32& value) {
    Record* const found = records_.find(object);
    if (found == nullptr) {
        return false;
    }
    Record& r = *found;
    if (bool Record::* const flag = flag_of<Record>(attr); flag != nullptr) {
        value = r.*flag ? 1 : 0;
        return true;
    }
    if (u32 Record::* const pointer = pointer_of<Record>(attr); pointer != nullptr) {
        value = r.*pointer;
        return true;
    }
    fresh(r);
    const View& view = r.view;
    const u32 cursor = view.current();
    switch (attr) {
    case LISTBROWSER_Labels:
        value = r.labels;
        return true;
    case LISTBROWSER_ColumnInfo:
        value = r.column_info;
        return true;
    case LISTBROWSER_Selected:
        value = static_cast<u32>(r.selected);
        return true;
    case LISTBROWSER_SelectedNode:
        value = r.selected_node;
        return true;
    case LISTBROWSER_NumSelected:
        value = count_selected(r);
        return true;
    case LISTBROWSER_Top:
    case LISTBROWSER_VPropTop:
        value = r.want_top != kNone ? r.want_top : view.top();
        return true;
    case LISTBROWSER_VPropTotal:
        value = r.rows.size();
        return true;
    case LISTBROWSER_VPropVisible:
        value = r.list != 0 ? view.shown() : 0;
        return true;
    case LISTBROWSER_Bottom:
        value = r.rows.empty() || r.list == 0 ? 0 : view.top() + view.shown() - 1;
        return true;
    case LISTBROWSER_Left:
    case LISTBROWSER_HPropTop:
        value = static_cast<u32>(r.want_left >= 0 ? r.want_left : view.left());
        return true;
    case LISTBROWSER_HPropTotal:
        value = static_cast<u32>(view.content_width());
        return true;
    case LISTBROWSER_HPropVisible:
        value = static_cast<u32>(std::max(0, width_of(view.box())));
        return true;
    case LISTBROWSER_VirtualWidth:
        value = static_cast<u32>(r.auto_fit ? view.content_width() : r.virtual_width);
        return true;
    case LISTBROWSER_TotalNodes:
        value = r.total;
        return true;
    case LISTBROWSER_TotalVisibleNodes:
        value = r.rows.size();
        return true;
    case LISTBROWSER_CursorSelect:
        value = r.want_cursor != kNone    ? r.want_cursor
                : cursor < r.rows.size() ? r.rows[cursor].index
                                         : 0;
        return true;
    case LISTBROWSER_CursorNode:
        value = cursor < r.rows.size() ? r.rows[cursor].node : 0;
        return true;
    case LISTBROWSER_RelEvent:
        value = r.event;
        return true;
    case LISTBROWSER_RelColumn:
        value = static_cast<u32>(r.event_column);
        return true;
    case LISTBROWSER_EditTrigger:
        value = r.edit_trigger;
        return true;
    case LISTBROWSER_MouseX:
        value = static_cast<u32>(r.mouse_x);
        return true;
    case LISTBROWSER_MouseY:
        value = static_cast<u32>(r.mouse_y);
        return true;
    case LISTBROWSER_Spacing:
        value = static_cast<u32>(r.spacing);
        return true;
    case LISTBROWSER_MinVisible:
        value = r.least_rows;
        return true;
    case LISTBROWSER_Striping:
        value = r.striped ? LBS_ROWS : LBS_NONE;
        return true;
    case LISTBROWSER_SortColumn:
        value = static_cast<u32>(r.sort_column);
        return true;
    case GA_ReadOnly:
        value = r.common.read_only ? 1 : 0;
        return true;
    case GA_TextAttr:
        value = r.common.text_attr;
        return true;
    default:
        return false;
    }
}

void ListBrowser::domain(Bus& b, u32 cl, u32 object, u32 msg) {
    const Record* r = object != cl ? records_.find(object) : nullptr;
    const u32 info = b.r32(msg + gpi_GInfo);
    u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    if (draw_info == 0) {
        draw_info = tags::data(b, GA_DrawInfo, b.r32(msg + gpd_Attrs), 0);
    }
    const sombrero::Font font =
        font_of(b, *graphics_, r != nullptr ? r->common.font : 0, draw_info);
    const u32 which = b.r32(msg + gpd_Which);
    const bool most = which == GDOMAIN_MAXIMUM;
    const bool nominal = which == GDOMAIN_NOMINAL;
    const u32 least = r != nullptr && r->least_rows != 0 ? r->least_rows : kLeastRows;
    const i32 row = font.height + (r != nullptr ? r->spacing + (r->lines ? 1 : 0) : 0);
    const bool titled = r != nullptr && r->show_titles;
    const bool upright = r == nullptr || r->upright_bar;
    const bool level = r != nullptr && r->level_bar;
    const sombrero::Edges edges = frame_edges(
        r != nullptr && r->borderless ? sombrero::Frame::None : sombrero::Frame::Field);
    const i64 rows = nominal ? std::max(least, kNominalRows) : least;
    i64 height = rows * row + (titled ? font.height + 4 : 0) + edges.top + edges.bottom +
                 (level ? sombrero::kScrollThick : 0);
    if (upright) {
        height = std::max<i64>(height, 4 * sombrero::kScrollLeast);
    }
    const i32 width = (nominal ? kNominalWidth : kLeastWidth) + edges.left + edges.right +
                      (upright ? sombrero::kScrollThick : 0);
    b.w32(msg + gpd_Domain, 0);
    b.w16(msg + gpd_Domain + 4, static_cast<u32>(most ? sombrero::kNoLimit : width));
    b.w16(msg + gpd_Domain + 6,
          static_cast<u32>(most ? sombrero::kNoLimit : std::min<i64>(height, sombrero::kNoLimit)));
}

// --- single nodes ----------------------------------------------------------------------------

u32 ListBrowser::add_node(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    const u32 info = b.r32(msg + lbm_GInfo);
    const u32 before = b.r32(msg + lbm_Node);
    const u32 attrs = b.r32(msg + lbm_NodeAttrs);
    if (r == nullptr || r->list == 0 || !b.ok() || (before != 0 && !store_.node(before))) {
        return 0;
    }
    const u32 node = store_.make_node(std::max(1u, r->columns.size()), attrs);
    r = records_.find(object);
    // A patch of exec's functions may have taken either away meanwhile.
    if (node == 0 || r == nullptr || r->list == 0 || (before != 0 && !store_.node(before))) {
        store_.free_node(node);
        return 0;
    }
    const u32 at = before != 0 ? before : r->list;
    const u32 after = b.r32(at);
    b.w32(node, after);
    b.w32(node + LN_PRED, at);
    b.w32(after + LN_PRED, node);
    b.w32(at, node);
    const u32 row = before != 0 ? row_of_node(*r, before) : kNoRow;
    if (r->hierarchical || r->stale || !b.ok() || (before != 0 && row == kNoRow)) {
        r->stale = true;
    } else {
        const u32 to = before != 0 ? row + 1 : 0;
        r->stale = !r->rows.insert(to, Row{node, to});
        for (u32 i = to + 1; i < r->rows.size(); ++i) {
            ++r->rows[i].index;
        }
        ++r->total;
        r->selected += r->selected >= static_cast<i32>(to) ? 1 : 0;
        if (const u32 cursor = r->view.current(); cursor != kNoRow && cursor >= to) {
            r->view.set_current(cursor + 1);
        }
    }
    if (info != 0) {
        update(b, object, info, GREDRAW_UPDATE);
        tell_bars(b, object, info, false);
    }
    return node;
}

u32 ListBrowser::remove_node(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    const u32 info = b.r32(msg + lbm_GInfo);
    const u32 node = b.r32(msg + lbm_Node);
    if (r != nullptr && r->editor.object != 0 && r->editor.node == node) {
        drop_editor(object);
        r = records_.find(object);
    }
    if (r != nullptr) {
        fresh(*r);
    }
    if (r == nullptr || !b.ok() || !holds(*r, node)) {
        return 0;
    }
    const u32 row = row_of_node(*r, node);
    const i32 index = static_cast<i32>(index_of_node(*r, node));
    const u32 after = b.r32(node);
    const u32 before = b.r32(node + LN_PRED);
    b.w32(before, after);
    b.w32(after + LN_PRED, before);
    if (index == r->selected) {
        r->selected = -1;
        r->selected_node = 0;
    }
    r->selected -= r->selected > index ? 1 : 0;
    r->clicked = r->clicked == node ? 0 : r->clicked;
    if (r->hierarchical || row == kNoRow) {
        r->stale = true;
    } else {
        r->rows.erase(row);
        for (u32 i = row; i < r->rows.size(); ++i) {
            --r->rows[i].index;
        }
        --r->total;
        if (const u32 cursor = r->view.current(); cursor != kNoRow && cursor > row) {
            r->view.set_current(cursor - 1);
        }
        r->view.rows_changed();
    }
    store_.free_node(node);
    if (info != 0) {
        update(b, object, info, GREDRAW_UPDATE);
        tell_bars(b, object, info, false);
    }
    return 1;
}

u32 ListBrowser::edit_node(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    const u32 info = b.r32(msg + lbm_GInfo);
    const u32 node = b.r32(msg + lbm_Node);
    if (r != nullptr) {
        fresh(*r);
    }
    if (r == nullptr || !b.ok() || !holds(*r, node)) {
        return 0;
    }
    store_.set_node(node, b.r32(msg + lbm_NodeAttrs));
    if (r = records_.find(object); r == nullptr) {
        return 1;
    }
    r->stale = r->hierarchical;
    if (info != 0) {
        update(b, object, info, GREDRAW_UPDATE);
        tell_bars(b, object, info, false);
    }
    return 1;
}

u32 ListBrowser::show_generations(Bus& b, u32 object, u32 msg, bool show) {
    Record* r = records_.find(object);
    const u32 info = b.r32(msg + lbm_GInfo);
    const u32 node = b.r32(msg + lbm_Node);
    const i32 depth = word(b, msg + lbm_Depth);
    if (r == nullptr || !b.ok() || r->list == 0 || (node != 0 && !holds(*r, node))) {
        return 0;
    }
    if (show) {
        store_.show_children(node, depth, r->list);
    } else {
        store_.hide_children(node, r->list);
    }
    r->stale = true;
    if (info != 0) {
        update(b, object, info, GREDRAW_UPDATE);
        tell_bars(b, object, info, false);
    }
    return 1;
}

// --- telling ---------------------------------------------------------------------------------

void ListBrowser::tell_bars(Bus& b, u32 object, u32 info, bool interim) {
    Record* r = records_.find(object);
    if (r == nullptr || r->list == 0 || info == 0) {
        return;
    }
    const Bars bars = lay(b, *r, object, info);
    const sombrero::ScrollRange& v = bars.upright.range;
    const sombrero::ScrollRange& h = bars.level.range;
    const u32 now[] = {v.top, v.visible, v.total, h.top, h.visible, h.total};
    if (!b.ok() || std::equal(now, now + std::size(now), r->told)) {
        return;
    }
    std::copy(now, now + std::size(now), r->told);
    const u32 pairs[] = {GA_ID,
                         b.r16(object + gg_GadgetID),
                         LISTBROWSER_Top,
                         v.top,
                         LISTBROWSER_VPropTop,
                         v.top,
                         LISTBROWSER_VPropVisible,
                         v.visible,
                         LISTBROWSER_VPropTotal,
                         v.total,
                         LISTBROWSER_HPropTop,
                         h.top,
                         LISTBROWSER_HPropVisible,
                         h.visible,
                         LISTBROWSER_HPropTotal,
                         h.total};
    boopsi().notify_attrs(object, pairs, 8, info, interim ? OPUF_INTERIM : 0);
}

void ListBrowser::tell_choice(Bus& b, u32 object, u32 info) {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return;
    }
    const u32 cursor = r->view.current();
    const Row at = cursor < r->rows.size() ? r->rows[cursor] : Row{};
    const u32 pairs[] = {GA_ID,
                         b.r16(object + gg_GadgetID),
                         LISTBROWSER_Selected,
                         static_cast<u32>(r->selected),
                         LISTBROWSER_SelectedNode,
                         r->selected_node,
                         LISTBROWSER_NumSelected,
                         r->multi ? count_selected(*r) : r->selected_node != 0 ? 1u : 0u,
                         LISTBROWSER_CursorSelect,
                         at.index,
                         LISTBROWSER_CursorNode,
                         at.node,
                         LISTBROWSER_RelEvent,
                         r->event,
                         LISTBROWSER_RelColumn,
                         static_cast<u32>(r->event_column)};
    if (b.ok()) {
        boopsi().notify_attrs(object, pairs, 8, info, 0);
    }
}

}
