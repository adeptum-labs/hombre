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

#include "libs/sombrero/core/listview.hpp"
#include "sombrero_picture.hpp"

#include <memory>

// Objects of another toolkit's kind, over the same core: each is asked for
// its least and largest size, told where it is and then told to draw. None
// is a gadget, and none knows of windows.

using namespace sombrero_test;

namespace {

struct MinMax {
    Span width{};
    Span height{};
};

class Area {
public:
    virtual ~Area() = default;
    virtual MinMax ask_min_max() = 0;
    virtual void layout(const Rect& box) { box_ = box; }
    virtual void draw(const Canvas&) = 0;
    const Rect& box() const { return box_; }

protected:
    Rect box_{0, 0, -1, -1};
};

class PushText : public Area {
public:
    explicit PushText(std::string label) : label_(std::move(label)) {}
    MinMax ask_min_max() override {
        const i32 width = static_cast<i32>(label_.size()) * 8 + 12;
        return MinMax{Span{width, width, kNoLimit, 100}, Span{12, 12, 12, 100}};
    }
    void draw(const Canvas& c) override {
        paint_frame(c, Frame::Button, box_);
        paint_text(c, Font{}, inside(box_, Frame::Button), text_of(label_), Align::Centre,
                   text_pen(c, State{}));
    }

private:
    std::string label_;
};

class List : public Area {
public:
    List() {
        ListSource source;
        source.rows = [](void*) { return 30u; };
        source.cell = [](void*, u32, u32, Cell& cell) {
            cell.chars = chars("row");
            cell.length = 3;
            return true;
        };
        view_.set_source(source);
    }
    MinMax ask_min_max() override {
        return MinMax{Span{60, 100, kNoLimit, 100}, Span{30, 80, kNoLimit, 100}};
    }
    void layout(const Rect& box) override {
        Area::layout(box);
        view_.set_box(inside(box, Frame::Field));
    }
    void draw(const Canvas& c) override {
        paint_frame(c, Frame::Field, box_);
        view_.paint(c);
    }
    ListView view_;
};

class Family : public Area {
public:
    explicit Family(Axis axis) {
        group_.axis = axis;
        group_.spacing = 4;
    }
    template <typename T, typename... Args>
    T* add(Args&&... args) {
        auto child = std::make_unique<T>(std::forward<Args>(args)...);
        T* raw = child.get();
        children_.push_back(std::move(child));
        return raw;
    }
    MinMax ask_min_max() override {
        items_.clear();
        for (const auto& child : children_) {
            const MinMax m = child->ask_min_max();
            Item item;
            item.width = m.width;
            item.height = m.height;
            items_.push_back(item);
        }
        Extent e = measure(group_, items_.data(), items_.size());
        // A row of buttons stays as high as they are.
        e.height.weight = group_.axis == Axis::X ? 0 : 100;
        return MinMax{e.width, e.height};
    }
    void layout(const Rect& box) override {
        Area::layout(box);
        arrange(group_, items_.data(), items_.size(), box);
        for (usize i = 0; i < children_.size(); ++i) {
            children_[i]->layout(items_[i].place);
        }
    }
    void draw(const Canvas& c) override {
        for (const auto& child : children_) {
            child->draw(c);
        }
    }

private:
    sombrero::Group group_{};
    std::vector<Item> items_;
    std::vector<std::unique_ptr<Area>> children_;
};

void test_window_of_objects() {
    for (const chrome::Skin skin : kSkins) {
        Family window(Axis::Y);
        auto* list = window.add<List>();
        auto* buttons = window.add<Family>(Axis::X);
        auto* save = buttons->add<PushText>("Save");
        auto* cancel = buttons->add<PushText>("Cancel");
        const MinMax size = window.ask_min_max();
        CHECK_EQ(size.width.least, 108);
        CHECK_EQ(size.height.least, 46);
        // Opened, and then made larger with the same objects.
        for (i32 grown = 0; grown <= 40; grown += 20) {
            const Rect box{10, 10, 10 + 107 + grown, 10 + 45 + grown};
            window.layout(box);
            Picture p(200, 120, 8, skin);
            const Canvas c = p.canvas();
            window.draw(c);
            CHECK(p.only_in(box));
            CHECK_EQ(cancel->box().x1, box.x1);
            CHECK_EQ(save->box().x1 + 5, cancel->box().x0);
            CHECK_EQ(height_of(save->box()), 12);
            CHECK_EQ(height_of(list->box()), 30 + grown);
            CHECK(p.find("Save") != nullptr);
            CHECK(p.find("Cancel") != nullptr);
            CHECK(p.find("row") != nullptr);
        }
    }
}

}

int main() {
    test_window_of_objects();
    return check::finish("test_sombrero_objects");
}
