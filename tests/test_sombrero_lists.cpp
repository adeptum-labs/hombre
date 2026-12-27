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
#include "libs/sombrero/core/listview.hpp"
#include "libs/sombrero/core/popup.hpp"
#include "sombrero_picture.hpp"

#include <memory>

using namespace sombrero_test;

namespace {

struct Rows {
    struct Row {
        std::string text;
        u32 flags = 0;
        i32 height = 0;
    };
    std::vector<Row> rows;
    std::string last;
    i32 calls_left = -1;  // the source goes away after so many

    static Rows& of(void* ctx) { return *static_cast<Rows*>(ctx); }
    bool alive() { return calls_left < 0 || calls_left-- > 0; }

    ListSource source() {
        ListSource s;
        s.ctx = this;
        s.rows = [](void* ctx) { return static_cast<u32>(of(ctx).rows.size()); };
        s.flags = [](void* ctx, u32 row, u32& flags) {
            flags = of(ctx).rows[row].flags;
            return of(ctx).alive();
        };
        s.cell = [](void* ctx, u32 row, u32 column, Cell& cell) {
            Rows& self = of(ctx);
            self.last = self.rows[row].text + (column == 0 ? "" : std::to_string(column));
            cell.chars = chars(self.last.c_str());
            cell.length = static_cast<u32>(self.last.size());
            return self.alive();
        };
        s.choose = [](void* ctx, u32 row, bool on) {
            u32& flags = of(ctx).rows[row].flags;
            flags = on ? flags | kRowChosen : flags & ~u32{kRowChosen};
            return of(ctx).alive();
        };
        return s;
    }

    std::string chosen() const {
        std::string out;
        for (const Row& row : rows) {
            out += (row.flags & kRowChosen) != 0 ? 'X' : '.';
        }
        return out;
    }
};

Rows make_rows(u32 count) {
    Rows out;
    for (u32 i = 0; i < count; ++i) {
        out.rows.push_back({std::string("r") + std::to_string(i)});
    }
    return out;
}

ListView make_view(Rows& rows, const Rect& box) {
    ListView view;
    view.set_source(rows.source());
    view.set_row_height(10);
    view.set_box(box);
    return view;
}

void test_scrolling() {
    Rows rows = make_rows(20);
    ListView view = make_view(rows, Rect{0, 0, 99, 54});
    CHECK_EQ(view.shown(), 5u);
    CHECK_EQ(view.last_top(), 15u);
    CHECK(view.set_top(100));
    CHECK_EQ(view.top(), 15u);
    CHECK(!view.scroll_by(3));
    CHECK(view.scroll_by(-100));
    CHECK_EQ(view.top(), 0u);
    CHECK(view.show_row(7));
    CHECK_EQ(view.top(), 3u);
    CHECK(!view.show_row(5));
    CHECK(view.show_row(1));
    CHECK_EQ(view.top(), 1u);
    CHECK(!view.show_row(20));
    view.set_top(15);
    rows.rows.resize(6);
    view.set_current(12);
    view.rows_changed();
    CHECK_EQ(view.top(), 1u);
    CHECK_EQ(view.current(), 5u);
    rows.rows.clear();
    view.rows_changed();
    CHECK_EQ(view.top(), 0u);
    CHECK_EQ(view.shown(), 0u);
    CHECK_EQ(view.current(), kNoRow);
}

void test_rows_of_different_heights() {
    Rows rows = make_rows(6);
    for (u32 i = 0; i < 6; ++i) {
        rows.rows[i].height = i % 2 == 0 ? 10 : 25;
    }
    ListSource source = rows.source();
    source.height = [](void* ctx, u32 row) { return Rows::of(ctx).rows[row].height; };
    ListView view;
    view.set_source(source);
    view.set_box(Rect{0, 0, 99, 49});
    CHECK_EQ(view.shown(), 3u);
    CHECK_EQ(view.last_top(), 4u);
    CHECK_EQ(view.hit(5, 34).row, 1u);
    CHECK_EQ(view.hit(5, 35).row, 2u);
    CHECK(view.show_row(3));
    CHECK_EQ(view.top(), 2u);
    CHECK_EQ(view.row_box(3).y0, 10);
    CHECK_EQ(view.row_box(3).y1, 34);
}

void test_columns_and_hits() {
    Rows rows = make_rows(3);
    ListView view = make_view(rows, Rect{10, 10, 109, 59});
    Column first;
    first.weight = 0;
    first.width = 40;
    first.draggable = true;
    first.title = chars("Name");
    first.title_length = 4;
    const Column three[] = {first, Column{}, Column{}};
    CHECK(view.set_columns(three, 3));
    view.set_titles(true);
    CHECK_EQ(view.column(1).x0, 40);
    CHECK_EQ(view.column(2).x1, 99);
    CHECK_EQ(view.title_height(), 12);
    CHECK(view.hit(20, 12).part == ListView::Part::Title);
    CHECK(view.hit(50, 12).part == ListView::Part::Line);
    const ListView::Hit hit = view.hit(85, 35);
    CHECK(hit.part == ListView::Part::Row);
    CHECK_EQ(hit.row, 1u);
    CHECK_EQ(hit.column, 2u);
    CHECK_EQ(hit.x, 5);
    CHECK_EQ(hit.y, 3);
    CHECK(view.hit(85, 55).part == ListView::Part::Below);
    CHECK(view.hit(9, 35).part == ListView::Part::None);
    CHECK_EQ(view.cell_box(0, 1).x0, 50);
    // Wider than the box, it can be scrolled sideways.
    CHECK(view.drag_column(0, 99));
    CHECK_EQ(view.column(0).x1, 89);
    CHECK_EQ(view.content_width(), 106);
    CHECK(view.set_left(50));
    CHECK_EQ(view.left(), 6);
    CHECK(view.drag_column(0, -500));
    CHECK_EQ(view.column(0).x1, 7);
    CHECK_EQ(view.left(), 0);
    // Without memory the columns stay, but one needs none.
    const FailingMemory none(0);
    const Column many[20]{};
    CHECK(!view.set_columns(many, 20));
    CHECK_EQ(view.column_count(), 3u);
    CHECK_EQ(view.column(0).x1, 7);
    CHECK(view.set_columns(many, 1));
    CHECK_EQ(view.column_count(), 1u);
    CHECK_EQ(view.column(0).x1, 99);
}

void test_painting() {
    for (const chrome::Skin skin : kSkins) {
        Rows rows = make_rows(8);
        rows.rows[1].flags = kRowChosen;
        rows.rows[2].flags = kRowDisabled;
        const Rect box{4, 4, 103, 48};
        ListView view = make_view(rows, box);
        view.set_titles(true);
        Column first;
        first.line = true;
        first.title = chars("Name");
        first.title_length = 4;
        const Column two[] = {first, Column{}};
        CHECK(view.set_columns(two, 2));
        Picture p(120, 60, 8, skin);
        const Canvas c = p.canvas();
        CHECK(view.paint(c));
        CHECK(p.only_in(box));
        CHECK_EQ(p.count(box, kUntouched), 0u);
        CHECK(p.find("Name") != nullptr);
        CHECK(p.find("r0") != nullptr);
        CHECK(p.find("r21") != nullptr);
        // The fourth row has no room of its own.
        CHECK(p.find("r3") == nullptr);
        CHECK_EQ(p.find("r1")->pen, pen_of(c, Role::SelectedText));
        CHECK_EQ(p.at(60, 27), pen_of(c, Role::Selected));
        Picture one(120, 60, 8, skin);
        CHECK(view.paint_rows(one.canvas(), 1, 1));
        CHECK(one.only_in(view.row_box(1)));
        // Scrolled sideways, no text starts left of the box.
        view.drag_column(0, 180);
        view.set_left(12);
        Picture moved(120, 60, 8, skin);
        CHECK(view.paint(moved.canvas()));
        CHECK(moved.only_in(box));
    }
}

void test_more_than_the_box() {
    for (const chrome::Skin skin : kSkins) {
        Rows rows = make_rows(3);
        rows.rows[0].height = 90;
        rows.rows[1].height = 20;
        const Rect box{4, 4, 103, 48};
        ListView view;
        ListSource source = rows.source();
        source.height = [](void* ctx, u32 row) { return std::max(10, Rows::of(ctx).rows[row].height); };
        view.set_source(source);
        view.set_box(box);
        // A row higher than the box is cut off there, and is shown alone.
        Picture high(120, 60, 8, skin);
        CHECK(view.paint(high.canvas()));
        CHECK(high.only_in(box));
        CHECK_EQ(high.count(box, kUntouched), 0u);
        CHECK(high.find("r0") != nullptr);
        CHECK(high.find("r1") == nullptr);
        // Lines under the rows.
        view.set_top(1);
        view.set_lines(true);
        Picture lines(120, 60, 8, skin);
        const Canvas c = lines.canvas();
        CHECK(view.paint(c));
        CHECK_EQ(lines.at(50, 23), pen_of(c, Role::Line));
        CHECK_EQ(lines.at(50, 33), pen_of(c, Role::Line));
        CHECK(lines.only_in(box));
        // Every other row has another ground, where there is a colour for it.
        view.set_striped(true);
        Picture stripes(120, 60, 8, skin);
        CHECK(view.paint(stripes.canvas()));
        CHECK_EQ(stripes.at(50, 10), pen_of(c, Role::Stripe));
        CHECK_EQ(stripes.at(50, 28), pen_of(c, Role::Ground));
        CHECK_EQ(pen_of(c, Role::Stripe) == pen_of(c, Role::Ground),
                 skin == chrome::Skin::Classic);
        // Wider rows than the box.
        view.set_width(300);
        view.set_box(box);
        CHECK_EQ(view.content_width(), 300);
        CHECK(view.set_left(500));
        CHECK_EQ(view.left(), 200);
        CHECK_EQ(view.column_left(0), 4 - 200);
        view.set_width(0);
        view.set_box(box);
        CHECK_EQ(view.left(), 0);
    }
}

void test_choosing_one() {
    Rows rows = make_rows(6);
    rows.rows[3].flags = kRowDisabled;
    ListView view = make_view(rows, Rect{0, 0, 99, 29});
    ListView::Change change = view.press(2);
    CHECK(rows.chosen() == "..X...");
    CHECK_EQ(change.first, 2u);
    change = view.press(1, true, true);
    CHECK(rows.chosen() == ".X....");
    CHECK_EQ(change.first, 1u);
    CHECK_EQ(change.last, 2u);
    CHECK_EQ(view.press(3).first, kNoRow);
    CHECK_EQ(view.press(9).first, kNoRow);
    view.press(2);
    // The row that is ghosted is passed over.
    change = view.key(ListView::Key::Down);
    CHECK(rows.chosen() == "....X.");
    CHECK(change.scrolled);
    CHECK_EQ(view.top(), 2u);
    view.key(ListView::Key::End);
    CHECK(rows.chosen() == ".....X");
    view.key(ListView::Key::Down);
    CHECK(rows.chosen() == ".....X");
    view.key(ListView::Key::Home);
    CHECK(rows.chosen() == "X.....");
    CHECK_EQ(view.top(), 0u);
    view.choose_all(false);
    CHECK(rows.chosen() == "......");
}

void test_choosing_many() {
    Rows rows = make_rows(8);
    rows.rows[5].flags = kRowFixed;
    ListView view = make_view(rows, Rect{0, 0, 99, 39});
    view.set_choosing(Choosing::Many);
    view.press(1);
    view.press(3, true);
    CHECK(rows.chosen() == ".X.X....");
    view.press(3, true);
    CHECK(rows.chosen() == ".X......");
    view.press(1);
    view.press(6, false, true);
    CHECK(rows.chosen() == ".XXXX.X.");
    view.press(0, false, true);
    CHECK(rows.chosen() == "XX......");
    view.choose_all(true);
    CHECK(rows.chosen() == "XXXXX.XX");
    // Dragged out below, the list scrolls and the choice goes with it.
    view.press(2);
    view.drag(5, 35);
    CHECK(rows.chosen() == "..XX....");
    const ListView::Change change = view.drag(5, 60);
    CHECK(change.scrolled);
    CHECK_EQ(view.top(), 1u);
    CHECK(rows.chosen() == "..XXX...");
}

void test_no_choosing() {
    Rows rows = make_rows(8);
    ListView view = make_view(rows, Rect{0, 0, 99, 39});
    view.set_choosing(Choosing::None);
    view.press(1);
    CHECK(rows.chosen() == "........");
    CHECK(view.key(ListView::Key::PageDown).scrolled);
    CHECK_EQ(view.top(), 4u);
}

// However early the source goes away, the view stops there.
void test_a_source_that_goes_away() {
    for (i32 calls = 0; calls < 12; ++calls) {
        Rows rows = make_rows(8);
        ListView view = make_view(rows, Rect{0, 0, 99, 79});
        Picture p(100, 80);
        rows.calls_left = calls;
        CHECK(!view.paint(p.canvas()));
        CHECK_EQ(rows.calls_left, -1);
        rows.calls_left = 0;
        CHECK(!view.press(2).alive);
        rows.calls_left = 0;
        CHECK(!view.key(ListView::Key::Down).alive);
        rows.calls_left = calls;
        Popup popup;
        const bool open =
            popup.open(p.canvas(), Font{}, rows.source(), Rect{0, 0, 50, 10}, Popup::Options{});
        CHECK_EQ(open, calls >= 8);
        CHECK_EQ(popup.is_open(), open);
    }
}

// A source whose callback, after so many calls, does away with the view that
// called it, or takes the last rows of the list.
template <typename View>
struct Rough {
    std::unique_ptr<View> view = std::make_unique<View>();
    u32 count = 8;
    u32 fewer = 0;  // the rows left after the last call, 0 to end the view
    i32 calls_left = 0;
    u32 beyond = 0;  // calls for rows there are not
    std::vector<bool> chosen = std::vector<bool>(8);

    static Rough& of(void* ctx) { return *static_cast<Rough*>(ctx); }

    bool called(u32 row) {
        beyond += row >= count ? 1 : 0;
        if (calls_left-- > 0) {
            return true;
        }
        if (fewer == 0) {
            view.reset();
            return false;
        }
        count = fewer;
        return true;
    }

    ListSource source() {
        ListSource s;
        s.ctx = this;
        s.rows = [](void* ctx) { return of(ctx).count; };
        s.flags = [](void* ctx, u32 row, u32& flags) {
            flags = row < 8 && of(ctx).chosen[row] ? u32{kRowChosen} : 0;
            return of(ctx).called(row);
        };
        s.cell = [](void* ctx, u32 row, u32, Cell& cell) {
            cell.chars = chars("row");
            cell.length = 3;
            cell.picture = true;
            return of(ctx).called(row);
        };
        s.paint_cell = [](void* ctx, const Canvas&, const Rect&, u32 row, u32, bool) {
            return of(ctx).called(row);
        };
        s.choose = [](void* ctx, u32 row, bool on) {
            of(ctx).chosen[row < 8 ? row : 0] = on;
            return of(ctx).called(row);
        };
        return s;
    }
};

// Each use of a view, with the callback that ends it or shortens the list at
// every place it can.
template <typename View, typename Prepare, typename Use>
void roughly(Prepare prepare, Use use) {
    for (u32 fewer = 0; fewer < 3; ++fewer) {
        for (i32 calls = 0; calls < 30; ++calls) {
            Rough<View> rough;
            rough.calls_left = 1000;
            prepare(*rough.view, rough.source());
            rough.calls_left = calls;
            rough.fewer = fewer;
            const bool alive = use(*rough.view);
            CHECK_EQ(alive, rough.view != nullptr);
            CHECK_EQ(rough.beyond, 0u);
        }
    }
}

void test_list_callbacks_that_end_it() {
    Picture p(100, 80);
    const Canvas c = p.canvas();
    const auto prepare = [](ListView& view, const ListSource& source) {
        view.set_source(source);
        view.set_row_height(10);
        view.set_choosing(Choosing::Many);
        const Column two[2]{};
        CHECK(view.set_columns(two, 2));
        view.set_box(Rect{0, 0, 99, 39});
        view.press(1);
    };
    using Key = ListView::Key;
    roughly<ListView>(prepare, [&](ListView& v) { return v.paint(c); });
    roughly<ListView>(prepare, [&](ListView& v) { return v.press(5).alive; });
    roughly<ListView>(prepare, [&](ListView& v) { return v.press(6, true).alive; });
    roughly<ListView>(prepare, [&](ListView& v) { return v.press(6, false, true).alive; });
    roughly<ListView>(prepare, [&](ListView& v) { return v.drag(5, 90).alive; });
    roughly<ListView>(prepare, [&](ListView& v) { return v.choose_all(true).alive; });
    for (const Key key : {Key::Up, Key::Down, Key::PageDown, Key::End, Key::Home}) {
        roughly<ListView>(prepare, [&](ListView& v) { return v.key(key).alive; });
    }
}

void test_popup_callbacks_that_end_it() {
    Picture p(200, 200);
    const Canvas c = p.canvas();
    Popup::Options options;
    options.screen = Rect{0, 0, 199, 199};
    options.most_rows = 4;
    const Rect anchor{20, 20, 119, 33};
    const auto prepare = [&](Popup& popup, const ListSource& source) {
        CHECK(popup.open(c, Font{}, source, anchor, options));
    };
    using Key = ListView::Key;
    ListSource source;
    const auto keep = [&](Popup&, const ListSource& s) { source = s; };
    options.over = 6;
    roughly<Popup>(keep, [&](Popup& popup) {
        return popup.open(c, Font{}, source, anchor, options);
    });
    roughly<Popup>(prepare, [&](Popup& popup) { return popup.track(30, 50).alive; });
    roughly<Popup>(prepare, [&](Popup& popup) { return popup.light(3).alive; });
    roughly<Popup>(prepare, [&](Popup& popup) { return popup.scroll_on(30, 0).alive; });
    roughly<Popup>(prepare, [&](Popup& popup) { return popup.paint(c); });
    for (const Key key : {Key::Up, Key::Down, Key::PageUp, Key::End, Key::Home}) {
        roughly<Popup>(prepare, [&](Popup& popup) { return popup.key(key).alive; });
    }
}

// Rows that go while the popup is measured are not in its size.
void test_popup_of_a_list_that_shrinks() {
    Rough<Popup> rough;
    rough.fewer = 2;
    rough.calls_left = 0;
    Picture p(8, 8);
    Popup::Options options;
    options.screen = Rect{0, 0, 199, 199};
    options.over = 6;
    CHECK(rough.view->open(p.canvas(), Font{}, rough.source(), Rect{20, 80, 119, 93}, options));
    CHECK_EQ(rough.view->shown(), 2u);
    CHECK_EQ(rough.view->top(), 0u);
    CHECK_EQ(rough.view->lit(), kNoRow);
}

void test_popup_places() {
    Rows rows = make_rows(10);
    Picture p(8, 8);
    const Canvas c = p.canvas();
    Popup popup;
    CHECK(!popup.is_open());
    Popup::Options options;
    options.screen = Rect{0, 0, 319, 199};
    popup.open(c, Font{}, rows.source(), Rect{20, 20, 119, 33}, options);
    CHECK_EQ(popup.box().x0, 20);
    CHECK_EQ(popup.box().y0, 34);
    CHECK_EQ(width_of(popup.box()), 100);
    CHECK_EQ(popup.shown(), 10u);
    CHECK_EQ(popup.lit(), kNoRow);
    // Above the anchor where there is more room.
    popup.open(c, Font{}, rows.source(), Rect{300, 150, 339, 163}, options);
    CHECK_EQ(popup.box().y1, 149);
    CHECK_EQ(popup.box().x1, 319);
    // Over the anchor, the current row on it.
    options.over = 3;
    popup.open(c, Font{}, rows.source(), Rect{20, 80, 119, 93}, options);
    CHECK_EQ(popup.lit(), 3u);
    CHECK_EQ(popup.row_at(30, 86), 3u);
    // More rows than fit.
    options.over = 7;
    options.most_rows = 4;
    popup.open(c, Font{}, rows.source(), Rect{20, 80, 119, 93}, options);
    CHECK_EQ(popup.shown(), 4u);
    CHECK_EQ(popup.row_at(30, 86), 7u);
    rows.rows.clear();
    popup.open(c, Font{}, rows.source(), Rect{20, 80, 119, 93}, options);
    CHECK(popup.is_open());
    CHECK_EQ(popup.row_at(30, 86), kNoRow);
}

void test_popup_input() {
    Rows rows = make_rows(10);
    rows.rows[1].flags = kRowDisabled;
    Picture p(200, 200, 8, chrome::Skin::Elementary);
    const Canvas c = p.canvas();
    Popup popup;
    Popup::Options options;
    options.screen = Rect{0, 0, 199, 199};
    options.most_rows = 4;
    popup.open(c, Font{}, rows.source(), Rect{20, 20, 119, 33}, options);
    CHECK(popup.track(30, 40).changed);
    CHECK_EQ(popup.lit(), 0u);
    CHECK(!popup.track(31, 41).changed);
    CHECK(popup.track(30, 50).changed);
    CHECK_EQ(popup.lit(), kNoRow);
    CHECK(popup.scroll_on(30, 150).changed);
    CHECK_EQ(popup.top(), 1u);
    CHECK_EQ(popup.lit(), 4u);
    CHECK(popup.key(ListView::Key::Down).changed);
    CHECK_EQ(popup.lit(), 5u);
    CHECK_EQ(popup.top(), 2u);
    CHECK(popup.key(ListView::Key::Home).changed);
    CHECK(popup.key(ListView::Key::Down).changed);
    CHECK_EQ(popup.lit(), 2u);
    CHECK(popup.key(ListView::Key::End).changed);
    CHECK_EQ(popup.top(), 6u);
    CHECK(!popup.key(ListView::Key::Down).changed);
    CHECK(popup.paint(c));
    CHECK(p.only_in(popup.box()));
    CHECK_EQ(p.find("r9")->pen, pen_of(c, Role::SelectedText));
    popup.close();
    CHECK(!popup.track(30, 40).changed);
}

}

int main() {
    test_scrolling();
    test_rows_of_different_heights();
    test_columns_and_hits();
    test_painting();
    test_more_than_the_box();
    test_choosing_one();
    test_choosing_many();
    test_no_choosing();
    test_a_source_that_goes_away();
    test_list_callbacks_that_end_it();
    test_popup_callbacks_that_end_it();
    test_popup_of_a_list_that_shrinks();
    test_popup_places();
    test_popup_input();
    return check::finish("test_sombrero_lists");
}
