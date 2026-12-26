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

#include "../chipset_stats.hpp"
#include "../format.hpp"
#include "../hid_keyboard.hpp"
#include "../libs/chrome/chrome.hpp"
#include "../types.hpp"
#include "monitor_disks.hpp"
#include "monitor_network.hpp"
#include "monitor_prefs.hpp"
#include "monitor_request.hpp"
#include "monitor_snapshot.hpp"
#include "monitor_view.hpp"

namespace hombre {

// The full-screen monitor model: it keeps the selection and view state, turns
// keyboard reports into requests and lays the snapshot out into window parts.
// Everything here runs in interrupt context.
class MonitorUi {
public:
    static constexpr u32 kPathBytes = 256;

    enum class Tab : u8 { Monitor, Settings, Network, Hardware, Disks };

    void reset();
    MonitorRequest key_report(const u8 report[8], const MonitorSnapshot& snapshot);
    void layout(const MonitorSnapshot& snapshot, MonitorView& view);
    void start_mouse(i32 x, i32 y, u8 buttons);
    MonitorRequest mouse(const MonitorMouse& mouse_state, const MonitorSnapshot& snapshot,
                         const MonitorView& view);
    void set_theme(MonitorTheme theme) {
        theme_ = theme;
        preview_first_ = pages_.first_of(static_cast<u32>(theme));
    }
    MonitorTheme theme() const { return theme_; }
    // The id of the first theme the previews show.
    u32 preview_first() const { return preview_first_; }
    // How many themes the list holds: the build's, unless a test pages a
    // longer one.
    void set_theme_count(u32 themes) {
        pages_ = PreviewPages{themes};
        preview_first_ = pages_.first_of(static_cast<u32>(theme_));
    }
    const PreviewPages& preview_pages() const { return pages_; }
    Tab tab() const { return tab_; }
    // The first archive row the Disks tab shows: the snapshot is asked to
    // start there.
    u32 archive_first() const { return disks_.scroll(); }

private:
    enum class Mode : u8 { Main, Browser, Inspect };
    enum class Focus : u8 { Tasks, Drives };
    enum class Confirm : u8 { None, Suspend, End, Reboot, Eject };
    enum class KeyCode : u8 {
        Up,
        Down,
        Left,
        Right,
        Home,
        End,
        PageUp,
        PageDown,
        Insert,
        Tab,
        Enter,
        Escape,
        Backspace,
        Character
    };

    static constexpr i32 kWindowMargin = 10;
    static constexpr i32 kWindowWidth = static_cast<i32>(kMonitorWidth) - 2 * kWindowMargin;
    static constexpr i32 kWindowHeight = static_cast<i32>(kMonitorHeight) - 2 * kWindowMargin;
    static constexpr i32 kContentInset = 8;
    static constexpr i32 kGroupGap = 6;
    static constexpr i32 kTextHeight = 10;
    static constexpr i32 kCpuGroupHeight = 52;
    static constexpr i32 kMemoryGroupHeight = 40;
    static constexpr i32 kCpuCellLeft = 8;
    static constexpr i32 kCpuCellTop = 16;
    // The chip set's figures stand on the processor group's title line,
    // clear of its name.
    static constexpr i32 kChipsetTextLeft = 48;
    static constexpr i32 kChipsetDetailTop = 30;
    static constexpr i32 kChipsetDetailPitch = 10;
    static constexpr i32 kCpuLabelWidth = 32;
    // Beside the processor group's title: how many run tasks, and the button
    // that changes it.
    static constexpr i32 kToggleWidth = 88;
    static constexpr i32 kToggleHeight = 13;
    static constexpr i32 kRowPitch = 11;
    static constexpr i32 kScrollerWidth = 14;
    static constexpr i32 kScrollerGap = 6;
    static constexpr i32 kButtonWidth = 94;
    static constexpr i32 kButtonHeight = 18;
    static constexpr i32 kButtonGap = 6;
    static constexpr i32 kDriveWidth = 145;
    static constexpr i32 kDriveHeight = 15;
    static constexpr i32 kDriveGap = 6;
    static constexpr i32 kDialogWidth = 420;
    static constexpr i32 kDialogHeight = 80;
    static constexpr i32 kDialogButtonWidth = 100;
    static constexpr i32 kDialogButtonHeight = 18;
    // The knob's travel from silent to full, one step of the keys and wheel.
    static constexpr i32 kVolumeTravel = 84;
    static constexpr i32 kVolumeKnobWidth = 12;
    static constexpr i32 kVolumeMax = 100;
    static constexpr i32 kMuteWidth = 48;
    static constexpr i32 kSpeakerGap = 5;
    static constexpr u64 kDoubleClickUs = 500000;
    // The tabs at the right of the title bar and the warning laid over the
    // last rows of the list.
    static constexpr u32 kTabCount = kMonitorTabCount;
    static constexpr Rect kTabBox[kTabCount] = {{199, 12, 321, 24}, {322, 12, 405, 24},
                                                {406, 12, 481, 24}, {482, 12, 565, 24},
                                                {566, 12, 626, 24}};
    static constexpr const char* kTabText[kTabCount] = {"System Monitor", "Settings", "Network",
                                                        "Hardware", "Disks"};
    // The Settings tab: four previews of 132 x 84 with a button each.
    static constexpr i32 kPreviewLeft = 26;
    static constexpr i32 kPreviewGap = 152;
    static constexpr i32 kPreviewTop = 51;
    static constexpr i32 kPreviewWidth = 132;
    static constexpr i32 kPreviewHeight = 84;
    static constexpr i32 kPreviewButtonTop = 141;
    static constexpr i32 kPreviewButtonHeight = 18;
    // The theme group, and the page buttons and number in the free right
    // end of the rows of hints below the previews.
    static constexpr Rect kThemeGroup{18, 31, 621, 166};
    static constexpr Rect kPageBack{520, 174, 539, 191};
    static constexpr Rect kPageText{545, 178, 590, 187};
    static constexpr Rect kPageOn{596, 174, 615, 191};
    // The Hardware tab: the processor's buttons with the maximum speed tick
    // beside them and what it does under them, the chip set's, the floppy speed's and the keyboard
    // joystick's, each row in its group, then what the choice does and when.
    static constexpr Rect kCpuChoiceGroup{18, 31, 621, 110};
    static constexpr Rect kChipsetChoiceGroup{18, 116, 621, 203};
    static constexpr Rect kFloppyChoiceGroup{18, 211, 621, 256};
    static constexpr Rect kJoystickChoiceGroup{18, 303, 621, 348};
    static constexpr i32 kChoiceLeft = 26;
    static constexpr i32 kCpuChoiceTop = 51;
    static constexpr i32 kChipsetChoiceTop = 136;
    static constexpr i32 kFloppyChoiceTop = 231;
    static constexpr i32 kJoystickChoiceTop = 323;
    static constexpr i32 kChoiceTextLeft = 232;
    static constexpr i32 kChoiceTextPitch = 10;
    static constexpr i32 kHardwareTagLeft = 326;
    static constexpr i32 kHardwareTextRight = 613;
    static constexpr i32 kMaxSpeedTick = 11;
    // Right of the four processor buttons, centred on their row.
    static constexpr i32 kMaxSpeedLeft = 432;
    static constexpr i32 kMaxSpeedTop = kCpuChoiceTop + (kButtonHeight - kMaxSpeedTick) / 2;
    static constexpr i32 kMaxSpeedLabelLeft = kMaxSpeedLeft + 16;
    static constexpr i32 kMaxSpeedLabelRight = kMaxSpeedLabelLeft + 115;
    static constexpr i32 kMaxSpeedNoteTop = 72;

    static constexpr Rect window_box() {
        return Rect{kWindowMargin, kWindowMargin, kWindowMargin + kWindowWidth - 1,
                    kWindowMargin + kWindowHeight - 1};
    }
    static constexpr i32 content_left() { return kWindowMargin + kContentInset; }
    static constexpr i32 content_right() {
        return kWindowMargin + kWindowWidth - 1 - kContentInset;
    }
    static constexpr i32 content_top() {
        return kWindowMargin + chrome::Metrics{}.border_top() + kGroupGap;
    }
    static constexpr i32 content_bottom() {
        return kWindowMargin + kWindowHeight - 1 - kContentInset;
    }
    static constexpr i32 status_top() { return content_bottom() - kTextHeight + 1; }
    static constexpr i32 drives_top() { return status_top() - kGroupGap - kDriveHeight; }
    static constexpr i32 buttons_top() { return drives_top() - kGroupGap - kButtonHeight; }
    static constexpr i32 rows_bottom() { return buttons_top() - kGroupGap - 1; }
    // The list begins below the processor group, whose height goes with the
    // number of processors.
    i32 header_top() const {
        return content_top() + cpu_height_ + kGroupGap + kMemoryGroupHeight + kGroupGap;
    }
    i32 rows_top() const { return header_top() + kTextHeight; }
    u32 list_rows() const {
        return static_cast<u32>((rows_bottom() - rows_top() + 1) / kRowPitch);
    }
    Rect list_row_box(u32 row) const {
        const i32 y = rows_top() + static_cast<i32>(row) * kRowPitch;
        return Rect{content_left(), y, content_right() - kScrollerWidth - kScrollerGap,
                    y + kTextHeight - 1};
    }
    static constexpr i32 button_left(u32 button) {
        return content_left() + static_cast<i32>(button) * (kButtonWidth + kButtonGap);
    }

    // The volume controls stand on the status line, from the third drive's
    // left edge: the speaker, the slider, the level and the mute button.
    static constexpr Rect speaker_box() {
        const i32 x = content_left() + 2 * (kDriveWidth + kDriveGap);
        return Rect{x, status_top() - 1, x + kSpeakerWidth - 1, status_top() + kToggleHeight - 2};
    }
    static constexpr Rect slider_box() {
        const i32 x = speaker_box().x1 + 1 + kSpeakerGap;
        return Rect{x, speaker_box().y0, x + kVolumeTravel + kVolumeKnobWidth - 1,
                    speaker_box().y1};
    }
    static constexpr Rect level_box() {
        const i32 x = slider_box().x1 + 1 + kGroupGap;
        return Rect{x, status_top(), x + 4 * chrome::Metrics{}.font_width - 1,
                    status_top() + kTextHeight - 1};
    }
    static constexpr Rect mute_box() {
        const i32 x = level_box().x1 + 1 + 8;
        return Rect{x, speaker_box().y0, x + kMuteWidth - 1, speaker_box().y1};
    }
    static bool inside(const Rect& box, i32 x, i32 y) {
        return x >= box.x0 && x <= box.x1 && y >= box.y0 && y <= box.y1;
    }
    static u32 volume_of(const MonitorSnapshot& snapshot);
    static MonitorRequest volume_request(const MonitorSnapshot& snapshot, u32 level);
    static MonitorRequest mute_request(const MonitorSnapshot& snapshot);
    void add_volume(MonitorView& view, const MonitorSnapshot& snapshot) const;
    MonitorRequest press_slider(const MonitorMouse& mouse_state, const MonitorSnapshot& snapshot,
                                const MonitorPart& part);
    MonitorRequest drag_slider(i32 x, const MonitorSnapshot& snapshot) const;
    bool wheel_over_volume(const MonitorMouse& mouse_state, const MonitorSnapshot& snapshot) const;
    MonitorRequest turn_by_wheel(i32 wheel, const MonitorSnapshot& snapshot) const;

    // The cells of the processor group, row by row. In each: the processor's
    // number, then its gauge and load, or "off".
    struct CpuGrid {
        u32 columns, rows;
        i32 cell_width, row_pitch, id_width, gauge_offset, gauge_width, gauge_height,
            label_offset;
    };
    static constexpr CpuGrid kWideCpus{6, 2, 98, 20, 24, 30, 28, 12, 62};
    static constexpr CpuGrid kCloseCpus{8, 4, 73, 12, 16, 18, 14, 10, 34};
    // Gauges alone, each row behind the number of its first processor.
    static constexpr CpuGrid kManyCpus{16, 4, 33, 12, 40, 48, 29, 10, 0};

    // Up to 12 processors have room between them; more stand closer, and past
    // 32 only their gauges do.
    static constexpr const CpuGrid& cpu_grid(u32 cores) {
        return cores <= kWideCpus.columns * kWideCpus.rows     ? kWideCpus
               : cores <= kCloseCpus.columns * kCloseCpus.rows ? kCloseCpus
                                                               : kManyCpus;
    }
    // How many neighbouring processors share a cell, so that all of them are
    // shown however many there are.
    static constexpr u32 cores_per_cell(u32 cores) {
        const CpuGrid& grid = cpu_grid(cores);
        const u32 cells = grid.columns * grid.rows;
        return cores > cells ? (cores - 1) / cells + 1 : 1;
    }
    static u32 cpu_count(const MonitorSnapshot& snapshot);
    static i32 cpu_group_height(u32 cores);
    static void add_cpu_cell(MonitorView& view, const CpuGrid& grid, i32 x, i32 y,
                             const MonitorCpu& cpu);
    static void add_many_cpus(MonitorView& view, i32 x, i32 y, const MonitorSnapshot& snapshot);
    void add_cpu_group(MonitorView& view, const Rect& box, const MonitorSnapshot& snapshot);
    static MonitorRequest cores_request(const MonitorSnapshot& snapshot);

    struct Key {
        KeyCode code = KeyCode::Character;
        char ch = '\0';
    };

    template <u32 Capacity>
    struct Text {
        char text[Capacity]{};
        u32 length = 0;

        void add(char c) {
            if (length + 1 < Capacity) {
                text[length++] = c;
                text[length] = '\0';
            }
        }

        void add(const char* s) {
            for (; *s != '\0'; ++s) {
                add(*s);
            }
        }

        void add_padded(u64 value, u32 width, char pad) {
            char digits[21]{};
            const usize count = format_u64(digits, sizeof digits, value, 10);
            for (u32 i = static_cast<u32>(count); i < width; ++i) {
                add(pad);
            }
            add(digits);
        }

        void add_signed(i32 value, u32 width, char pad) {
            const bool negative = value < 0;
            const u64 magnitude = negative ? static_cast<u64>(-static_cast<i64>(value))
                                           : static_cast<u64>(value);
            char digits[21]{};
            const usize count = format_u64(digits, sizeof digits, magnitude, 10);
            u32 total = static_cast<u32>(count) + (negative ? 1u : 0u);
            for (; total < width; ++total) {
                add(pad);
            }
            if (negative) {
                add('-');
            }
            add(digits);
        }

        void add_hex(u64 value, u32 width) {
            char digits[21]{};
            const usize count = format_u64(digits, sizeof digits, value, 16);
            for (u32 i = static_cast<u32>(count); i < width; ++i) {
                add('0');
            }
            add(digits);
        }

        // As add_field, with s against the field's right end.
        void add_right(const char* s, u32 width) {
            u32 used = 0;
            while (s[used] != '\0') {
                ++used;
            }
            for (; used < width; ++used) {
                add(' ');
            }
            add(s);
        }

        void add_field(const char* s, u32 width) {
            bool ended = false;
            for (u32 i = 0; i < width; ++i) {
                char c = ' ';
                if (!ended) {
                    c = s[i];
                    if (c == '\0') {
                        ended = true;
                        c = ' ';
                    }
                }
                add(c);
            }
        }
    };

    static Key decode_key(const u8* data, usize count, usize& index);
    static bool is_char(const Key& key, char lower);
    static const MonitorTask* find_task(const MonitorSnapshot& snapshot, u32 task_addr);
    static u32 task_count(const MonitorSnapshot& snapshot);
    static bool stopped(const MonitorSnapshot& snapshot);
    static u32 entry_count(const MonitorSnapshot& snapshot);
    static const char* state_text(const MonitorTask& task);
    static void copy_text(char* destination, const char* source);
    static u32 text_length(const char* text);
    static void parent_path(char* path);

    template <u32 Capacity>
    static void join_path(Text<Capacity>& text, const char* parent, const char* name);

    template <u32 Capacity>
    static void add_human(Text<Capacity>& text, u64 bytes);

    template <u32 Capacity>
    static void add_cpu(Text<Capacity>& text, u32 permille);

    template <u32 Capacity>
    static void add_task_name(const MonitorSnapshot& snapshot, Text<Capacity>& text, u32 task_addr);

    static MonitorRequest task_request(MonitorOp op, u32 slot, u32 task_addr);
    static MonitorRequest drive_request(MonitorOp op, u32 drive);
    static MonitorRequest path_request(MonitorOp op, u32 drive, const char* path);
    static NetworkPage::Key page_key(KeyCode code);

    void sync(const MonitorSnapshot& snapshot);
    MonitorRequest handle_key(const Key& key, const MonitorSnapshot& snapshot);
    MonitorRequest handle_network(const Key& key, const MonitorSnapshot& snapshot);
    void build_layout(const MonitorSnapshot& snapshot, MonitorView& view);
    MonitorRequest click_network(MonitorAction action, u32 index, const MonitorSnapshot& snapshot);
    MonitorRequest handle_main(const Key& key, const MonitorSnapshot& snapshot);
    MonitorRequest handle_browser(const Key& key, const MonitorSnapshot& snapshot);
    MonitorRequest finish_confirm(const Key& key);
    void move_task(i32 delta, const MonitorSnapshot& snapshot);
    void move_drive(i32 delta);
    MonitorRequest inspect_selected(const MonitorSnapshot& snapshot);
    MonitorRequest suspend_or_resume(const MonitorSnapshot& snapshot);
    void begin_task_confirm(Confirm confirm, const MonitorSnapshot& snapshot);
    MonitorRequest eject_selected(const MonitorSnapshot& snapshot);
    MonitorRequest open_browser(const MonitorSnapshot& snapshot);
    MonitorRequest open_archive_browser(const MonitorSnapshot& snapshot);
    MonitorRequest browser_enter(const MonitorSnapshot& snapshot);
    MonitorRequest browser_parent();
    MonitorRequest list_request(const char* path) const;
    void browser_cancel();
    void leave_browser();

    template <u32 Capacity>
    static void copy_into(char (&destination)[Capacity], const char* source);

    template <u32 Capacity>
    static void add_memory_chip(const MonitorSnapshot& snapshot, Text<Capacity>& text);

    template <u32 Capacity>
    static void add_memory_kernel(const MonitorSnapshot& snapshot, Text<Capacity>& text);

    template <u32 Capacity>
    void add_confirm_question(const MonitorSnapshot& snapshot, Text<Capacity>& text);

    static void add_task_fields(const MonitorTask& task, Text<80>& text);
    static MonitorPart* add_part(MonitorView& view, MonitorPartKind kind, const Rect& box);
    static void add_group(MonitorView& view, const Rect& box, const char* title);
    static void add_text_part(MonitorView& view, const Rect& box, const char* text, bool warning,
                              bool right = false);
    void add_tabs(MonitorView& view);
    void layout_settings(MonitorView& view, const MonitorSnapshot& snapshot);
    void layout_network(MonitorView& view, const MonitorSnapshot& snapshot);
    void layout_hardware(MonitorView& view, const MonitorSnapshot& snapshot);
    MonitorRequest handle_hardware(const Key& key, const MonitorSnapshot& snapshot);
    void layout_disks(MonitorView& view, const MonitorSnapshot& snapshot);
    void add_confirm_dialog(MonitorView& view, const MonitorSnapshot& snapshot);
    MonitorRequest handle_disks(const Key& key, const MonitorSnapshot& snapshot);
    MonitorRequest disks_outcome(const DisksPage::Outcome& outcome, const MonitorSnapshot& snapshot);
    struct HardwareCodes {
        u32 cpu, chipset, floppy, joystick, max_speed;
    };
    static HardwareCodes hardware_of(const MonitorSnapshot& snapshot);
    static MonitorRequest hardware_request(const HardwareCodes& codes);
    static void add_processor_speed(Text<80>& text, u32 tenths, u32 running_cpu);
    static MonitorRequest click_hardware(MonitorAction action, u32 index,
                                         const MonitorSnapshot& snapshot);
    static constexpr u32 flipped_tick(u32 code) { return code == 0 ? 1 : 0; }
    static u32 cpu_of(const MonitorSnapshot& snapshot);
    static u32 chipset_of(const MonitorSnapshot& snapshot);
    static u32 floppy_of(const MonitorSnapshot& snapshot);
    static u32 joystick_of(const MonitorSnapshot& snapshot);
    void mark_pressed(MonitorView& view) const;
    MonitorRequest theme_request(const MonitorSnapshot& snapshot, u32 theme);
    MonitorRequest page_request(bool forward);
    static const char* theme_name(u32 theme);
    static void add_button(MonitorView& view, const Rect& box, const char* label,
                           MonitorAction action, bool disabled);
    void add_scroller(MonitorView& view, const Rect& box, u32 total, u32 scroll) const;
    void add_drive(MonitorView& view, u32 drive, const MonitorSnapshot& snapshot);
    static void clamp_scroll(u32& scroll, u32 total, u32 visible);
    void scroll_by(u32& scroll, i64 delta, u32 total) const;

    MonitorRequest mouse_press(const MonitorMouse& mouse_state, const MonitorSnapshot& snapshot,
                               const MonitorView& view);
    MonitorRequest mouse_release(const MonitorMouse& mouse_state, const MonitorSnapshot& snapshot,
                                 const MonitorView& view);
    MonitorRequest press_indexed(const MonitorMouse& mouse_state, MonitorAction action, u32 index,
                                 const MonitorSnapshot& snapshot);
    void press_scroller(const MonitorMouse& mouse_state, const MonitorSnapshot& snapshot,
                        const MonitorPart& part);
    void drag_scroller(i32 y, const MonitorSnapshot& snapshot, const MonitorView& view);
    void scroll_by_wheel(i32 wheel, const MonitorSnapshot& snapshot);

    static u32 scrolled(u32 scroll, u32 index, u32 total, u32 visible);

    KeyDecoder decoder_{};
    Mode mode_ = Mode::Main;
    Focus focus_ = Focus::Tasks;
    Confirm confirm_ = Confirm::None;
    u32 confirm_slot_ = 0;
    u32 confirm_addr_ = 0;
    u32 confirm_drive_ = 0;
    u32 selected_addr_ = 0;
    bool has_selection_ = false;
    u32 task_index_ = 0;
    u32 task_scroll_ = 0;
    u32 drive_index_ = 0;
    u32 browser_drive_ = 0;
    u32 browser_index_ = 0;
    u32 browser_scroll_ = 0;
    char browser_path_[kPathBytes]{};
    // What the browser lists: floppy images for a drive, archives to mount.
    MonitorFilter browser_filter_ = MonitorFilter::Images;
    u32 inspect_addr_ = 0;
    bool follow_selection_ = false;
    // The height of the processor group in the snapshot looked at last.
    i32 cpu_height_ = kCpuGroupHeight;
    i32 mouse_x_ = 0;
    i32 mouse_y_ = 0;
    u8 mouse_buttons_ = 0;
    bool mouse_pressed_ = false;
    MonitorAction press_action_ = MonitorAction::None;
    MonitorPartKind press_kind_ = MonitorPartKind::Window;
    u32 press_index_ = 0;
    bool scroll_drag_ = false;
    bool volume_drag_ = false;
    i32 drag_offset_ = 0;
    bool click_valid_ = false;
    MonitorAction click_action_ = MonitorAction::None;
    u32 click_key_ = 0;
    u64 click_us_ = 0;
    Tab tab_ = Tab::Monitor;
    NetworkPage network_;
    DisksPage disks_;
    // The browser was opened from the Disks tab and returns to it.
    bool browser_from_disks_ = false;
    MonitorTheme theme_ = chrome::kDefaultTheme;
    PreviewPages pages_{chrome::kThemeCount};
    u32 preview_first_ = 0;

    friend struct MonitorUiTest;
};

inline void MonitorUi::reset() {
    decoder_.reset();
    tab_ = Tab::Monitor;
    network_.reset();
    disks_.reset();
    browser_from_disks_ = false;
    mode_ = Mode::Main;
    focus_ = Focus::Tasks;
    confirm_ = Confirm::None;
    confirm_slot_ = 0;
    confirm_addr_ = 0;
    confirm_drive_ = 0;
    selected_addr_ = 0;
    has_selection_ = false;
    task_index_ = 0;
    task_scroll_ = 0;
    drive_index_ = 0;
    browser_drive_ = 0;
    browser_index_ = 0;
    browser_scroll_ = 0;
    browser_path_[0] = '\0';
    browser_filter_ = MonitorFilter::Images;
    inspect_addr_ = 0;
    follow_selection_ = false;
    cpu_height_ = kCpuGroupHeight;
    mouse_x_ = 0;
    mouse_y_ = 0;
    mouse_buttons_ = 0;
    mouse_pressed_ = false;
    press_action_ = MonitorAction::None;
    press_index_ = 0;
    scroll_drag_ = false;
    volume_drag_ = false;
    drag_offset_ = 0;
    click_valid_ = false;
    click_action_ = MonitorAction::None;
    click_key_ = 0;
    click_us_ = 0;
    // The theme in force is kept, so the page that shows it comes back.
    preview_first_ = pages_.first_of(static_cast<u32>(theme_));
}

inline MonitorUi::Key MonitorUi::decode_key(const u8* data, usize count, usize& index) {
    const u8 byte = data[index++];
    if (byte == 0x9B && index < count) {
        switch (data[index++]) {
        case 'A':
        case 'T':
            return {KeyCode::Up, 0};
        case 'B':
        case 'S':
            return {KeyCode::Down, 0};
        case 'C':
            return {KeyCode::Right, 0};
        case 'D':
            return {KeyCode::Left, 0};
        default:
            break;
        }
        // The keys of the editing pad: a number and a tilde, the first byte
        // after the introducer already taken.
        usize first = index - 1;
        u32 number = 0;
        while (first < count && data[first] >= '0' && data[first] <= '9') {
            number = number * 10 + static_cast<u32>(data[first] - '0');
            ++first;
        }
        if (first == index - 1 || first >= count || data[first] != '~') {
            return {};
        }
        index = first + 1;
        switch (number) {
        case 41:
            return {KeyCode::PageUp, 0};
        case 42:
            return {KeyCode::PageDown, 0};
        case 43:
            return {KeyCode::Insert, 0};
        case 44:
        case 54:
            return {KeyCode::Home, 0};
        case 45:
        case 55:
            return {KeyCode::End, 0};
        default:
            return {};
        }
    }
    switch (byte) {
    case 0x1B:
        return {KeyCode::Escape, 0};
    case '\t':
        return {KeyCode::Tab, 0};
    case '\n':
    case '\r':
        return {KeyCode::Enter, 0};
    case 0x08:
    case 0x7F:
        return {KeyCode::Backspace, 0};
    default:
        return {KeyCode::Character, static_cast<char>(byte)};
    }
}

inline bool MonitorUi::is_char(const Key& key, char lower) {
    return key.code == KeyCode::Character &&
           (key.ch == lower || key.ch == static_cast<char>(lower - 'a' + 'A'));
}

inline const MonitorTask* MonitorUi::find_task(const MonitorSnapshot& snapshot, u32 task_addr) {
    const u32 total = task_count(snapshot);
    for (u32 i = 0; i < total; ++i) {
        if (snapshot.tasks[i].task_addr == task_addr) {
            return &snapshot.tasks[i];
        }
    }
    return nullptr;
}

inline u32 MonitorUi::task_count(const MonitorSnapshot& snapshot) {
    return snapshot.task_count < MonitorSnapshot::kMaxRows ? snapshot.task_count
                                                           : MonitorSnapshot::kMaxRows;
}

// The machine stopped after a failure: no task runs, and nothing that needs
// one, such as a disk put in a drive, can be done.
inline bool MonitorUi::stopped(const MonitorSnapshot& snapshot) {
    return snapshot.failure_lines != 0;
}

inline u32 MonitorUi::entry_count(const MonitorSnapshot& snapshot) {
    return snapshot.listing.count < MonitorSnapshot::kMaxEntries ? snapshot.listing.count
                                                                 : MonitorSnapshot::kMaxEntries;
}

inline const char* MonitorUi::state_text(const MonitorTask& task) {
    if (task.suspended) {
        return "susp";
    }
    switch (task.state) {
    case TaskState::Running:
        return "run";
    case TaskState::Ready:
        return "ready";
    case TaskState::Waiting:
        return "wait";
    case TaskState::Free:
        return "free";
    case TaskState::Removed:
        return "rem";
    }
    return "?";
}

inline void MonitorUi::copy_text(char* destination, const char* source) {
    u32 i = 0;
    for (; source[i] != '\0' && i + 1 < kPathBytes; ++i) {
        destination[i] = source[i];
    }
    destination[i] = '\0';
}

inline u32 MonitorUi::text_length(const char* text) {
    u32 length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

inline void MonitorUi::parent_path(char* path) {
    const u32 length = text_length(path);
    u32 slash = length;
    u32 colon = length;
    for (u32 i = 0; i < length; ++i) {
        if (path[i] == '/') {
            slash = i;
        } else if (path[i] == ':') {
            colon = i;
        }
    }
    u32 keep = 0;
    if (slash != length) {
        keep = slash;
    } else if (length != 0 && path[length - 1] == ':') {
        keep = 0;
    } else if (colon != length) {
        keep = colon + 1;
    }
    path[keep] = '\0';
}

template <u32 Capacity>
inline void MonitorUi::join_path(Text<Capacity>& text, const char* parent, const char* name) {
    text.add(parent);
    if (parent[0] != '\0' && parent[text_length(parent) - 1] != ':') {
        text.add('/');
    }
    text.add(name);
}

template <u32 Capacity>
inline void MonitorUi::add_human(Text<Capacity>& text, u64 bytes) {
    if (bytes >= (1ull << 30)) {
        u64 whole = bytes >> 30;
        u64 tenths = ((bytes & ((1ull << 30) - 1)) * 10 + (1ull << 29)) >> 30;
        if (tenths == 10) {
            ++whole;
            tenths = 0;
        }
        text.add_padded(whole, 1, ' ');
        text.add('.');
        text.add(static_cast<char>('0' + tenths));
        text.add(" GiB");
    } else if (bytes >= (1ull << 20)) {
        text.add_padded(bytes >> 20, 1, ' ');
        text.add(" MiB");
    } else if (bytes >= 1024) {
        text.add_padded(bytes >> 10, 1, ' ');
        text.add(" KiB");
    } else {
        text.add_padded(bytes, 1, ' ');
        text.add(" B");
    }
}

template <u32 Capacity>
inline void MonitorUi::add_cpu(Text<Capacity>& text, u32 permille) {
    const u32 clamped = permille > 1000 ? 1000 : permille;
    const u32 whole = clamped / 10;
    if (whole < 10) {
        text.add(' ');
    }
    text.add_padded(whole, 1, ' ');
    text.add('.');
    text.add(static_cast<char>('0' + clamped % 10));
}

template <u32 Capacity>
inline void MonitorUi::add_task_name(const MonitorSnapshot& snapshot, Text<Capacity>& text,
                                     u32 task_addr) {
    const MonitorTask* task = find_task(snapshot, task_addr);
    text.add(task != nullptr ? task->name : "(gone)");
}

inline MonitorRequest MonitorUi::task_request(MonitorOp op, u32 slot, u32 task_addr) {
    MonitorRequest request{};
    request.op = op;
    request.slot = slot;
    request.task_addr = task_addr;
    return request;
}

inline MonitorRequest MonitorUi::drive_request(MonitorOp op, u32 drive) {
    MonitorRequest request{};
    request.op = op;
    request.drive = drive;
    return request;
}

inline MonitorRequest MonitorUi::path_request(MonitorOp op, u32 drive, const char* path) {
    MonitorRequest request{};
    request.op = op;
    request.drive = drive;
    copy_text(request.path, path);
    return request;
}

inline u32 MonitorUi::cpu_count(const MonitorSnapshot& snapshot) {
    const u32 room = snapshot.cpus.size();
    return snapshot.cpu_count < room ? snapshot.cpu_count : room;
}

inline i32 MonitorUi::cpu_group_height(u32 cores) {
    const CpuGrid& grid = cpu_grid(cores);
    const u32 per_cell = cores_per_cell(cores);
    const u32 cells = (cores + per_cell - 1) / per_cell;
    const u32 rows = (cells + grid.columns - 1) / grid.columns;
    const i32 needed = kCpuCellTop + static_cast<i32>(rows - 1) * grid.row_pitch +
                       grid.gauge_height + 5;
    return rows != 0 && needed > kCpuGroupHeight ? needed : kCpuGroupHeight;
}

inline MonitorRequest MonitorUi::cores_request(const MonitorSnapshot& snapshot) {
    return task_request(snapshot.one_core ? MonitorOp::AllCores : MonitorOp::OneCore, 0, 0);
}

inline u32 MonitorUi::volume_of(const MonitorSnapshot& snapshot) {
    return snapshot.volume < kVolumeMax ? snapshot.volume : kVolumeMax;
}

// A new level ends a mute; the level it already has asks for nothing.
inline MonitorRequest MonitorUi::volume_request(const MonitorSnapshot& snapshot, u32 level) {
    MonitorRequest request{};
    if (level != volume_of(snapshot)) {
        request.op = MonitorOp::SetVolume;
        request.volume = level;
    }
    return request;
}

inline MonitorRequest MonitorUi::mute_request(const MonitorSnapshot& snapshot) {
    MonitorRequest request{};
    request.op = MonitorOp::SetVolume;
    request.volume = volume_of(snapshot);
    request.muted = !snapshot.muted;
    return request;
}

inline void MonitorUi::sync(const MonitorSnapshot& snapshot) {
    cpu_height_ = cpu_group_height(cpu_count(snapshot));
    const u32 total = task_count(snapshot);
    if (total == 0) {
        task_index_ = 0;
        has_selection_ = false;
    } else {
        u32 index = total;
        if (has_selection_) {
            for (u32 i = 0; i < total; ++i) {
                if (snapshot.tasks[i].task_addr == selected_addr_) {
                    index = i;
                    break;
                }
            }
        }
        if (index == total) {
            index = task_index_ < total ? task_index_ : total - 1;
        }
        task_index_ = index;
        selected_addr_ = snapshot.tasks[index].task_addr;
        has_selection_ = true;
    }
    if (mode_ == Mode::Inspect && find_task(snapshot, inspect_addr_) == nullptr) {
        mode_ = Mode::Main;
        focus_ = Focus::Tasks;
        follow_selection_ = true;
    }
    if ((confirm_ == Confirm::Suspend || confirm_ == Confirm::End) &&
        find_task(snapshot, confirm_addr_) == nullptr) {
        confirm_ = Confirm::None;
    }
    if (confirm_ == Confirm::Eject && !snapshot.drives[confirm_drive_].inserted) {
        confirm_ = Confirm::None;
    }
    if (mode_ == Mode::Browser) {
        const u32 entries = entry_count(snapshot);
        if (entries == 0) {
            browser_index_ = 0;
        } else if (browser_index_ >= entries) {
            browser_index_ = entries - 1;
        }
    }
}

inline MonitorRequest MonitorUi::key_report(const u8 report[8],
                                             const MonitorSnapshot& snapshot) {
    sync(snapshot);
    // A key must not leave an earlier mouse press to fire on its release.
    mouse_pressed_ = false;
    scroll_drag_ = false;
    volume_drag_ = false;
    click_valid_ = false;
    u8 decoded[32];
    const usize count = decoder_.feed(report, decoded, sizeof decoded);
    usize index = 0;
    // One request, returned from one place, so that it is built where the
    // caller keeps it, and the caller's wipe reaches the passphrase a join
    // carries.
    MonitorRequest request{};
    if (confirm_ != Confirm::None) {
        if (index < count) {
            request = finish_confirm(decode_key(decoded, count, index));
        }
    } else {
        while (index < count) {
            request = handle_key(decode_key(decoded, count, index), snapshot);
            if (request.op != MonitorOp::None) {
                break;
            }
            if (confirm_ != Confirm::None && index < count) {
                request = finish_confirm(decode_key(decoded, count, index));
                break;
            }
        }
    }
    // The characters typed into the password field.
    crypto::secure_zero(decoded, sizeof decoded);
    return request;
}

inline NetworkPage::Key MonitorUi::page_key(KeyCode code) {
    switch (code) {
    case KeyCode::Up:
        return NetworkPage::Key::Up;
    case KeyCode::Down:
        return NetworkPage::Key::Down;
    case KeyCode::Tab:
        return NetworkPage::Key::Tab;
    case KeyCode::Enter:
        return NetworkPage::Key::Enter;
    case KeyCode::Escape:
        return NetworkPage::Key::Escape;
    case KeyCode::Backspace:
        return NetworkPage::Key::Backspace;
    case KeyCode::Left:
    case KeyCode::Right:
    case KeyCode::Home:
    case KeyCode::End:
    case KeyCode::PageUp:
    case KeyCode::PageDown:
    case KeyCode::Insert:
    case KeyCode::Character:
        return NetworkPage::Key::Character;
    }
    return NetworkPage::Key::Character;
}

inline MonitorRequest MonitorUi::handle_network(const Key& key,
                                                const MonitorSnapshot& snapshot) {
    MonitorRequest request{};
    if (network_.key(page_key(key.code), key.ch, snapshot, request) ==
        NetworkPage::Result::Leave) {
        tab_ = Tab::Monitor;
    }
    return request;
}

inline MonitorRequest MonitorUi::handle_key(const Key& key, const MonitorSnapshot& snapshot) {
    // A field takes every key, so that digits are typed rather than pick tabs.
    if (tab_ == Tab::Network && network_.editing()) {
        return handle_network(key, snapshot);
    }
    if (key.code == KeyCode::Character) {
        if (key.ch == '1') {
            tab_ = Tab::Monitor;
            return MonitorRequest{};
        }
        if (key.ch == '2') {
            tab_ = Tab::Settings;
            return MonitorRequest{};
        }
        if (key.ch == '3') {
            tab_ = Tab::Network;
            return MonitorRequest{};
        }
        if (key.ch == '4') {
            tab_ = Tab::Hardware;
            return MonitorRequest{};
        }
        if (key.ch == '5') {
            tab_ = Tab::Disks;
            return MonitorRequest{};
        }
        if (key.ch == 't') {
            return theme_request(snapshot, pages_.step(static_cast<u32>(theme_), true));
        }
        if (key.ch == 'T') {
            return theme_request(snapshot, pages_.step(static_cast<u32>(theme_), false));
        }
    }
    if (tab_ == Tab::Network) {
        return handle_network(key, snapshot);
    }
    if (tab_ == Tab::Settings) {
        switch (key.code) {
        case KeyCode::Up:
        case KeyCode::Left:
            return theme_request(snapshot, pages_.step(static_cast<u32>(theme_), false));
        case KeyCode::Down:
        case KeyCode::Right:
            return theme_request(snapshot, pages_.step(static_cast<u32>(theme_), true));
        case KeyCode::Escape:
            tab_ = Tab::Monitor;
            return MonitorRequest{};
        default:
            return MonitorRequest{};
        }
    }
    if (tab_ == Tab::Hardware) {
        return handle_hardware(key, snapshot);
    }
    if (tab_ == Tab::Disks) {
        return handle_disks(key, snapshot);
    }
    if (is_char(key, 'c') && snapshot.task_cores > 1) {
        return cores_request(snapshot);
    }
    if (snapshot.sound_present && key.code == KeyCode::Character) {
        if (key.ch == '+') {
            return volume_request(snapshot, louder(volume_of(snapshot)));
        }
        if (key.ch == '-') {
            return volume_request(snapshot, quieter(volume_of(snapshot)));
        }
        if (is_char(key, 'm')) {
            return mute_request(snapshot);
        }
    }
    switch (mode_) {
    case Mode::Main:
        return handle_main(key, snapshot);
    case Mode::Browser:
        return handle_browser(key, snapshot);
    case Mode::Inspect:
        if (key.code == KeyCode::Escape) {
            mode_ = Mode::Main;
            focus_ = Focus::Tasks;
            follow_selection_ = true;
        }
        return MonitorRequest{};
    }
    return MonitorRequest{};
}

inline MonitorRequest MonitorUi::handle_main(const Key& key, const MonitorSnapshot& snapshot) {
    if (key.code == KeyCode::Escape) {
        return task_request(MonitorOp::Close, 0, 0);
    }
    if (key.code == KeyCode::Tab) {
        focus_ = focus_ == Focus::Tasks ? Focus::Drives : Focus::Tasks;
        return MonitorRequest{};
    }
    if (is_char(key, 'r')) {
        confirm_ = Confirm::Reboot;
        return MonitorRequest{};
    }
    if (focus_ == Focus::Tasks) {
        switch (key.code) {
        case KeyCode::Up:
            move_task(-1, snapshot);
            return MonitorRequest{};
        case KeyCode::Down:
            move_task(1, snapshot);
            return MonitorRequest{};
        case KeyCode::Enter:
            return inspect_selected(snapshot);
        default:
            break;
        }
        if (is_char(key, 's')) {
            return suspend_or_resume(snapshot);
        }
        if (is_char(key, 'k')) {
            begin_task_confirm(Confirm::End, snapshot);
        }
        return MonitorRequest{};
    }
    switch (key.code) {
    case KeyCode::Up:
    case KeyCode::Left:
        move_drive(-1);
        return MonitorRequest{};
    case KeyCode::Down:
    case KeyCode::Right:
        move_drive(1);
        return MonitorRequest{};
    case KeyCode::Enter:
        return open_browser(snapshot);
    default:
        break;
    }
    if (is_char(key, 'e')) {
        return eject_selected(snapshot);
    }
    return MonitorRequest{};
}

inline MonitorRequest MonitorUi::handle_browser(const Key& key, const MonitorSnapshot& snapshot) {
    if (key.code == KeyCode::Escape) {
        browser_cancel();
        return MonitorRequest{};
    }
    if (key.code == KeyCode::Up) {
        if (browser_index_ > 0) {
            --browser_index_;
            follow_selection_ = true;
        }
        return MonitorRequest{};
    }
    if (key.code == KeyCode::Down) {
        if (browser_index_ + 1 < entry_count(snapshot)) {
            ++browser_index_;
            follow_selection_ = true;
        }
        return MonitorRequest{};
    }
    if (key.code == KeyCode::Backspace) {
        return browser_parent();
    }
    if (key.code == KeyCode::Enter) {
        return browser_enter(snapshot);
    }
    return MonitorRequest{};
}

inline MonitorRequest MonitorUi::browser_enter(const MonitorSnapshot& snapshot) {
    if (browser_index_ >= entry_count(snapshot)) {
        return MonitorRequest{};
    }
    const MonitorEntry& entry = snapshot.listing.entries[browser_index_];
    Text<kPathBytes> path;
    join_path(path, browser_path_, entry.name);
    follow_selection_ = true;
    if (entry.is_dir) {
        copy_text(browser_path_, path.text);
        browser_index_ = 0;
        browser_scroll_ = 0;
        return list_request(path.text);
    }
    mode_ = Mode::Main;
    focus_ = Focus::Drives;
    leave_browser();
    if (browser_filter_ == MonitorFilter::Archives) {
        return path_request(MonitorOp::MountArchive, 0, path.text);
    }
    return path_request(MonitorOp::Insert, browser_drive_, path.text);
}

inline MonitorRequest MonitorUi::browser_parent() {
    if (browser_path_[0] == '\0') {
        return MonitorRequest{};
    }
    parent_path(browser_path_);
    browser_index_ = 0;
    browser_scroll_ = 0;
    follow_selection_ = true;
    return list_request(browser_path_);
}

// The request for the listing of a browser path, with what the browser shows.
inline MonitorRequest MonitorUi::list_request(const char* path) const {
    MonitorRequest request = path_request(MonitorOp::ListDirectory, browser_drive_, path);
    request.filter = static_cast<u8>(browser_filter_);
    return request;
}

inline void MonitorUi::browser_cancel() {
    mode_ = Mode::Main;
    focus_ = Focus::Drives;
    follow_selection_ = true;
    leave_browser();
}

// Back to the tab the browser was opened from.
inline void MonitorUi::leave_browser() {
    if (browser_from_disks_) {
        browser_from_disks_ = false;
        tab_ = Tab::Disks;
    }
}

inline MonitorRequest MonitorUi::finish_confirm(const Key& key) {
    const Confirm pending = confirm_;
    confirm_ = Confirm::None;
    if (!is_char(key, 'y')) {
        return MonitorRequest{};
    }
    switch (pending) {
    case Confirm::Suspend:
        return task_request(MonitorOp::Suspend, confirm_slot_, confirm_addr_);
    case Confirm::End:
        return task_request(MonitorOp::End, confirm_slot_, confirm_addr_);
    case Confirm::Reboot:
        // Shift held on the answer asks for the machine reset.
        return task_request(key.ch == 'Y' ? MonitorOp::Reset : MonitorOp::Reboot, 0, 0);
    case Confirm::Eject:
        return drive_request(MonitorOp::Eject, confirm_drive_);
    case Confirm::None:
        break;
    }
    return MonitorRequest{};
}

inline void MonitorUi::move_task(i32 delta, const MonitorSnapshot& snapshot) {
    const u32 total = task_count(snapshot);
    if (total == 0) {
        return;
    }
    if (delta < 0) {
        if (task_index_ > 0) {
            --task_index_;
        }
    } else if (task_index_ + 1 < total) {
        ++task_index_;
    }
    selected_addr_ = snapshot.tasks[task_index_].task_addr;
    has_selection_ = true;
    follow_selection_ = true;
}

inline void MonitorUi::move_drive(i32 delta) {
    if (delta < 0) {
        if (drive_index_ > 0) {
            --drive_index_;
        }
    } else if (drive_index_ + 1 < MonitorSnapshot::kDriveCount) {
        ++drive_index_;
    }
}

inline MonitorRequest MonitorUi::inspect_selected(const MonitorSnapshot& snapshot) {
    if (task_count(snapshot) == 0) {
        return MonitorRequest{};
    }
    const MonitorTask& task = snapshot.tasks[task_index_];
    inspect_addr_ = task.task_addr;
    mode_ = Mode::Inspect;
    focus_ = Focus::Tasks;
    follow_selection_ = true;
    return task_request(MonitorOp::Inspect, task.slot, task.task_addr);
}

inline MonitorRequest MonitorUi::suspend_or_resume(const MonitorSnapshot& snapshot) {
    if (task_count(snapshot) == 0) {
        return MonitorRequest{};
    }
    const MonitorTask& task = snapshot.tasks[task_index_];
    if (task.suspended) {
        return task_request(MonitorOp::Resume, task.slot, task.task_addr);
    }
    begin_task_confirm(Confirm::Suspend, snapshot);
    return MonitorRequest{};
}

inline void MonitorUi::begin_task_confirm(Confirm confirm, const MonitorSnapshot& snapshot) {
    if (task_count(snapshot) == 0) {
        return;
    }
    const MonitorTask& task = snapshot.tasks[task_index_];
    confirm_ = confirm;
    confirm_slot_ = task.slot;
    confirm_addr_ = task.task_addr;
}

inline MonitorRequest MonitorUi::eject_selected(const MonitorSnapshot& snapshot) {
    if (!snapshot.drives[drive_index_].inserted) {
        return MonitorRequest{};
    }
    if (drive_index_ == 0) {
        confirm_ = Confirm::Eject;
        confirm_drive_ = 0;
        return MonitorRequest{};
    }
    return drive_request(MonitorOp::Eject, drive_index_);
}

inline MonitorRequest MonitorUi::open_browser(const MonitorSnapshot& snapshot) {
    if (stopped(snapshot)) {
        return MonitorRequest{};
    }
    browser_drive_ = drive_index_;
    browser_filter_ = MonitorFilter::Images;
    browser_path_[0] = '\0';
    browser_index_ = 0;
    browser_scroll_ = 0;
    mode_ = Mode::Browser;
    focus_ = Focus::Drives;
    follow_selection_ = true;
    return list_request("");
}

// The browser over the places an archive can lie, for a mount.
inline MonitorRequest MonitorUi::open_archive_browser(const MonitorSnapshot& snapshot) {
    if (stopped(snapshot)) {
        return MonitorRequest{};
    }
    browser_filter_ = MonitorFilter::Archives;
    browser_path_[0] = '\0';
    browser_index_ = 0;
    browser_scroll_ = 0;
    mode_ = Mode::Browser;
    focus_ = Focus::Drives;
    follow_selection_ = true;
    return list_request("");
}

template <u32 Capacity>
inline void MonitorUi::add_memory_chip(const MonitorSnapshot& snapshot, Text<Capacity>& text) {
    text.add("chip ");
    text.add_padded(snapshot.chip_free >> 20, 1, ' ');
    text.add('/');
    text.add_padded(snapshot.chip_total >> 20, 1, ' ');
    text.add(" MiB   fast ");
    text.add_padded(snapshot.fast_free >> 20, 1, ' ');
    text.add('/');
    text.add_padded(snapshot.fast_total >> 20, 1, ' ');
    text.add(" MiB");
}

template <u32 Capacity>
inline void MonitorUi::add_memory_kernel(const MonitorSnapshot& snapshot, Text<Capacity>& text) {
    text.add("kernel ");
    add_human(text, snapshot.heap_used);
    text.add('/');
    add_human(text, snapshot.heap_size);
    text.add("     free ");
    add_human(text, snapshot.physical_free);
    text.add("     code ");
    text.add_padded(snapshot.code_used >> 10, 1, ' ');
    text.add('/');
    text.add_padded(snapshot.code_total >> 10, 1, ' ');
    text.add(" KiB");
}

// The first row a list shows, moved no further than it takes to keep the
// selection in view.
inline u32 MonitorUi::scrolled(u32 scroll, u32 index, u32 total, u32 visible) {
    if (total <= visible) {
        return 0;
    }
    if (index < scroll) {
        scroll = index;
    } else if (index >= scroll + visible) {
        scroll = index - visible + 1;
    }
    return scroll > total - visible ? total - visible : scroll;
}

template <u32 Capacity>
inline void MonitorUi::copy_into(char (&destination)[Capacity], const char* source) {
    u32 i = 0;
    for (; source[i] != '\0' && i + 1 < Capacity; ++i) {
        destination[i] = source[i];
    }
    destination[i] = '\0';
}

template <u32 Capacity>
inline void MonitorUi::add_confirm_question(const MonitorSnapshot& snapshot,
                                            Text<Capacity>& text) {
    switch (confirm_) {
    case Confirm::Suspend:
        text.add("Confirm suspend of ");
        add_task_name(snapshot, text, confirm_addr_);
        break;
    case Confirm::End:
        text.add("Confirm end of ");
        add_task_name(snapshot, text, confirm_addr_);
        break;
    case Confirm::Reboot:
        text.add("Confirm reboot (Shift+Y resets the machine)");
        break;
    case Confirm::Eject:
        text.add("Confirm eject of DF");
        text.add_padded(confirm_drive_, 1, ' ');
        break;
    case Confirm::None:
        break;
    }
}

inline void MonitorUi::add_task_fields(const MonitorTask& task, Text<80>& text) {
    text.add("  ");
    text.add_field(task.name, 20);
    // The flags stand left-aligned in a column of their own: F holds
    // Forbid, D holds Disable, H owns the machine.
    Text<8> flags;
    flags.add(task.forbid ? "F" : "");
    flags.add(task.disable ? "D" : "");
    flags.add(task.owns_machine ? "H" : "");
    text.add_field(flags.text, 5);
    text.add(' ');
    text.add_field(state_text(task), 5);
    text.add(' ');
    text.add(' ');
    Text<8> priority;
    priority.add_signed(task.priority, 3, ' ');
    text.add_field(priority.text, 3);
    text.add(' ');
    text.add(' ');
    char core[kMonitorCoreText];
    monitor_core_text(task, core);
    text.add_right(core, 4);
    text.add(' ');
    text.add(' ');
    Text<8> cpu;
    add_cpu(cpu, task.cpu_permille);
    text.add_right(cpu.text, 5);
}

inline MonitorPart* MonitorUi::add_part(MonitorView& view, MonitorPartKind kind,
                                        const Rect& box) {
    if (view.count >= MonitorView::kMaxParts) {
        return nullptr;
    }
    MonitorPart* part = &view.parts[view.count++];
    *part = MonitorPart{};
    part->kind = kind;
    part->box = box;
    return part;
}

inline void MonitorUi::add_group(MonitorView& view, const Rect& box, const char* title) {
    if (MonitorPart* part = add_part(view, MonitorPartKind::Group, box)) {
        copy_into(part->text, title);
    }
}

inline void MonitorUi::add_text_part(MonitorView& view, const Rect& box, const char* text,
                                     bool warning, bool right) {
    if (MonitorPart* part = add_part(view, MonitorPartKind::Text, box)) {
        copy_into(part->text, text);
        part->warning = warning;
        part->align = right ? 1 : 0;
    }
}

// The tabs at the right of the title bar.
inline void MonitorUi::add_tabs(MonitorView& view) {
    for (u32 i = 0; i < kTabCount; ++i) {
        if (MonitorPart* part = add_part(view, MonitorPartKind::Tab, kTabBox[i])) {
            part->action = MonitorAction::Tab;
            part->index = static_cast<u16>(i);
            part->selected = tab_ == static_cast<Tab>(i);
            copy_into(part->text, kTabText[i]);
        }
    }
}

// The Settings tab: the theme choice and its four previews, then the tabs
// and the warning.
inline void MonitorUi::layout_settings(MonitorView& view, const MonitorSnapshot& snapshot) {
    if (MonitorPart* part = add_part(view, MonitorPartKind::Window, window_box())) {
        copy_into(part->text, "System");
    }
    const Rect close = chrome::close_button_box();
    const Rect window = window_box();
    if (MonitorPart* part =
            add_part(view, MonitorPartKind::Button,
                     Rect{window.x0 + close.x0, window.y0 + close.y0, window.x0 + close.x1,
                          window.y0 + close.y1})) {
        part->action = MonitorAction::Close;
    }
    add_group(view, kThemeGroup, "THEME");
    view.preview_first = static_cast<u8>(preview_first_);
    const u32 shown = pages_.shown(preview_first_);
    for (u32 slot = 0; slot < shown; ++slot) {
        const u32 i = preview_first_ + slot;
        const i32 x = kPreviewLeft + static_cast<i32>(slot) * kPreviewGap;
        if (MonitorPart* part =
                add_part(view, MonitorPartKind::Preview,
                         Rect{x, kPreviewTop, x + kPreviewWidth - 1,
                              kPreviewTop + kPreviewHeight - 1})) {
            part->action = MonitorAction::Theme;
            part->index = static_cast<u16>(i);
            part->selected = theme_ == static_cast<MonitorTheme>(i);
        }
        if (MonitorPart* part =
                add_part(view, MonitorPartKind::Button,
                         Rect{x, kPreviewButtonTop, x + kPreviewWidth - 1,
                              kPreviewButtonTop + kPreviewButtonHeight - 1})) {
            part->action = MonitorAction::Theme;
            part->index = static_cast<u16>(i);
            part->selected = theme_ == static_cast<MonitorTheme>(i);
            copy_into(part->text, theme_name(i));
        }
    }
    add_text_part(view, Rect{26, 174, 449, 183},
                  "Pick a theme here, or step through them with t and T.", false);
    add_text_part(view, Rect{26, 185, 369, 194},
                  "The colours follow the Palette preferences.", false);
    if (pages_.paged()) {
        add_button(view, kPageBack, "<", MonitorAction::PreviewPage, false);
        Text<16> number;
        number.add_padded(pages_.number(preview_first_), 1, '0');
        number.add('/');
        number.add_padded(pages_.pages(), 1, '0');
        add_text_part(view, kPageText, number.text, false);
        add_button(view, kPageOn, ">", MonitorAction::PreviewPage, false);
        view.parts[view.count - 1].index = 1;
    }
    add_text_part(view, Rect{26, 204, 613, 213},
                  network_page_detail::save_status_text(snapshot.network),
                  snapshot.network.save_failures > 0);
    add_tabs(view);
}

// The Network tab: the wired page, then the tabs.
inline void MonitorUi::layout_network(MonitorView& view, const MonitorSnapshot& snapshot) {
    if (MonitorPart* part = add_part(view, MonitorPartKind::Window, window_box())) {
        copy_into(part->text, "System");
    }
    const Rect close = chrome::close_button_box();
    const Rect window = window_box();
    if (MonitorPart* part =
            add_part(view, MonitorPartKind::Button,
                     Rect{window.x0 + close.x0, window.y0 + close.y0, window.x0 + close.x1,
                          window.y0 + close.y1})) {
        part->action = MonitorAction::Close;
    }
    network_.layout(view, snapshot);
    add_tabs(view);
}

// The Disks tab, then the tabs and the question of a confirm.
inline void MonitorUi::layout_disks(MonitorView& view, const MonitorSnapshot& snapshot) {
    if (MonitorPart* part = add_part(view, MonitorPartKind::Window, window_box())) {
        copy_into(part->text, "System");
    }
    const Rect close = chrome::close_button_box();
    const Rect window = window_box();
    if (MonitorPart* part =
            add_part(view, MonitorPartKind::Button,
                     Rect{window.x0 + close.x0, window.y0 + close.y0, window.x0 + close.x1,
                          window.y0 + close.y1})) {
        part->action = MonitorAction::Close;
    }
    disks_.layout(view, snapshot);
    add_tabs(view);
    add_confirm_dialog(view, snapshot);
}

inline MonitorRequest MonitorUi::handle_disks(const Key& key, const MonitorSnapshot& snapshot) {
    DisksPage::Key code = DisksPage::Key::Character;
    switch (key.code) {
    case KeyCode::Up:
    case KeyCode::Left:
        code = DisksPage::Key::Up;
        break;
    case KeyCode::Down:
    case KeyCode::Right:
        code = DisksPage::Key::Down;
        break;
    case KeyCode::Home:
        code = DisksPage::Key::Home;
        break;
    case KeyCode::End:
        code = DisksPage::Key::End;
        break;
    case KeyCode::PageUp:
        code = DisksPage::Key::PageUp;
        break;
    case KeyCode::PageDown:
        code = DisksPage::Key::PageDown;
        break;
    case KeyCode::Insert:
        code = DisksPage::Key::Insert;
        break;
    case KeyCode::Enter:
        code = DisksPage::Key::Enter;
        break;
    case KeyCode::Escape:
        code = DisksPage::Key::Escape;
        break;
    case KeyCode::Tab:
    case KeyCode::Backspace:
    case KeyCode::Character:
        break;
    }
    return disks_outcome(disks_.key(code, key.ch, snapshot), snapshot);
}

inline MonitorRequest MonitorUi::disks_outcome(const DisksPage::Outcome& outcome,
                                               const MonitorSnapshot& snapshot) {
    switch (outcome.act) {
    case DisksPage::Act::Leave:
        tab_ = Tab::Monitor;
        break;
    case DisksPage::Act::OpenFloppy: {
        drive_index_ = outcome.drive;
        const MonitorRequest request = open_browser(snapshot);
        if (request.op != MonitorOp::None) {
            browser_from_disks_ = true;
            tab_ = Tab::Monitor;
        }
        return request;
    }
    case DisksPage::Act::OpenArchives: {
        const MonitorRequest request = open_archive_browser(snapshot);
        if (request.op != MonitorOp::None) {
            browser_from_disks_ = true;
            tab_ = Tab::Monitor;
        }
        return request;
    }
    case DisksPage::Act::Eject:
        drive_index_ = outcome.drive;
        return eject_selected(snapshot);
    case DisksPage::Act::Unmount:
        return path_request(MonitorOp::UnmountArchive, 0, outcome.device);
    case DisksPage::Act::CancelUnmount:
        return path_request(MonitorOp::CancelUnmount, 0, outcome.device);
    case DisksPage::Act::None:
        break;
    }
    return MonitorRequest{};
}

// The processor speed line: one decimal of a MHz below 100 MHz, whole MHz from
// there, rounded to the nearest.
inline void MonitorUi::add_processor_speed(Text<80>& text, u32 tenths, u32 running_cpu) {
    if (tenths == 0) {
        text.add("Processor speed: idle");
        return;
    }
    text.add("Processor speed: about ");
    if (tenths < 1000) {
        text.add_padded(tenths / 10, 1, ' ');
        text.add('.');
        text.add(static_cast<char>('0' + tenths % 10));
    } else {
        text.add_padded((static_cast<u64>(tenths) + 5) / 10, 1, ' ');
    }
    text.add(" MHz");
    if (running_cpu == static_cast<u32>(monitor_prefs::CpuChoice::M68000)) {
        text.add(" as a 68000");
    } else if (running_cpu == static_cast<u32>(monitor_prefs::CpuChoice::M68020)) {
        text.add(" as a 68020");
    } else if (running_cpu == static_cast<u32>(monitor_prefs::CpuChoice::M68040)) {
        text.add(" as a 68040");
    }
}

// The Hardware tab: the processor, chip set and floppy speed the next start
// takes, when that is, the running session and its processor speed, and the
// keyboard joystick and maximum speed choices.
inline void MonitorUi::layout_hardware(MonitorView& view, const MonitorSnapshot& snapshot) {
    if (MonitorPart* part = add_part(view, MonitorPartKind::Window, window_box())) {
        copy_into(part->text, "System");
    }
    const Rect close = chrome::close_button_box();
    const Rect window = window_box();
    if (MonitorPart* part =
            add_part(view, MonitorPartKind::Button,
                     Rect{window.x0 + close.x0, window.y0 + close.y0, window.x0 + close.x1,
                          window.y0 + close.y1})) {
        part->action = MonitorAction::Close;
    }
    static constexpr const char* kCpuText[monitor_prefs::kCpuChoices] = {
        "Auto: boot block disks get a 68000, AmigaDOS gets a 68020.",
        "Every disk and program gets a 68000, as an A500 has.",
        "Every disk and program gets a 68020, as an A1200 has.",
        "Every disk and program gets a 68040 with its FPU, as an A4000 has.",
    };
    static constexpr const char* kChipsetText[monitor_prefs::kChipsetChoices] = {
        "The original chip set of the A500 and A2000.",
        "The Enhanced Chip Set of the A500+, A600 and A3000.",
        "The Advanced Graphics Architecture of the A1200 and A4000.",
        "AGA, and Hombre's own features as they come. For now it is AGA.",
    };
    static constexpr const char* kFloppyText[monitor_prefs::kFloppyChoices][2] = {
        {"The floppy drives turn a disk as fast as a", "real drive does."},
        {"The floppy drives turn a disk several times", "faster: loaders finish sooner."},
    };
    static constexpr const char* kJoystickText[monitor_prefs::kJoystickChoices][2] = {
        {"The cursor keys, Space and Right Ctrl are only", "keys of the keyboard."},
        {"The cursor keys, Space and Right Ctrl are the",
         "joystick in port 2 once a program reads it."},
    };
    static constexpr const char* kMaxSpeedText[2] = {
        "Off: A500 (68000), A1200 (68020) or A4000 (68040) speed for programs",
        "that take over the machine. On: no limit.",
    };
    static constexpr const char* kMaxSpeedLiveText =
        "that take over the machine. On: no limit. Takes effect at once.";
    static constexpr const char* kNextStartTag = "At the next start";
    static constexpr const char* kRunningTag = "CPU: next start. Max speed: at once";
    const u32 cpu = cpu_of(snapshot);
    const u32 chipset = chipset_of(snapshot);
    const u32 floppy = floppy_of(snapshot);
    const u32 joystick = joystick_of(snapshot);
    const auto line = [](i32 top) { return Rect{kChoiceLeft, top, kHardwareTextRight, top + 9}; };
    const auto beside = [](i32 top) {
        return Rect{kChoiceTextLeft, top, kHardwareTextRight, top + 9};
    };
    const auto tag = [](const Rect& group) {
        return Rect{kHardwareTagLeft, group.y0 + 3, kHardwareTextRight, group.y0 + 12};
    };
    const auto add_tag = [&](const Rect& group, const char* text) {
        add_text_part(view, tag(group), text, false, true);
    };
    const auto choice_box = [](u32 i, i32 top) {
        const i32 x = kChoiceLeft + static_cast<i32>(i) * (kButtonWidth + kButtonGap);
        return Rect{x, top, x + kButtonWidth - 1, top + kButtonHeight - 1};
    };

    add_group(view, kCpuChoiceGroup, "PROCESSOR");
    add_tag(kCpuChoiceGroup, snapshot.max_speed_live ? kRunningTag : kNextStartTag);
    for (u32 i = 0; i < monitor_prefs::kCpuChoices; ++i) {
        if (MonitorPart* part =
                add_part(view, MonitorPartKind::Button, choice_box(i, kCpuChoiceTop))) {
            part->action = MonitorAction::HardwareCpu;
            part->index = static_cast<u16>(i);
            part->selected = i == cpu;
            copy_into(part->text, monitor_prefs::kCpuLabels[i]);
        }
    }
    if (MonitorPart* part = add_part(view, MonitorPartKind::Tick,
                                     Rect{kMaxSpeedLeft, kMaxSpeedTop,
                                          kMaxSpeedLeft + kMaxSpeedTick - 1,
                                          kMaxSpeedTop + kMaxSpeedTick - 1})) {
        part->action = MonitorAction::HardwareMaxSpeed;
        part->index = 0;
        part->selected = snapshot.max_speed_choice != 0;
    }
    add_text_part(view, Rect{kMaxSpeedLabelLeft, kMaxSpeedTop + 1, kMaxSpeedLabelRight,
                             kMaxSpeedTop + kChoiceTextPitch},
                  "Maximum speed", false);
    add_text_part(view, line(kMaxSpeedNoteTop), kMaxSpeedText[0], false);
    add_text_part(view, line(kMaxSpeedNoteTop + kChoiceTextPitch),
                  snapshot.max_speed_live ? kMaxSpeedLiveText : kMaxSpeedText[1], false);
    add_text_part(view, line(kCpuChoiceGroup.y0 + 65), kCpuText[cpu], false);

    add_group(view, kChipsetChoiceGroup, "CHIP SET");
    add_tag(kChipsetChoiceGroup, kNextStartTag);
    for (u32 i = 0; i < monitor_prefs::kChipsetChoices; ++i) {
        if (MonitorPart* part =
                add_part(view, MonitorPartKind::Button, choice_box(i, kChipsetChoiceTop))) {
            part->action = MonitorAction::HardwareChipset;
            part->index = static_cast<u16>(i);
            part->selected = i == chipset;
            copy_into(part->text, monitor_prefs::kChipsetLabels[i]);
        }
    }
    add_text_part(view, line(kChipsetChoiceGroup.y0 + 45), kChipsetText[chipset], false);
    const bool held = chipset <= static_cast<u32>(monitor_prefs::ChipsetChoice::Ecs);
    add_text_part(view, line(kChipsetChoiceGroup.y0 + 56),
                  held ? "Amiga display modes keep to what these chips show; HOMBRE modes do not."
                       : "AGA registers, 256 colours, 8 bitplanes, HAM8, wide sprites are emulated.",
                  false);
    if (held) {
        add_text_part(view, line(kChipsetChoiceGroup.y0 + 67),
                      "The Workbench screen keeps its colours, as it is Hombre's own.", false);
    }

    add_group(view, kFloppyChoiceGroup, "FLOPPY SPEED");
    add_tag(kFloppyChoiceGroup, kNextStartTag);
    for (u32 i = 0; i < monitor_prefs::kFloppyChoices; ++i) {
        if (MonitorPart* part =
                add_part(view, MonitorPartKind::Button, choice_box(i, kFloppyChoiceTop))) {
            part->action = MonitorAction::HardwareFloppy;
            part->index = static_cast<u16>(i);
            part->selected = i == floppy;
            copy_into(part->text, monitor_prefs::kFloppyLabels[i]);
        }
    }
    add_text_part(view, beside(kFloppyChoiceGroup.y0 + 19), kFloppyText[floppy][0], false);
    add_text_part(view, beside(kFloppyChoiceGroup.y0 + 19 + kChoiceTextPitch),
                  kFloppyText[floppy][1], false);

    const char* const floppyNote =
        snapshot.max_speed_live
            ? "Maximum speed: at once. Rest after a reboot: R on the System Monitor tab."
            : snapshot.hardware_started
                  ? "Takes effect after a reboot: R on the System Monitor tab restarts."
                  : "Takes effect with the next disk started, or after a reboot.";
    add_text_part(view, line(kFloppyChoiceGroup.y1 + 8), floppyNote, false);
    if (snapshot.hardware_started) {
        Text<80> running;
        running.add("Running now: ");
        running.add(monitor_prefs::cpu_label(
            static_cast<monitor_prefs::CpuChoice>(snapshot.running_cpu)));
        if (snapshot.running_auto) {
            running.add(" (Auto)");
        }
        running.add(", ");
        running.add(monitor_prefs::chipset_label(
            static_cast<monitor_prefs::ChipsetChoice>(snapshot.running_chipset)));
        running.add(", ");
        running.add(monitor_prefs::floppy_label(
            static_cast<monitor_prefs::FloppyChoice>(snapshot.running_floppy)));
        if (snapshot.running_max_speed) {
            running.add(", maximum speed");
        } else if (snapshot.running_cpu ==
                   static_cast<u8>(monitor_prefs::CpuChoice::M68000)) {
            running.add(", A500 speed");
        } else if (snapshot.running_cpu ==
                   static_cast<u8>(monitor_prefs::CpuChoice::M68020)) {
            running.add(", A1200 speed");
        } else if (snapshot.running_cpu ==
                   static_cast<u8>(monitor_prefs::CpuChoice::M68040)) {
            running.add(", A4000 speed");
        }
        add_text_part(view, line(kFloppyChoiceGroup.y1 + 18), running.text, false);
        Text<80> speed;
        add_processor_speed(speed, snapshot.running_speed_tenths, snapshot.running_cpu);
        add_text_part(view, line(kFloppyChoiceGroup.y1 + 28), speed.text, false);
    }
    Text<80> next;
    next.add("Next start: ");
    next.add(monitor_prefs::kCpuLabels[cpu]);
    next.add(", ");
    next.add(monitor_prefs::kChipsetLabels[chipset]);
    next.add(", ");
    next.add(monitor_prefs::kFloppyLabels[floppy]);
    // Below the speed line while a session runs, the rows ten apart so that
    // this one ends above the next group's top edge.
    add_text_part(view, line(kFloppyChoiceGroup.y1 + (snapshot.hardware_started ? 38 : 30)),
                  next.text, false);

    add_group(view, kJoystickChoiceGroup, "KEYBOARD JOYSTICK");
    add_tag(kJoystickChoiceGroup, "At once");
    for (u32 slot = 0; slot < monitor_prefs::kJoystickChoices; ++slot) {
        const u32 code = slot == 0 ? static_cast<u32>(monitor_prefs::JoystickChoice::On)
                                   : static_cast<u32>(monitor_prefs::JoystickChoice::Off);
        if (MonitorPart* part =
                add_part(view, MonitorPartKind::Button, choice_box(slot, kJoystickChoiceTop))) {
            part->action = MonitorAction::HardwareJoystick;
            part->index = static_cast<u16>(code);
            part->selected = code == joystick;
            copy_into(part->text, monitor_prefs::kJoystickLabels[code]);
        }
    }
    add_text_part(view, beside(kJoystickChoiceGroup.y0 + 19), kJoystickText[joystick][0], false);
    add_text_part(view, beside(kJoystickChoiceGroup.y0 + 19 + kChoiceTextPitch),
                  kJoystickText[joystick][1], false);

    add_text_part(view, line(kJoystickChoiceGroup.y1 + 8),
                  network_page_detail::save_status_text(snapshot.network),
                  snapshot.network.save_failures > 0);
    add_text_part(view, line(372),
                  "Pick with the mouse, the arrows, or p P c C f j s. Esc goes back.",
                  false);
    add_tabs(view);
}

inline const char* MonitorUi::theme_name(u32 theme) {
    return theme < chrome::kThemeCount ? kMonitorThemeNames[theme] : "";
}

inline MonitorRequest MonitorUi::page_request(bool forward) {
    preview_first_ = forward ? pages_.next(preview_first_) : pages_.previous(preview_first_);
    MonitorRequest request{};
    request.op = MonitorOp::PreviewPage;
    return request;
}

inline MonitorRequest MonitorUi::theme_request(const MonitorSnapshot&, u32 theme) {
    theme_ = static_cast<MonitorTheme>(theme % pages_.themes);
    preview_first_ = pages_.first_of(static_cast<u32>(theme_));
    MonitorRequest request{};
    request.op = MonitorOp::SetTheme;
    request.theme = static_cast<u8>(theme_);
    return request;
}

inline u32 MonitorUi::cpu_of(const MonitorSnapshot& snapshot) {
    return snapshot.cpu_choice < monitor_prefs::kCpuChoices ? snapshot.cpu_choice : 0;
}

inline u32 MonitorUi::chipset_of(const MonitorSnapshot& snapshot) {
    return snapshot.chipset_choice < monitor_prefs::kChipsetChoices ? snapshot.chipset_choice
                                                                    : 1;
}

inline u32 MonitorUi::floppy_of(const MonitorSnapshot& snapshot) {
    return snapshot.floppy_choice < monitor_prefs::kFloppyChoices ? snapshot.floppy_choice : 1;
}

inline u32 MonitorUi::joystick_of(const MonitorSnapshot& snapshot) {
    return snapshot.joystick_choice < monitor_prefs::kJoystickChoices ? snapshot.joystick_choice
                                                                      : 1;
}

inline MonitorUi::HardwareCodes MonitorUi::hardware_of(const MonitorSnapshot& snapshot) {
    return HardwareCodes{cpu_of(snapshot), chipset_of(snapshot), floppy_of(snapshot),
                         joystick_of(snapshot), snapshot.max_speed_choice};
}

inline MonitorRequest MonitorUi::hardware_request(const HardwareCodes& codes) {
    MonitorRequest request{};
    request.op = MonitorOp::SetHardware;
    request.cpu = static_cast<u8>(codes.cpu);
    request.chipset = static_cast<u8>(codes.chipset);
    request.floppy = static_cast<u8>(codes.floppy);
    request.joystick = static_cast<u8>(codes.joystick);
    request.max_speed = static_cast<u8>(codes.max_speed);
    return request;
}

// The Hardware tab: left and right, or p and P, step the processor; up and
// down, or c and C, the chip set; f and F flip the floppy speed; j and J
// flip the keyboard joystick; s flips the maximum speed tick; Esc goes back
// to the first tab.
inline MonitorRequest MonitorUi::handle_hardware(const Key& key,
                                                 const MonitorSnapshot& snapshot) {
    constexpr u32 kCpus = monitor_prefs::kCpuChoices;
    constexpr u32 kChipsets = monitor_prefs::kChipsetChoices;
    HardwareCodes codes = hardware_of(snapshot);
    switch (key.code) {
    case KeyCode::Right:
        codes.cpu = (codes.cpu + 1) % kCpus;
        break;
    case KeyCode::Left:
        codes.cpu = (codes.cpu + kCpus - 1) % kCpus;
        break;
    case KeyCode::Down:
        codes.chipset = (codes.chipset + 1) % kChipsets;
        break;
    case KeyCode::Up:
        codes.chipset = (codes.chipset + kChipsets - 1) % kChipsets;
        break;
    case KeyCode::Escape:
        tab_ = Tab::Monitor;
        return MonitorRequest{};
    case KeyCode::Character:
        switch (key.ch) {
        case 'p':
            codes.cpu = (codes.cpu + 1) % kCpus;
            break;
        case 'P':
            codes.cpu = (codes.cpu + kCpus - 1) % kCpus;
            break;
        case 'c':
            codes.chipset = (codes.chipset + 1) % kChipsets;
            break;
        case 'C':
            codes.chipset = (codes.chipset + kChipsets - 1) % kChipsets;
            break;
        case 'f':
        case 'F':
            codes.floppy = (codes.floppy + 1) % monitor_prefs::kFloppyChoices;
            break;
        case 'j':
        case 'J':
            codes.joystick = (codes.joystick + 1) % monitor_prefs::kJoystickChoices;
            break;
        case 's':
            codes.max_speed = flipped_tick(codes.max_speed);
            break;
        default:
            return MonitorRequest{};
        }
        break;
    default:
        return MonitorRequest{};
    }
    return hardware_request(codes);
}

// The Hardware tab's choices and ticks under the mouse: a choice already
// picked asks for nothing, a tick always flips, and every other choice and
// tick goes along unchanged.
inline MonitorRequest MonitorUi::click_hardware(MonitorAction action, u32 index,
                                                const MonitorSnapshot& snapshot) {
    HardwareCodes codes = hardware_of(snapshot);
    switch (action) {
    case MonitorAction::HardwareCpu:
        if (codes.cpu == index) {
            return MonitorRequest{};
        }
        codes.cpu = index;
        break;
    case MonitorAction::HardwareChipset:
        if (codes.chipset == index) {
            return MonitorRequest{};
        }
        codes.chipset = index;
        break;
    case MonitorAction::HardwareFloppy:
        if (codes.floppy == index) {
            return MonitorRequest{};
        }
        codes.floppy = index;
        break;
    case MonitorAction::HardwareJoystick:
        if (codes.joystick == index) {
            return MonitorRequest{};
        }
        codes.joystick = index;
        break;
    case MonitorAction::HardwareMaxSpeed:
        if (index != 0) {
            return MonitorRequest{};
        }
        codes.max_speed = flipped_tick(codes.max_speed);
        break;
    default:
        return MonitorRequest{};
    }
    return hardware_request(codes);
}

inline void MonitorUi::add_button(MonitorView& view, const Rect& box, const char* label,
                                  MonitorAction action, bool disabled) {
    if (MonitorPart* part = add_part(view, MonitorPartKind::Button, box)) {
        part->action = action;
        part->disabled = disabled;
        copy_into(part->text, label);
    }
}

inline void MonitorUi::add_scroller(MonitorView& view, const Rect& box, u32 total,
                                    u32 scroll) const {
    const u32 visible = list_rows();
    const i32 track = box.y1 - box.y0 + 1;
    i32 knob_height = track;
    if (total > visible) {
        knob_height = static_cast<i32>((static_cast<u64>(track) * visible) / total);
        if (knob_height < 8) {
            knob_height = 8;
        }
    }
    const u32 max = total > visible ? total - visible : 0;
    i32 knob_top = box.y0;
    if (max != 0) {
        const i32 travel = track - knob_height;
        knob_top += static_cast<i32>((static_cast<u64>(scroll) * static_cast<u32>(travel)) / max);
    }
    if (MonitorPart* part = add_part(view, MonitorPartKind::Scroller, box)) {
        part->action = MonitorAction::Scroll;
        part->knob = Rect{box.x0, knob_top, box.x1, knob_top + knob_height - 1};
    }
}

inline void MonitorUi::add_drive(MonitorView& view, u32 drive, const MonitorSnapshot& snapshot) {
    const i32 x = content_left() + static_cast<i32>(drive) * (kDriveWidth + kDriveGap);
    const Rect box{x, drives_top(), x + kDriveWidth - 1, drives_top() + kDriveHeight - 1};
    Text<40> line;
    line.add('D');
    line.add('F');
    line.add(static_cast<char>('0' + drive));
    line.add(' ');
    line.add(snapshot.drives[drive].inserted ? snapshot.drives[drive].volume : "(empty)");
    if (MonitorPart* part = add_part(view, MonitorPartKind::Drive, box)) {
        part->action = MonitorAction::SelectDrive;
        part->index = static_cast<u16>(drive);
        part->selected = drive == drive_index_;
        copy_into(part->text, line.text);
    }
}

inline void MonitorUi::clamp_scroll(u32& scroll, u32 total, u32 visible) {
    const u32 max = total > visible ? total - visible : 0;
    if (scroll > max) {
        scroll = max;
    }
}

inline void MonitorUi::scroll_by(u32& scroll, i64 delta, u32 total) const {
    const u32 visible = tab_ == Tab::Disks ? DisksPage::kVisible : list_rows();
    const u32 max = total > visible ? total - visible : 0;
    i64 value = static_cast<i64>(scroll) + delta;
    if (value < 0) {
        value = 0;
    }
    if (value > static_cast<i64>(max)) {
        value = static_cast<i64>(max);
    }
    scroll = static_cast<u32>(value);
}

inline void MonitorUi::add_cpu_cell(MonitorView& view, const CpuGrid& grid, i32 x, i32 y,
                                    const MonitorCpu& cpu) {
    const i32 y1 = y + grid.gauge_height - 1;
    Text<8> number;
    number.add_padded(cpu.number, static_cast<u32>(grid.id_width / chrome::Metrics{}.font_width),
                      ' ');
    add_text_part(view, Rect{x, y, x + grid.id_width - 1, y1}, number.text, false, true);
    const i32 left = x + grid.gauge_offset;
    const i32 right = x + grid.label_offset + kCpuLabelWidth - 1;
    if (!cpu.started) {
        add_text_part(view, Rect{left, y, right, y1}, "off", false);
        return;
    }
    const u32 permille = cpu.busy_permille > 1000 ? 1000 : cpu.busy_permille;
    if (MonitorPart* gauge = add_part(view, MonitorPartKind::Gauge,
                                      Rect{left, y, left + grid.gauge_width - 1, y1})) {
        gauge->permille = permille;
    }
    Text<8> percent;
    percent.add_padded(permille / 10, 2, ' ');
    percent.add('%');
    add_text_part(view, Rect{x + grid.label_offset, y, right, y1}, percent.text, false);
}

inline void MonitorUi::add_cpu_group(MonitorView& view, const Rect& box,
                                     const MonitorSnapshot& snapshot) {
    add_group(view, box, "CPU");
    if (snapshot.chipset_shown) {
        Text<48> chipset;
        char words[48];
        format_chipset_summary(snapshot.chipset.changed, snapshot.chipset.draw_us, words,
                               sizeof words);
        chipset.add(words);
        const i32 width = static_cast<i32>(chipset.length) * chrome::Metrics{}.font_width;
        add_text_part(view,
                      Rect{box.x0 + kChipsetTextLeft, box.y0 + 3,
                           box.x0 + kChipsetTextLeft + width - 1, box.y0 + 12},
                      chipset.text, false);
    }
    if (snapshot.task_cores > 1) {
        const Rect toggle{box.x1 - kCpuCellLeft - kToggleWidth + 1, box.y0 + 2,
                          box.x1 - kCpuCellLeft, box.y0 + 2 + kToggleHeight - 1};
        add_button(view, toggle, snapshot.one_core ? "All cores" : "One core",
                   MonitorAction::Cores, false);
        const char* const now =
            snapshot.one_core ? "tasks on core 0 only" : "tasks on all cores";
        const i32 width = static_cast<i32>(text_length(now)) * chrome::Metrics{}.font_width;
        add_text_part(view,
                      Rect{toggle.x0 - kCpuCellLeft - width, box.y0 + 3,
                           toggle.x0 - kCpuCellLeft - 1, box.y0 + 12},
                      now, false, true);
    }
    const u32 cores = cpu_count(snapshot);
    const CpuGrid& grid = cpu_grid(cores);
    // One row of processors leaves room below it for the rest of the figures.
    if (snapshot.chipset_shown && cores <= grid.columns) {
        char first[kChipsetDetailColumns + 1];
        char second[kChipsetDetailColumns + 1];
        format_chipset_detail(snapshot.chipset, first, second);
        const char* const lines[] = {first, second};
        for (i32 i = 0; i < 2; ++i) {
            const i32 top = box.y0 + kChipsetDetailTop + i * kChipsetDetailPitch;
            add_text_part(view,
                          Rect{box.x0 + kCpuCellLeft, top, box.x1 - kCpuCellLeft,
                               top + kChipsetDetailPitch - 1},
                          lines[i], false);
        }
    }
    const i32 left = box.x0 + kCpuCellLeft;
    const i32 top = box.y0 + kCpuCellTop;
    if (&grid == &kManyCpus) {
        add_many_cpus(view, left, top, snapshot);
        return;
    }
    for (u32 i = 0; i < cores; ++i) {
        add_cpu_cell(view, grid, left + static_cast<i32>(i % grid.columns) * grid.cell_width,
                     top + static_cast<i32>(i / grid.columns) * grid.row_pitch, snapshot.cpus[i]);
    }
}

// A cell shows the mean load of its processors that run, "off" where none
// does.
inline void MonitorUi::add_many_cpus(MonitorView& view, i32 x, i32 y,
                                     const MonitorSnapshot& snapshot) {
    const CpuGrid& grid = kManyCpus;
    const u32 cores = cpu_count(snapshot);
    const u32 per_cell = cores_per_cell(cores);
    for (u32 first = 0, cell = 0; first < cores; first += per_cell, ++cell) {
        const i32 y0 = y + static_cast<i32>(cell / grid.columns) * grid.row_pitch;
        const i32 y1 = y0 + grid.gauge_height - 1;
        if (cell % grid.columns == 0) {
            Text<16> number;
            number.add_padded(snapshot.cpus[first].number,
                              static_cast<u32>(grid.id_width / chrome::Metrics{}.font_width), ' ');
            add_text_part(view, Rect{x, y0, x + grid.id_width - 1, y1}, number.text, false, true);
        }
        u32 started = 0;
        u64 busy = 0;
        for (u32 i = first; i < cores && i - first < per_cell; ++i) {
            const MonitorCpu& cpu = snapshot.cpus[i];
            if (cpu.started) {
                ++started;
                busy += cpu.busy_permille > 1000 ? 1000 : cpu.busy_permille;
            }
        }
        const i32 left =
            x + grid.gauge_offset + static_cast<i32>(cell % grid.columns) * grid.cell_width;
        const Rect box{left, y0, left + grid.gauge_width - 1, y1};
        if (started == 0) {
            add_text_part(view, box, "off", false);
        } else if (MonitorPart* gauge = add_part(view, MonitorPartKind::Gauge, box)) {
            gauge->permille = static_cast<u32>(busy / started);
        }
    }
}

inline void MonitorUi::layout(const MonitorSnapshot& snapshot, MonitorView& view) {
    const u32 previous = view.count;
    build_layout(snapshot, view);
    // The parts the window no longer has are cleared, so that no text of
    // theirs stays behind, as a password shown in its field would.
    for (u32 i = view.count; i < previous && i < MonitorView::kMaxParts; ++i) {
        view.parts[i] = MonitorPart{};
    }
}

inline void MonitorUi::build_layout(const MonitorSnapshot& snapshot, MonitorView& view) {
    sync(snapshot);
    const u32 visible = list_rows();
    const u32 tasks = task_count(snapshot);
    const u32 entries = entry_count(snapshot);
    clamp_scroll(task_scroll_, tasks, visible);
    clamp_scroll(browser_scroll_, entries, visible);
    if (follow_selection_) {
        if (mode_ == Mode::Main) {
            task_scroll_ = scrolled(task_scroll_, task_index_, tasks, visible);
        } else if (mode_ == Mode::Browser) {
            browser_scroll_ = scrolled(browser_scroll_, browser_index_, entries, visible);
        }
        follow_selection_ = false;
    }

    view.count = 0;
    view.theme = theme_;
    if (tab_ == Tab::Settings) {
        layout_settings(view, snapshot);
        mark_pressed(view);
        return;
    }
    if (tab_ == Tab::Network) {
        layout_network(view, snapshot);
        mark_pressed(view);
        return;
    }
    if (tab_ == Tab::Hardware) {
        layout_hardware(view, snapshot);
        mark_pressed(view);
        return;
    }
    if (tab_ == Tab::Disks) {
        layout_disks(view, snapshot);
        mark_pressed(view);
        return;
    }
    const Rect window = window_box();
    if (MonitorPart* part = add_part(view, MonitorPartKind::Window, window)) {
        copy_into(part->text, "System");
    }
    const Rect close = chrome::close_button_box();
    if (MonitorPart* part =
            add_part(view, MonitorPartKind::Button,
                     Rect{window.x0 + close.x0, window.y0 + close.y0, window.x0 + close.x1,
                          window.y0 + close.y1})) {
        part->action = MonitorAction::Close;
    }

    const u64 seconds = snapshot.uptime_us / 1000000;
    Text<32> uptime;
    uptime.add("up ");
    uptime.add_padded(seconds / 3600, 2, '0');
    uptime.add(':');
    uptime.add_padded((seconds / 60) % 60, 2, '0');
    uptime.add(':');
    uptime.add_padded(seconds % 60, 2, '0');
    const i32 uptime_x0 =
        content_right() - static_cast<i32>(uptime.length) * chrome::Metrics{}.font_width + 1;
    add_text_part(view,
                  Rect{uptime_x0, status_top(), content_right(), status_top() + kTextHeight - 1},
                  uptime.text, false, true);

    const Rect cpu_box{content_left(), content_top(), content_right(),
                       content_top() + cpu_height_ - 1};
    add_cpu_group(view, cpu_box, snapshot);

    const i32 memory_top = cpu_box.y1 + 1 + kGroupGap;
    const Rect memory_box{content_left(), memory_top, content_right(),
                          memory_top + kMemoryGroupHeight - 1};
    add_group(view, memory_box, "MEM");
    Text<80> chip;
    add_memory_chip(snapshot, chip);
    Text<96> kernel;
    add_memory_kernel(snapshot, kernel);
    add_text_part(view,
                  Rect{memory_box.x0 + 8, memory_box.y0 + 15, content_right() - 4,
                       memory_box.y0 + 24},
                  chip.text, false);
    add_text_part(view,
                  Rect{memory_box.x0 + 8, memory_box.y0 + 26, content_right() - 4,
                       memory_box.y0 + 35},
                  kernel.text, false);

    Text<272> header;
    switch (mode_) {
    case Mode::Main:
        if (stopped(snapshot)) {
            header.add("STOPPED");
            break;
        }
        header.add("TASKS");
        if (snapshot.tasks_total > tasks) {
            header.add("  +");
            header.add_padded(snapshot.tasks_total - tasks, 1, ' ');
            header.add(" more");
        }
        while (header.length < 22) {
            header.add(' ');
        }
        header.add("flags state  pri  core  cpu%");
        break;
    case Mode::Browser:
        header.add(browser_filter_ == MonitorFilter::Archives ? "BROWSE ARCHIVES  " : "BROWSE  ");
        header.add(browser_path_[0] != '\0' ? browser_path_ : "partitions");
        break;
    case Mode::Inspect: {
        header.add("INSPECT  ");
        const MonitorTask* task = find_task(snapshot, inspect_addr_);
        header.add(task != nullptr ? task->name : "(gone)");
        break;
    }
    }
    add_text_part(view,
                  Rect{content_left(), header_top(), content_right(),
                       header_top() + kTextHeight - 1},
                  header.text, false);

    u32 total = 0;
    u32 scroll = 0;
    switch (mode_) {
    case Mode::Main:
        total = tasks;
        scroll = task_scroll_;
        for (u32 i = 0; stopped(snapshot) && i < visible && i < snapshot.failure_lines &&
                    i < MonitorSnapshot::kFailureLines;
             ++i) {
            add_text_part(view, list_row_box(i), snapshot.failure[i], true);
        }
        for (u32 i = 0; i < visible && scroll + i < tasks; ++i) {
            const MonitorTask& task = snapshot.tasks[scroll + i];
            const bool selected = scroll + i == task_index_;
            if (MonitorPart* part = add_part(view, MonitorPartKind::Row, list_row_box(i))) {
                part->action = MonitorAction::SelectTask;
                part->index = static_cast<u16>(scroll + i);
                part->selected = selected;
                part->warning = (task.forbid || task.disable) && !task.owns_machine;
                Text<80> text;
                add_task_fields(task, text);
                copy_into(part->text, text.text);
            }
        }
        break;
    case Mode::Browser:
        total = entries;
        scroll = browser_scroll_;
        if (entries == 0) {
            add_text_part(view, list_row_box(0),
                          snapshot.listing.loading ? "loading..." : "(empty)", false);
        }
        for (u32 i = 0; i < visible && scroll + i < entries; ++i) {
            const MonitorEntry& entry = snapshot.listing.entries[scroll + i];
            const bool selected = scroll + i == browser_index_;
            if (MonitorPart* part = add_part(view, MonitorPartKind::Row, list_row_box(i))) {
                part->action = MonitorAction::SelectEntry;
                part->index = static_cast<u16>(scroll + i);
                part->selected = selected;
                Text<80> text;
                text.add("  ");
                text.add(entry.name);
                copy_into(part->text, text.text);
            }
        }
        break;
    case Mode::Inspect: {
        total = visible;
        const MonitorInspect& inspect = snapshot.inspect;
        u32 line = 0;
        if (!inspect.valid || inspect.task_addr != inspect_addr_) {
            add_text_part(view, list_row_box(line), "waiting for registers", false);
        } else {
            for (u32 group = 0; group < 4 && line < visible; ++group, ++line) {
                const bool address = group >= 2;
                const u32 base = (group & 1) * 4;
                Text<64> registers;
                for (u32 i = 0; i < 4; ++i) {
                    const u32 index = base + i;
                    registers.add(address ? 'A' : 'D');
                    registers.add(static_cast<char>('0' + index));
                    registers.add(' ');
                    registers.add_hex(address ? inspect.a[index] : inspect.d[index], 8);
                    if (i != 3) {
                        registers.add("  ");
                    }
                }
                add_text_part(view, list_row_box(line), registers.text, false);
            }
            if (line < visible) {
                Text<32> registers;
                registers.add("PC ");
                if (!inspect.pc_exact) {
                    registers.add('~');
                }
                registers.add_hex(inspect.pc, 8);
                registers.add("  SR ");
                registers.add_hex(inspect.sr, 4);
                add_text_part(view, list_row_box(line), registers.text, false);
                ++line;
            }
            if (line < visible) {
                Text<48> registers;
                registers.add("Native: ");
                registers.add(inspect.native[0] != '\0' ? inspect.native : "-");
                add_text_part(view, list_row_box(line), registers.text, false);
                ++line;
            }
            if (inspect.has_x86 && line < visible) {
                Text<64> registers;
                registers.add("x86 RIP ");
                registers.add_hex(inspect.rip, 16);
                registers.add("  RSP ");
                registers.add_hex(inspect.rsp, 16);
                add_text_part(view, list_row_box(line), registers.text, false);
                ++line;
            }
            if (inspect.has_x86 && line < visible) {
                Text<32> registers;
                registers.add("    RFLAGS ");
                registers.add_hex(inspect.rflags, 16);
                add_text_part(view, list_row_box(line), registers.text, false);
            }
        }
        break;
    }
    }
    add_scroller(view,
                 Rect{content_right() - kScrollerWidth + 1, rows_top(), content_right(),
                      rows_bottom()},
                 total, scroll);

    const i32 buttons_y = buttons_top();
    const i32 buttons_y1 = buttons_y + kButtonHeight - 1;
    switch (mode_) {
    case Mode::Main: {
        const MonitorTask* selected = tasks != 0 ? &snapshot.tasks[task_index_] : nullptr;
        add_button(view,
                   Rect{button_left(0), buttons_y, button_left(0) + kButtonWidth - 1, buttons_y1},
                   "Inspect", MonitorAction::Inspect, tasks == 0);
        add_button(view,
                   Rect{button_left(1), buttons_y, button_left(1) + kButtonWidth - 1, buttons_y1},
                   selected != nullptr && selected->suspended ? "Resume" : "Suspend",
                   MonitorAction::Suspend, tasks == 0);
        add_button(view,
                   Rect{button_left(2), buttons_y, button_left(2) + kButtonWidth - 1, buttons_y1},
                   "End", MonitorAction::End, tasks == 0);
        add_button(view,
                   Rect{button_left(3), buttons_y, button_left(3) + kButtonWidth - 1, buttons_y1},
                   "Reboot", MonitorAction::Reboot, false);
        add_button(view,
                   Rect{button_left(4), buttons_y, button_left(4) + kButtonWidth - 1, buttons_y1},
                   "Insert", MonitorAction::Insert, stopped(snapshot));
        add_button(view,
                   Rect{button_left(5), buttons_y, button_left(5) + kButtonWidth - 1, buttons_y1},
                   "Eject", MonitorAction::Eject,
                   !snapshot.drives[drive_index_].inserted);
        break;
    }
    case Mode::Browser:
        add_button(view,
                   Rect{button_left(0), buttons_y, button_left(0) + kButtonWidth - 1, buttons_y1},
                   "Open", MonitorAction::Open, entries == 0);
        add_button(view,
                   Rect{button_left(1), buttons_y, button_left(1) + kButtonWidth - 1, buttons_y1},
                   "Up", MonitorAction::Up, browser_path_[0] == '\0');
        add_button(view,
                   Rect{button_left(2), buttons_y, button_left(2) + kButtonWidth - 1, buttons_y1},
                   "Cancel", MonitorAction::Cancel, false);
        break;
    case Mode::Inspect:
        add_button(view,
                   Rect{button_left(0), buttons_y, button_left(0) + kButtonWidth - 1, buttons_y1},
                   "Back", MonitorAction::Back, false);
        break;
    }

    for (u32 i = 0; i < MonitorSnapshot::kDriveCount; ++i) {
        add_drive(view, i, snapshot);
    }

    Text<96> status;
    bool warning = false;
    if (mode_ == Mode::Browser && snapshot.listing.error[0] != '\0') {
        status.add(snapshot.listing.error);
        warning = true;
    } else if (mode_ == Mode::Browser && snapshot.listing.loading) {
        status.add("loading...");
    } else {
        status.add(snapshot.status);
        warning = stopped(snapshot);
    }
    add_text_part(view,
                  Rect{content_left(), status_top(), speaker_box().x0 - kGroupGap - 1,
                       status_top() + kTextHeight - 1},
                  status.text, warning);
    add_volume(view, snapshot);
    add_tabs(view);

    add_confirm_dialog(view, snapshot);

    mark_pressed(view);
}

// The question over the window, with its OK and Cancel, while one is open.
inline void MonitorUi::add_confirm_dialog(MonitorView& view, const MonitorSnapshot& snapshot) {
    if (confirm_ != Confirm::None) {
        const i32 left = static_cast<i32>(kMonitorWidth) / 2 - kDialogWidth / 2;
        const i32 top = static_cast<i32>(kMonitorHeight) / 2 - kDialogHeight / 2;
        const Rect dialog{left, top, left + kDialogWidth - 1, top + kDialogHeight - 1};
        Text<96> question;
        add_confirm_question(snapshot, question);
        if (MonitorPart* part = add_part(view, MonitorPartKind::Dialog, dialog)) {
            copy_into(part->text, question.text);
        }
        const i32 button_y1 = dialog.y1 - 10;
        const i32 button_y0 = button_y1 - kDialogButtonHeight + 1;
        add_button(view,
                   Rect{dialog.x0 + 16, button_y0, dialog.x0 + 16 + kDialogButtonWidth - 1,
                        button_y1},
                   "OK", MonitorAction::Confirm, false);
        add_button(view,
                   Rect{dialog.x1 - 16 - kDialogButtonWidth + 1, button_y0, dialog.x1 - 16,
                        button_y1},
                   "Cancel", MonitorAction::Dismiss, false);
    }
}

inline void MonitorUi::mark_pressed(MonitorView& view) const {
    if (!mouse_pressed_ || (mouse_buttons_ & 1) == 0) {
        return;
    }
    for (u32 i = 0; i < view.count && i < MonitorView::kMaxParts; ++i) {
        MonitorPart& part = view.parts[i];
        if (part.action == press_action_ && part.kind == press_kind_ &&
            part.index == press_index_ && mouse_x_ >= part.box.x0 &&
            mouse_x_ <= part.box.x1 && mouse_y_ >= part.box.y0 && mouse_y_ <= part.box.y1) {
            part.pressed = true;
        }
    }
}

inline void MonitorUi::add_volume(MonitorView& view, const MonitorSnapshot& snapshot) const {
    const u32 level = volume_of(snapshot);
    const bool muted = snapshot.muted;
    if (MonitorPart* part = add_part(view, MonitorPartKind::Speaker, speaker_box())) {
        part->action = MonitorAction::Mute;
        part->index = 1;
        part->selected = muted;
        part->disabled = !snapshot.sound_present;
        part->permille = level * 10;
    }
    if (!snapshot.sound_present) {
        add_text_part(view,
                      Rect{slider_box().x0, status_top(), mute_box().x1,
                           status_top() + kTextHeight - 1},
                      "no sound card", false);
        return;
    }
    const Rect slider = slider_box();
    if (MonitorPart* part = add_part(view, MonitorPartKind::Slider, slider)) {
        const i32 left = slider.x0 + static_cast<i32>(level) * kVolumeTravel / kVolumeMax;
        part->action = MonitorAction::Volume;
        part->knob = Rect{left, slider.y0, left + kVolumeKnobWidth - 1, slider.y1};
        part->selected = volume_drag_;
        // How far the track is filled: not at all while muted.
        part->permille = muted ? 0 : level * 10;
    }
    Text<8> shown;
    if (muted) {
        shown.add("mute");
    } else {
        shown.add_padded(level, 3, ' ');
        shown.add('%');
    }
    add_text_part(view, level_box(), shown.text, false);
    if (MonitorPart* part = add_part(view, MonitorPartKind::Button, mute_box())) {
        part->action = MonitorAction::Mute;
        part->selected = muted;
        copy_into(part->text, "Mute");
    }
}

// A press on the knob takes hold of it; one beside it takes a step that way.
inline MonitorRequest MonitorUi::press_slider(const MonitorMouse& mouse_state,
                                              const MonitorSnapshot& snapshot,
                                              const MonitorPart& part) {
    if (mouse_state.x >= part.knob.x0 && mouse_state.x <= part.knob.x1) {
        volume_drag_ = true;
        drag_offset_ = mouse_state.x - part.knob.x0;
        return MonitorRequest{};
    }
    const u32 level = volume_of(snapshot);
    return volume_request(snapshot,
                          mouse_state.x < part.knob.x0 ? quieter(level) : louder(level));
}

inline MonitorRequest MonitorUi::drag_slider(i32 x, const MonitorSnapshot& snapshot) const {
    i32 offset = x - drag_offset_ - slider_box().x0;
    if (offset < 0) {
        offset = 0;
    }
    if (offset > kVolumeTravel) {
        offset = kVolumeTravel;
    }
    return volume_request(
        snapshot,
        static_cast<u32>((offset * kVolumeMax + kVolumeTravel / 2) / kVolumeTravel));
}

inline bool MonitorUi::wheel_over_volume(const MonitorMouse& mouse_state,
                                         const MonitorSnapshot& snapshot) const {
    return snapshot.sound_present && (inside(slider_box(), mouse_state.x, mouse_state.y) ||
                                      inside(level_box(), mouse_state.x, mouse_state.y));
}

inline MonitorRequest MonitorUi::turn_by_wheel(i32 wheel, const MonitorSnapshot& snapshot) const {
    if (confirm_ != Confirm::None) {
        return MonitorRequest{};
    }
    u32 level = volume_of(snapshot);
    for (i32 notch = wheel; notch > 0 && level < kVolumeMax; --notch) {
        level = louder(level);
    }
    for (i32 notch = wheel; notch < 0 && level > 0; ++notch) {
        level = quieter(level);
    }
    return volume_request(snapshot, level);
}

inline void MonitorUi::start_mouse(i32 x, i32 y, u8 buttons) {
    mouse_x_ = x;
    mouse_y_ = y;
    mouse_buttons_ = buttons;
    mouse_pressed_ = false;
    press_action_ = MonitorAction::None;
    press_index_ = 0;
    scroll_drag_ = false;
    volume_drag_ = false;
    drag_offset_ = 0;
    click_valid_ = false;
    click_action_ = MonitorAction::None;
    click_key_ = 0;
    click_us_ = 0;
}

inline MonitorRequest MonitorUi::mouse(const MonitorMouse& mouse_state,
                                       const MonitorSnapshot& snapshot,
                                       const MonitorView& view) {
    sync(snapshot);
    const bool was_left = (mouse_buttons_ & 1) != 0;
    const bool left = (mouse_state.buttons & 1) != 0;
    mouse_x_ = mouse_state.x;
    mouse_y_ = mouse_state.y;
    MonitorRequest request;
    if (was_left && left && scroll_drag_) {
        drag_scroller(mouse_state.y, snapshot, view);
    }
    if (was_left && left && volume_drag_) {
        request = drag_slider(mouse_state.x, snapshot);
    }
    if (mouse_state.wheel != 0 && !scroll_drag_ && !volume_drag_ &&
        (tab_ == Tab::Monitor || tab_ == Tab::Disks)) {
        if (tab_ == Tab::Monitor && wheel_over_volume(mouse_state, snapshot)) {
            request = turn_by_wheel(mouse_state.wheel, snapshot);
        } else {
            scroll_by_wheel(mouse_state.wheel, snapshot);
        }
    }
    if (mouse_state.wheel != 0 && tab_ == Tab::Settings && pages_.paged() &&
        inside(kThemeGroup, mouse_state.x, mouse_state.y)) {
        // Wheel up shows the page before, down the one after.
        request = page_request(mouse_state.wheel < 0);
    }
    if (left != was_left) {
        MonitorRequest button = left ? mouse_press(mouse_state, snapshot, view)
                                     : mouse_release(mouse_state, snapshot, view);
        if (button.op != MonitorOp::None) {
            request = button;
        }
        wipe_request(button);
    }
    mouse_buttons_ = mouse_state.buttons;
    return request;
}

inline MonitorRequest MonitorUi::mouse_press(const MonitorMouse& mouse_state,
                                             const MonitorSnapshot& snapshot,
                                             const MonitorView& view) {
    mouse_pressed_ = false;
    scroll_drag_ = false;
    volume_drag_ = false;
    const MonitorPart* part = view.at(mouse_state.x, mouse_state.y);
    // A field is drawn disabled until it is edited, and a click on it starts
    // the editing.
    if (part == nullptr ||
        (part->disabled && part->action != MonitorAction::NetField)) {
        click_valid_ = false;
        return MonitorRequest{};
    }
    switch (part->action) {
    case MonitorAction::SelectTask:
    case MonitorAction::SelectEntry:
    case MonitorAction::SelectDrive:
    case MonitorAction::SelectDisk:
        return press_indexed(mouse_state, part->action, part->index, snapshot);
    case MonitorAction::Scroll:
        click_valid_ = false;
        press_scroller(mouse_state, snapshot, *part);
        return MonitorRequest{};
    case MonitorAction::Volume:
        click_valid_ = false;
        return press_slider(mouse_state, snapshot, *part);
    default:
        click_valid_ = false;
        mouse_pressed_ = true;
        press_action_ = part->action;
        press_kind_ = part->kind;
        press_index_ = part->index;
        return MonitorRequest{};
    }
}

inline MonitorRequest MonitorUi::press_indexed(const MonitorMouse& mouse_state,
                                               MonitorAction action, u32 index,
                                               const MonitorSnapshot& snapshot) {
    // What a second click must hit again: a task keeps its address when the
    // list moves under the pointer, the other rows have only their place.
    u32 clicked = index;
    switch (action) {
    case MonitorAction::SelectTask:
        if (index >= task_count(snapshot)) {
            return MonitorRequest{};
        }
        clicked = snapshot.tasks[index].task_addr;
        task_index_ = index;
        selected_addr_ = snapshot.tasks[index].task_addr;
        has_selection_ = true;
        focus_ = Focus::Tasks;
        break;
    case MonitorAction::SelectEntry:
        if (index >= entry_count(snapshot)) {
            return MonitorRequest{};
        }
        browser_index_ = index;
        focus_ = Focus::Drives;
        break;
    case MonitorAction::SelectDrive:
        if (index >= MonitorSnapshot::kDriveCount) {
            return MonitorRequest{};
        }
        drive_index_ = index;
        focus_ = Focus::Drives;
        break;
    case MonitorAction::SelectDisk:
        if (index >= disks_.rows(snapshot)) {
            return MonitorRequest{};
        }
        disks_.select(index, snapshot);
        break;
    default:
        return MonitorRequest{};
    }
    const bool double_click =
        click_valid_ && click_action_ == action && click_key_ == clicked &&
        mouse_state.now_us - click_us_ <= kDoubleClickUs;
    if (!double_click) {
        click_valid_ = true;
        click_action_ = action;
        click_key_ = clicked;
        click_us_ = mouse_state.now_us;
        return MonitorRequest{};
    }
    click_valid_ = false;
    switch (action) {
    case MonitorAction::SelectTask:
        return inspect_selected(snapshot);
    case MonitorAction::SelectDrive:
        return open_browser(snapshot);
    case MonitorAction::SelectDisk:
        return disks_outcome(disks_.activate(snapshot), snapshot);
    default:
        return browser_enter(snapshot);
    }
}

inline void MonitorUi::press_scroller(const MonitorMouse& mouse_state,
                                      const MonitorSnapshot& snapshot,
                                      const MonitorPart& part) {
    u32* scroll = nullptr;
    u32 total = 0;
    u32 visible = list_rows();
    if (tab_ == Tab::Disks) {
        scroll = disks_.scroll_slot();
        total = DisksPage::list_rows(snapshot);
        visible = DisksPage::kVisible;
    } else if (mode_ == Mode::Main) {
        scroll = &task_scroll_;
        total = task_count(snapshot);
    } else if (mode_ == Mode::Browser) {
        scroll = &browser_scroll_;
        total = entry_count(snapshot);
    }
    if (scroll == nullptr) {
        return;
    }
    if (mouse_state.y >= part.knob.y0 && mouse_state.y <= part.knob.y1) {
        scroll_drag_ = true;
        drag_offset_ = mouse_state.y - part.knob.y0;
        return;
    }
    const i64 page = static_cast<i64>(visible);
    scroll_by(*scroll, mouse_state.y < part.knob.y0 ? -page : page, total);
}

inline void MonitorUi::drag_scroller(i32 y, const MonitorSnapshot& snapshot,
                                     const MonitorView& view) {
    const MonitorPart* part = view.find(MonitorAction::Scroll);
    u32* scroll = nullptr;
    u32 total = 0;
    u32 visible = list_rows();
    if (tab_ == Tab::Disks) {
        scroll = disks_.scroll_slot();
        total = DisksPage::list_rows(snapshot);
        visible = DisksPage::kVisible;
    } else if (mode_ == Mode::Main) {
        scroll = &task_scroll_;
        total = task_count(snapshot);
    } else if (mode_ == Mode::Browser) {
        scroll = &browser_scroll_;
        total = entry_count(snapshot);
    }
    if (part == nullptr || scroll == nullptr) {
        scroll_drag_ = false;
        return;
    }
    const u32 max = total > visible ? total - visible : 0;
    const i32 track = part->box.y1 - part->box.y0 + 1;
    const i32 knob = part->knob.y1 - part->knob.y0 + 1;
    const i32 travel = track - knob;
    if (max == 0 || travel <= 0) {
        *scroll = 0;
        return;
    }
    const i32 lowest = part->box.y1 - knob + 1;
    i32 top = y - drag_offset_;
    if (top < part->box.y0) {
        top = part->box.y0;
    }
    if (top > lowest) {
        top = lowest;
    }
    const u32 offset = static_cast<u32>(top - part->box.y0);
    *scroll = static_cast<u32>((static_cast<u64>(offset) * max) / static_cast<u32>(travel));
}

inline void MonitorUi::scroll_by_wheel(i32 wheel, const MonitorSnapshot& snapshot) {
    u32* scroll = nullptr;
    u32 total = 0;
    if (tab_ == Tab::Disks) {
        scroll = disks_.scroll_slot();
        total = DisksPage::list_rows(snapshot);
    } else if (mode_ == Mode::Main) {
        scroll = &task_scroll_;
        total = task_count(snapshot);
    } else if (mode_ == Mode::Browser) {
        scroll = &browser_scroll_;
        total = entry_count(snapshot);
    }
    if (scroll != nullptr) {
        scroll_by(*scroll, -static_cast<i64>(wheel) * 3, total);
    }
}

inline MonitorRequest MonitorUi::mouse_release(const MonitorMouse& mouse_state,
                                               const MonitorSnapshot& snapshot,
                                               const MonitorView& view) {
    scroll_drag_ = false;
    volume_drag_ = false;
    if (!mouse_pressed_) {
        return MonitorRequest{};
    }
    mouse_pressed_ = false;
    const MonitorAction action = press_action_;
    const MonitorPartKind kind = press_kind_;
    const u32 index = press_index_;
    press_action_ = MonitorAction::None;
    press_index_ = 0;
    const MonitorPart* part = view.at(mouse_state.x, mouse_state.y);
    if (part == nullptr ||
        (part->disabled && action != MonitorAction::NetField) ||
        part->action != action || part->index != index || part->kind != kind) {
        return MonitorRequest{};
    }
    switch (action) {
    case MonitorAction::Close:
        return task_request(MonitorOp::Close, 0, 0);
    case MonitorAction::Inspect:
        return inspect_selected(snapshot);
    case MonitorAction::Suspend:
        return suspend_or_resume(snapshot);
    case MonitorAction::End:
        begin_task_confirm(Confirm::End, snapshot);
        return MonitorRequest{};
    case MonitorAction::Reboot:
        confirm_ = Confirm::Reboot;
        return MonitorRequest{};
    case MonitorAction::Insert:
        return open_browser(snapshot);
    case MonitorAction::Eject:
        return eject_selected(snapshot);
    case MonitorAction::Open:
        return browser_enter(snapshot);
    case MonitorAction::Up:
        return browser_parent();
    case MonitorAction::Cancel:
        browser_cancel();
        return MonitorRequest{};
    case MonitorAction::Back:
        mode_ = Mode::Main;
        focus_ = Focus::Tasks;
        follow_selection_ = true;
        return MonitorRequest{};
    case MonitorAction::Confirm:
        return finish_confirm(Key{KeyCode::Character, 'y'});
    case MonitorAction::Dismiss:
        return finish_confirm(Key{KeyCode::Character, 'n'});
    case MonitorAction::Cores:
        return cores_request(snapshot);
    case MonitorAction::Mute:
        return mute_request(snapshot);
    case MonitorAction::PreviewPage:
        return page_request(index != 0);
    case MonitorAction::Theme:
        if (index != static_cast<u32>(theme_)) {
            return theme_request(snapshot, index);
        }
        return MonitorRequest{};
    case MonitorAction::Tab:
        if (index < kTabCount) {
            tab_ = static_cast<Tab>(index);
        }
        return MonitorRequest{};
    case MonitorAction::NetToggle:
    case MonitorAction::NetMode:
    case MonitorAction::NetField:
    case MonitorAction::NetApply:
    case MonitorAction::WifiToggle:
    case MonitorAction::WifiMode:
    case MonitorAction::WifiChoose:
    case MonitorAction::WifiRow:
    case MonitorAction::WifiOther:
    case MonitorAction::WifiName:
    case MonitorAction::WifiPassword:
    case MonitorAction::WifiShow:
    case MonitorAction::WifiJoin:
    case MonitorAction::WifiCancel:
    case MonitorAction::WifiForget:
    case MonitorAction::WifiRescan:
    case MonitorAction::DevLinkToggle:
        return click_network(action, index, snapshot);
    case MonitorAction::HardwareCpu:
    case MonitorAction::HardwareChipset:
    case MonitorAction::HardwareFloppy:
    case MonitorAction::HardwareJoystick:
    case MonitorAction::HardwareMaxSpeed:
        return click_hardware(action, index, snapshot);
    default:
        return MonitorRequest{};
    }
}

// The request of a click on the Network tab, built where the caller keeps
// it: a join carries the passphrase, which the caller wipes.
inline MonitorRequest MonitorUi::click_network(MonitorAction action, u32 index,
                                               const MonitorSnapshot& snapshot) {
    MonitorRequest request{};
    network_.click(action, index, snapshot, request);
    return request;
}

}

