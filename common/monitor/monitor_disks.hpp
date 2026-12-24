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

#include "../types.hpp"
#include "monitor_network.hpp"
#include "monitor_request.hpp"
#include "monitor_snapshot.hpp"
#include "monitor_view.hpp"

namespace hombre {

// The Disks tab: the floppy drives, then the mounted archives and a row that
// mounts another. The page keeps the selection and the first archive row
// shown; the window turns what it answers into requests and into the
// browser.
class DisksPage {
public:
    enum class Key : u8 { Up, Down, PageUp, PageDown, Home, End, Enter, Insert, Escape, Character };
    enum class Act : u8 { None, Leave, OpenFloppy, OpenArchives, Eject, Unmount, CancelUnmount };

    struct Outcome {
        Act act = Act::None;
        u32 drive = 0;
        char device[8]{};  // the archive an unmount or its cancel names
    };

    static constexpr u32 kFloppyRows = MonitorSnapshot::kDriveCount;
    // The archive rows the layout shows, as many as the snapshot carries.
    static constexpr u32 kVisible = MonitorSnapshot::kArchiveRows;

    void reset() {
        selected_ = 0;
        scroll_ = 0;
    }
    u32 selected() const { return selected_; }
    // The first archive row shown: the snapshot is asked to start there.
    u32 scroll() const { return scroll_; }
    u32* scroll_slot() { return &scroll_; }
    // The rows the selection moves through: the drives, the archives and the
    // row that mounts one.
    static u32 rows(const MonitorSnapshot& snapshot) {
        return kFloppyRows + snapshot.archive_total + 1;
    }
    // The rows of the archive list, the one that mounts included.
    static u32 list_rows(const MonitorSnapshot& snapshot) { return snapshot.archive_total + 1; }

    void layout(MonitorView& view, const MonitorSnapshot& snapshot);
    Outcome key(Key key, char ch, const MonitorSnapshot& snapshot);
    // Enter, Insert or a double click on the selected row.
    Outcome activate(const MonitorSnapshot& snapshot) const;
    void select(u32 index, const MonitorSnapshot& snapshot);
    // E on the selected row: a drive's disk out, an archive unmounted, or the
    // wait of an unmount that is waiting given up.
    Outcome eject(const MonitorSnapshot& snapshot) const;
    // The scroll position kept inside the list.
    void clamp(const MonitorSnapshot& snapshot);

private:
    static constexpr Rect kFloppyGroup{18, 31, 621, 92};
    static constexpr Rect kArchiveGroup{18, 98, 621, 360};
    static constexpr i32 kRowLeft = 26;
    static constexpr i32 kRowRight = 598;
    static constexpr i32 kFloppyTop = 46;
    static constexpr i32 kArchiveTop = 113;
    static constexpr i32 kRowPitch = 11;
    static constexpr i32 kScrollerLeft = 603;
    static constexpr i32 kScrollerRight = 616;
    static constexpr Rect kHintBox{26, 362, 613, 371};
    static constexpr Rect kStatusBox{18, 372, 613, 381};
    static constexpr u32 kTextColumns = 71;

    void move_to(u32 index, const MonitorSnapshot& snapshot);
    void add_archive_row(MonitorView& view, const MonitorSnapshot& snapshot, u32 row,
                         u32 item) const;
    void add_scroller(MonitorView& view, const MonitorSnapshot& snapshot) const;

    u32 selected_ = 0;
    u32 scroll_ = 0;
};

inline void DisksPage::clamp(const MonitorSnapshot& snapshot) {
    const u32 total = list_rows(snapshot);
    const u32 max = total > kVisible ? total - kVisible : 0;
    if (scroll_ > max) {
        scroll_ = max;
    }
    const u32 rows_now = rows(snapshot);
    if (selected_ >= rows_now) {
        selected_ = rows_now - 1;
    }
}

inline void DisksPage::select(u32 index, const MonitorSnapshot& snapshot) {
    move_to(index, snapshot);
}

// Selects a row, scrolling the archive list no further than it takes to show
// it.
inline void DisksPage::move_to(u32 index, const MonitorSnapshot& snapshot) {
    const u32 total = rows(snapshot);
    selected_ = index < total ? index : total - 1;
    if (selected_ >= kFloppyRows) {
        const u32 item = selected_ - kFloppyRows;
        if (item < scroll_) {
            scroll_ = item;
        } else if (item >= scroll_ + kVisible) {
            scroll_ = item - kVisible + 1;
        }
    }
    clamp(snapshot);
}

inline DisksPage::Outcome DisksPage::key(Key key, char ch, const MonitorSnapshot& snapshot) {
    clamp(snapshot);
    const u32 total = rows(snapshot);
    switch (key) {
    case Key::Up:
        move_to(selected_ > 0 ? selected_ - 1 : 0, snapshot);
        return {};
    case Key::Down:
        move_to(selected_ + 1, snapshot);
        return {};
    case Key::PageUp:
        move_to(selected_ > kVisible ? selected_ - kVisible : 0, snapshot);
        return {};
    case Key::PageDown:
        move_to(selected_ + kVisible, snapshot);
        return {};
    case Key::Home:
        move_to(0, snapshot);
        return {};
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
            return eject(snapshot);
        }
        return {};
    }
    return {};
}

inline DisksPage::Outcome DisksPage::eject(const MonitorSnapshot& snapshot) const {
    if (selected_ < kFloppyRows) {
        return Outcome{Act::Eject, selected_, {}};
    }
    const u32 item = selected_ - kFloppyRows;
    const u32 held = snapshot.archive_count < kVisible ? snapshot.archive_count : kVisible;
    if (item >= snapshot.archive_total || item < snapshot.archive_first ||
        item - snapshot.archive_first >= held) {
        return {};
    }
    const MonitorArchive& archive = snapshot.archives[item - snapshot.archive_first];
    Outcome outcome;
    outcome.act = archive.state == MonitorArchiveState::Waiting ? Act::CancelUnmount
                                                                : Act::Unmount;
    for (u32 i = 0; i + 1 < sizeof outcome.device && archive.device[i] != '\0'; ++i) {
        outcome.device[i] = archive.device[i];
    }
    return outcome;
}

// A drive opens the floppy browser; an archive row and the row that mounts
// one open the archive browser.
inline DisksPage::Outcome DisksPage::activate(const MonitorSnapshot&) const {
    return selected_ < kFloppyRows ? Outcome{Act::OpenFloppy, selected_}
                                   : Outcome{Act::OpenArchives, 0};
}

inline void DisksPage::add_archive_row(MonitorView& view, const MonitorSnapshot& snapshot,
                                       u32 row, u32 item) const {
    using namespace network_page_detail;
    const i32 y = kArchiveTop + static_cast<i32>(row) * kRowPitch;
    MonitorPart* part =
        add_part(view, MonitorPartKind::Row, Rect{kRowLeft, y, kRowRight, y + 9});
    if (part == nullptr) {
        return;
    }
    part->action = MonitorAction::SelectDisk;
    part->index = static_cast<u16>(kFloppyRows + item);
    part->selected = kFloppyRows + item == selected_;
    Text text;
    if (item >= snapshot.archive_total) {
        text.add("<mount an archive>");
        copy_into(part->text, text.text);
        return;
    }
    const u32 held = snapshot.archive_count < kVisible ? snapshot.archive_count : kVisible;
    if (item < snapshot.archive_first || item - snapshot.archive_first >= held) {
        // The snapshot has not caught up with a scroll yet.
        text.add("...");
        copy_into(part->text, text.text);
        return;
    }
    const MonitorArchive& archive = snapshot.archives[item - snapshot.archive_first];
    const char* state = "ok";
    switch (archive.state) {
    case MonitorArchiveState::Ok:
        break;
    case MonitorArchiveState::SourceGone:
        state = "gone";
        part->warning = true;
        break;
    case MonitorArchiveState::Waiting:
        state = "waiting";
        part->warning = true;
        break;
    case MonitorArchiveState::Damaged:
        state = "damaged";
        part->warning = true;
        break;
    }
    text.add(archive.device);
    text.add(':');
    while (text.length < 6) {
        text.add(' ');
    }
    text.add_field(archive.volume, 20);
    text.add(' ');
    text.add_field(state, 8);
    // The count, right against its column.
    char digits[11]{};
    format_u64(digits, sizeof digits, archive.files, 10);
    u32 used = 0;
    while (digits[used] != '\0') {
        ++used;
    }
    for (u32 i = used; i < 6; ++i) {
        text.add(' ');
    }
    text.add(digits);
    text.add("  ");
    for (u32 i = 0; archive.source[i] != '\0' && text.length < kTextColumns; ++i) {
        text.add(archive.source[i]);
    }
    copy_into(part->text, text.text);
}

inline void DisksPage::add_scroller(MonitorView& view, const MonitorSnapshot& snapshot) const {
    using namespace network_page_detail;
    const Rect box{kScrollerLeft, kArchiveTop, kScrollerRight,
                   kArchiveTop + static_cast<i32>(kVisible) * kRowPitch - 1};
    const u32 total = list_rows(snapshot);
    const i32 track = box.y1 - box.y0 + 1;
    i32 knob_height = track;
    if (total > kVisible) {
        knob_height = static_cast<i32>((static_cast<u64>(track) * kVisible) / total);
        if (knob_height < 8) {
            knob_height = 8;
        }
    }
    const u32 max = total > kVisible ? total - kVisible : 0;
    i32 knob_top = box.y0;
    if (max != 0) {
        const i32 travel = track - knob_height;
        knob_top += static_cast<i32>((static_cast<u64>(scroll_) * static_cast<u32>(travel)) / max);
    }
    if (MonitorPart* part = add_part(view, MonitorPartKind::Scroller, box)) {
        part->action = MonitorAction::Scroll;
        part->knob = Rect{box.x0, knob_top, box.x1, knob_top + knob_height - 1};
    }
}

inline void DisksPage::layout(MonitorView& view, const MonitorSnapshot& snapshot) {
    using namespace network_page_detail;
    clamp(snapshot);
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
    add_group(view, kArchiveGroup, "ARCHIVES");
    const u32 total = list_rows(snapshot);
    for (u32 row = 0; row < kVisible && scroll_ + row < total; ++row) {
        add_archive_row(view, snapshot, row, scroll_ + row);
    }
    add_scroller(view, snapshot);
    add_text(view, kHintBox, "Enter opens a disk or mounts an archive, E ejects or unmounts it.",
             false);
    add_text(view, kStatusBox, snapshot.status, false);
}

}
