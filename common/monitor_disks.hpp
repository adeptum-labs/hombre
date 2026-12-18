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


#pragma once

#include "monitor_network.hpp"
#include "monitor_request.hpp"
#include "monitor_snapshot.hpp"
#include "monitor_view.hpp"
#include "types.hpp"

namespace hombre {

// The Disks tab: the floppy drives, one row each. The page keeps the
// selection; the window turns what it answers into requests and into the
// floppy browser.
class DisksPage {
public:
    enum class Key : u8 { Up, Down, PageUp, PageDown, Home, End, Enter, Insert, Escape, Character };
    enum class Act : u8 { None, Leave, OpenFloppy, Eject };

    struct Outcome {
        Act act = Act::None;
        u32 drive = 0;
    };

    static constexpr u32 kFloppyRows = MonitorSnapshot::kDriveCount;

    void reset() { selected_ = 0; }
    u32 selected() const { return selected_; }
    // The row count the selection moves through.
    u32 rows(const MonitorSnapshot&) const { return kFloppyRows; }

    void layout(MonitorView& view, const MonitorSnapshot& snapshot) const;
    Outcome key(Key key, char ch, const MonitorSnapshot& snapshot);
    // Enter, Insert or a double click on the selected row.
    Outcome activate(const MonitorSnapshot& snapshot) const;
    void select(u32 index, const MonitorSnapshot& snapshot);

private:
    static constexpr Rect kFloppyGroup{18, 31, 621, 92};
    static constexpr i32 kRowLeft = 26;
    static constexpr i32 kRowRight = 613;
    static constexpr i32 kFloppyTop = 46;
    static constexpr i32 kRowPitch = 11;
    static constexpr Rect kHintBox{26, 363, 613, 372};
    static constexpr Rect kStatusBox{18, 373, 613, 382};

    void move_to(u32 index, const MonitorSnapshot& snapshot);

    u32 selected_ = 0;
};

inline void DisksPage::select(u32 index, const MonitorSnapshot& snapshot) {
    move_to(index, snapshot);
}

inline void DisksPage::move_to(u32 index, const MonitorSnapshot& snapshot) {
    const u32 total = rows(snapshot);
    selected_ = index < total ? index : total - 1;
}

inline DisksPage::Outcome DisksPage::key(Key key, char ch, const MonitorSnapshot& snapshot) {
    const u32 total = rows(snapshot);
    switch (key) {
    case Key::Up:
        move_to(selected_ > 0 ? selected_ - 1 : 0, snapshot);
        return {};
    case Key::Down:
        move_to(selected_ + 1, snapshot);
        return {};
    case Key::PageUp:
    case Key::Home:
        move_to(0, snapshot);
        return {};
    case Key::PageDown:
    case Key::End:
        move_to(total - 1, snapshot);
        return {};
    case Key::Enter:
    case Key::Insert:
        return activate(snapshot);
    case Key::Escape:
        return Outcome{Act::Leave, 0};
    case Key::Character:
        if (ch == 'e' || ch == 'E') {
            return selected_ < kFloppyRows ? Outcome{Act::Eject, selected_} : Outcome{};
        }
        return {};
    }
    return {};
}

inline DisksPage::Outcome DisksPage::activate(const MonitorSnapshot&) const {
    return selected_ < kFloppyRows ? Outcome{Act::OpenFloppy, selected_} : Outcome{};
}

inline void DisksPage::layout(MonitorView& view, const MonitorSnapshot& snapshot) const {
    using namespace network_page_detail;
    add_group(view, kFloppyGroup, "FLOPPY DRIVES");
    for (u32 i = 0; i < kFloppyRows; ++i) {
        const i32 y = kFloppyTop + static_cast<i32>(i) * kRowPitch;
        if (MonitorPart* part = add_part(view, MonitorPartKind::Row,
                                         Rect{kRowLeft, y, kRowRight, y + 9})) {
            part->action = MonitorAction::SelectDisk;
            part->index = static_cast<u16>(i);
            part->selected = i == selected_;
            Text text;
            text.add("DF");
            text.add_number(i);
            text.add(":  ");
            text.add(snapshot.drives[i].inserted ? snapshot.drives[i].volume : "(empty)");
            copy_into(part->text, text.text);
        }
    }
    add_text(view, kHintBox, "Enter inserts a disk, E ejects it, Esc leaves.", false);
    add_text(view, kStatusBox, snapshot.status, false);
}

}
