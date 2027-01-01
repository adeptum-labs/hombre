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

#include "../common/bit_spread.hpp"
#include "../common/display_fit.hpp"
#include "../common/hardware/copper.hpp"
#include "../common/libs/gfx.hpp"
#include "../common/libs/copper_painter.hpp"
#include "../common/pixel_format.hpp"
#include "../common/libs/native.hpp"
#include "../common/libs/pointer_paint.hpp"
#include "../common/libs/screen_stack.hpp"
#include "../common/libs/user_copper.hpp"
#include "../common/spin_lock.hpp"
#include "../common/types.hpp"
#include "framebuffer.hpp"
#include "panel_place.hpp"

namespace hombre {

// Guest memory read as native::Bus reads it, for an interrupt: the first
// address outside it ends the reads, which then give 0, and nothing faults
// for the task the interrupt came in on.
class QuietBus {
public:
    explicit QuietBus(m68k::Machine& m)
        : m_(m), mask_(m.jit != nullptr ? m.jit->address_mask() : 0xFFFFFFFF) {}

    bool ok() const { return ok_; }

    u32 r8(u32 addr) {
        u32 v = 0;
        ok_ = ok_ && m_.mem.read8(addr & mask_, v);
        return ok_ ? v : 0;
    }

    u32 r16(u32 addr) {
        u32 v = 0;
        ok_ = ok_ && (addr & 1) == 0 && m_.mem.read16(addr & mask_, v);
        return ok_ ? v : 0;
    }

    u32 r32(u32 addr) {
        u32 v = 0;
        ok_ = ok_ && (addr & 1) == 0 && m_.mem.read32(addr & mask_, v);
        return ok_ ? v : 0;
    }

    const u8* bytes_at(u32 addr, u32 bytes) {
        const u32 at = addr & mask_;
        ok_ = ok_ && m_.mem.range_ok(at, bytes);
        return ok_ ? m_.mem.base + at : nullptr;
    }

    const u8* peek_bytes(u32 addr, u32 bytes) const {
        const u32 at = addr & mask_;
        return m_.mem.range_ok(at, bytes) ? m_.mem.base + at : nullptr;
    }

private:
    m68k::Machine& m_;
    u32 mask_;
    bool ok_ = true;
};

// Draws the front screen's bitplanes into the framebuffer. The nominal area
// of the screen's display mode fills the box: as large as the framebuffer
// holds, centred, its shape between the mode's pixel shape and 16:10, as near
// the framebuffer's shape as that allows. Each host pixel shows the screen
// pixel it falls in, so a mode that does not divide the box evenly has some
// pixels one host pixel wider than others. The rest of the framebuffer, and
// the part of the box a smaller screen does not cover, is in the border
// colour.
//
// The pointer lies over the screen like a sprite. With a shadow, a copy in
// memory of the box as drawn without the pointer, a move puts back the
// pixels where the pointer was from the copy and draws it where it goes:
// only those two rectangles reach video memory, which is slow to write and
// slower to read. Without a shadow large enough for the box, a move draws
// the screen under both places again from its bitmap.
//
// While a program shows the chip set's own display, its lines are drawn into
// a back buffer over the shadow and copied to the framebuffer when presented,
// and the front screen and the pointer are not drawn until the program gives
// the display back.
//
// A program may write straight into the front screen's planes, as on an
// Amiga, where the display shows whatever they hold. A copy of the planes
// as drawn lets an interrupt find such writes, a few rows at a time, and
// draw the rows they changed.
class AmigaDisplay {
    enum class DirtyRows : u8 { Bitmap, Shown };

public:
    constexpr AmigaDisplay() = default;

    // Memory for the shadow, count pixels, and dirty, rows bytes marking the
    // framebuffer rows the chip set's back buffer changed, given before init.
    // A box larger than count is drawn without the shadow; the chip set's
    // picture goes straight to the framebuffer unless the shadow holds its
    // box and dirty marks every framebuffer row it lies on.
    void set_shadow(u32* pixels, u64 count, u8* dirty, u64 rows) {
        shadow_ = pixels;
        shadow_capacity_ = pixels != nullptr ? count : 0;
        dirty_ = dirty;
        dirty_rows_ = dirty != nullptr ? rows : 0;
        note_back_buffer();
    }

    // Fits the box to the framebuffer and clears the framebuffer to the
    // border colour.
    void init(Framebuffer fb) {
        fb_ = fb;
        home_width_ = fb_.width();
        home_height_ = fb_.height();
        note_back_buffer();
        const Fit box = fit_amiga(static_cast<u32>(fb_.width()), static_cast<u32>(fb_.height()),
                                  kDefaultModeWidth * kDefaultTicks,
                                  kDefaultModeHeight * kDefaultTicks, kMaxBoxWidth,
                                  kMaxBoxHeight);
        box_x_ = box.x;
        box_y_ = box.y;
        box_width_ = box.width;
        box_height_ = box.height;
        pointer_pixel_width_ = at_least_one(box_width_ / kPointerPixelsAcross);
        pointer_pixel_height_ = at_least_one(box_height_ / kPointerPixelsDown);
        applied_deep_ = false;
        applied_screen_ = 0;
        applied_width_ = kDefaultModeWidth;
        applied_height_ = kDefaultModeHeight;
        applied_ticks_x_ = kDefaultTicks;
        applied_ticks_y_ = kDefaultTicks;
        place_ = NormalPlace{};
        map_mode();
        clear(kBorder, true);
        beside_due_ = false;
    }

    // A display adapter that can change mode: a deep screen then gets a
    // display of its own size, and an Amiga screen the size the display
    // started in. Without one the size never changes.
    using ModeSwitch = bool (*)(u32 width, u32 height, Framebuffer& out);
    void set_mode_switch(ModeSwitch mode_switch) { mode_switch_ = mode_switch; }

    // While covered, as by the system monitor, nothing is drawn; the owner
    // refreshes the front screen after uncovering it. An interrupt may cover
    // the display, which then stops at the row it is on.
    void set_covered(bool covered) {
        covered_ = covered;
        if (covered) {
            drop_panel();
        }
        layout_stale_ = layout_stale_ || !covered;
        // What covered the chip set's display is drawn over in full.
        chipset_stale_ = chipset_stale_ || (!covered && chipset_);
    }

    // For an interrupt: whether the pointer is drawn over the chip set's
    // picture, as over the screens' but not over a program's own View. While
    // somebody draws it stays as it was, for the next call to change.
    void set_chipset_pointer(bool on) {
        if (chipset_pointer_ == on || !busy_.try_lock(kHolder)) {
            return;
        }
        if (!on && chipset_ && pointer_drawn_) {
            mark_pointer_dirty(drawn_);
            pointer_drawn_ = false;
        }
        chipset_pointer_ = on;
        busy_.unlock();
    }

    // Whether the back buffer holds a picture as large as the framebuffer.
    // Without it the pointer cannot be taken off the chip set's picture.
    bool backs_framebuffer() const {
        return __atomic_load_n(&backs_framebuffer_, __ATOMIC_ACQUIRE);
    }

    // A refresh is under way, or the adapter is changing mode: what an
    // interrupt must not draw over or take the framebuffer in.
    bool drawing() const { return __atomic_load_n(&drawing_, __ATOMIC_ACQUIRE) != 0; }
    bool switching_mode() const { return switching_; }

    const Framebuffer& framebuffer() const { return fb_; }

    DisplaySink sink() { return DisplaySink{&AmigaDisplay::refresh, this}; }
    PlaneHold plane_hold() { return PlaneHold{&AmigaDisplay::hold_planes, this}; }
    // Asked for once the display has its memory and is initialized.
    CopperSink copper_sink() {
        return CopperSink{&AmigaDisplay::swap_copper, this, backs_framebuffer(),
                          &AmigaDisplay::redraw_copper};
    }

    // Draws the pointer in the shape state publishes, without it the arrow,
    // and makes the box follow the mode state publishes for the front screen.
    void follow_pointer_shape(const DisplayState& state) { state_ = &state; }

    // Draws the pixels of dirty, clipped to the part of the screen inside its
    // band. The display draws the screens Intuition lays out, each on its band;
    // a refresh of a screen not shown draws nothing. A change of layout draws
    // every band; a change of the screen or mode draws the whole box over what
    // it showed, and the border colour beside it when the box moves. Screen 0
    // clears the framebuffer to the
    // border colour, and a screen larger than 4096 pixels on a side is ignored.
    static void refresh(void* ctx, m68k::Machine& m, u32 screen, const Rect& dirty) {
        AmigaDisplay& display = *static_cast<AmigaDisplay*>(ctx);
        if (display.covered_) {
            return;
        }
        const Drawing drawing(display);
        display.draw_screen(m, screen, dirty, DirtyRows::Bitmap);
    }

    void set_pointer_visible(m68k::Machine& m, u32 screen, bool visible) {
        const Drawing drawing(*this);
        pointer_visible_ = visible;
        if (screen != 0) {
            show_pointer_moved(m, screen, pointer_x_, pointer_y_);
        }
    }

    bool pointer_visible() const { return pointer_visible_; }
    i32 pointer_x() const { return pointer_x_; }
    i32 pointer_y() const { return pointer_y_; }

    void move_pointer(m68k::Machine& m, u32 screen, i32 x, i32 y) {
        move_pointer_to(m, screen, [x, y] { return PointerAt{x, y}; });
    }

    // A pointer position in pixels of the front screen's mode.
    struct PointerAt {
        i32 x;
        i32 y;
    };

    // Moves the pointer to where(), which is asked once the display is held:
    // whoever draws, the pointer goes to the newest position.
    template <typename Where>
    void move_pointer_to(m68k::Machine& m, u32 screen, Where where) {
        const Drawing drawing(*this);
        const i32 old_x = pointer_x_;
        const i32 old_y = pointer_y_;
        put_pointer_at(where());
        if (pointer_visible_ && screen != 0) {
            show_pointer_moved(m, screen, old_x, old_y);
        }
    }

    // For an interrupt, which must not wait: moves the pointer to where() as
    // move_pointer_to does, but only over the shadow, which needs nothing of
    // the screen, and only when nobody draws and the display is not covered.
    // False when it did not, to be tried again later; the next move of the
    // poll draws the pointer anyway.
    template <typename Where>
    bool move_pointer_if_idle(Where where) {
        if (!busy_.try_lock(kHolder)) {
            return false;
        }
        const bool idle =
            !covered_ && (chipset_ ? chipset_pointer_ && chipset_backed_
                                   : shadowed() && applied_screen_ != 0);
        if (idle) {
            put_pointer_at(where());
            if (chipset_) {
                sync_chipset_pointer();
            } else {
                const Placement next = place(pointer_x_, pointer_y_);
                if (pointer_visible_ && (!pointer_drawn_ || next != drawn_)) {
                    put_pointer(next);
                }
            }
        }
        Framebuffer::flush();
        busy_.unlock();
        return idle;
    }

    // For an interrupt: shows the chip set's display, a window of width
    // columns by height lines scaled to fit the framebuffer as a picture
    // aspect_width square pixels wide, as move_pointer_if_idle draws, only
    // when nobody draws, the display is not covered and the adapter keeps
    // its mode. draw(put, whole) puts rows of width 0xRRGGBB pixels through
    // put(row, pixels), which returns the host pixels it stored in the
    // framebuffer, none while they go to the back buffer until presented;
    // whole says the framebuffer was cleared, so every row is to be put.
    // Rows go from 0 to height * rows_per_line, rows_per_line rows a line.
    // False when it drew nothing, as for a window wider than kMaxModeWidth or
    // whose rows pass kMaxChipsetRows.
    template <typename Draw>
    bool draw_chipset_if_idle(u32 width, u32 height, u32 aspect_width, Draw draw,
                              u32 rows_per_line = 1) {
        return draw_chipset_if_idle(width, height, aspect_width,
                                    WindowFrame{aspect_width, height, 0, 0}, draw,
                                    rows_per_line);
    }

    // The same, showing only the part of the window in frame
    // (centred_frame), whose width and left are in the units of
    // aspect_width and whose height and top are lines: the frame is fitted
    // to the framebuffer, and the window's columns and lines outside it are
    // not shown. height and frame stay lines when rows_per_line is more than
    // one, for normal_place.
    template <typename Draw>
    bool draw_chipset_if_idle(u32 width, u32 height, u32 aspect_width, const WindowFrame& frame,
                              Draw draw, u32 rows_per_line = 1) {
        if (!busy_.try_lock(kHolder)) {
            return false;
        }
        const u64 rows = u64{height} * rows_per_line;
        const bool idle = !covered_ && !switching_ && width > 0 && width <= kMaxModeWidth &&
                          height > 0 && rows_per_line > 0 && rows <= kMaxChipsetRows &&
                          aspect_width > 0 && frame.width > 0 && frame.height > 0 &&
                          u64{frame.left} + frame.width <= aspect_width &&
                          u64{frame.top} + frame.height <= height;
        if (idle) {
            const bool whole = !chipset_ || chipset_stale_ || width != chipset_width_ ||
                               height != chipset_height_ ||
                               rows_per_line != chipset_rows_per_line_ ||
                               aspect_width != chipset_aspect_ || !(frame == chipset_frame_);
            if (whole) {
                enter_chipset(width, height, aspect_width, frame, rows_per_line);
            }
            if (!chipset_backed_) {
                note_unbuffered();
            }
            draw([this](u32 row, const u32* pixels) { return put_chipset_row(row, pixels); },
                 whole);
        }
        Framebuffer::flush();
        busy_.unlock();
        return idle;
    }

    // For an interrupt: copies the host rows of the chip set's picture that
    // changed since the last present from the back buffer to the framebuffer
    // and clears their dirty marks. Nothing is presented while the display is
    // covered or the adapter changes mode; the marks stay until it presents.
    // Returns the host pixels stored in the framebuffer.
    u64 present_chipset_if_idle() {
        if (!busy_.try_lock(kHolder)) {
            return 0;
        }
        update_chipset_pointer();
        const u64 stored = present_chipset_locked();
        Framebuffer::flush();
        busy_.unlock();
        return stored;
    }

    // Whether the chip set's display drew straight into the framebuffer for
    // want of a back buffer, once per display; true once, to be logged.
    bool take_unbuffered_note() {
        if (unbuffered_note_ != UnbufferedNote::Pending) {
            return false;
        }
        unbuffered_note_ = UnbufferedNote::Taken;
        return true;
    }

    // For an interrupt: gives the display back to the front screen, which
    // the next refresh clears and draws whole. False, to be tried again,
    // while somebody draws.
    bool end_chipset_if_idle() {
        if (!busy_.try_lock(kHolder)) {
            return false;
        }
        if (chipset_) {
            chipset_ = false;
            drop_panel();
            applied_screen_ = 0;
            chipset_left_ = true;
        }
        busy_.unlock();
        return true;
    }

    // Whether something, as the system monitor, covers the display.
    bool covered() const { return covered_; }

    // For an interrupt: while the chip set's display is shown and nobody
    // draws, calls draw(framebuffer, picture) with where its picture lies,
    // outside which alone draw writes. False when it was not called.
    template <typename Draw>
    bool chipset_border_if_idle(Draw draw) {
        if (!busy_.try_lock(kHolder)) {
            return false;
        }
        const bool idle = chipset_ && !covered_ && !switching_;
        if (idle) {
            draw(fb_, chipset_fit_);
            Framebuffer::flush();
        }
        busy_.unlock();
        return idle;
    }

    // For an interrupt: shows a panel of width by height pixels low in the
    // middle of what the display shows, enlarged as the system monitor's
    // window is. row(y, pixels) gives the 0xRRGGBB pixels of row y. Everything
    // else is drawn around the panel until it is hidden, or until the display
    // is covered or shows another box. False when it did not show it.
    template <typename Row>
    bool show_panel_if_idle(u32 width, u32 height, Row row) {
        if (!busy_.try_lock(kHolder)) {
            return false;
        }
        const Fit box = shown_box();
        const PanelPlace place = panel_place(box.width, box.height, width, height);
        const bool shows =
            !covered_ && !switching_ && (chipset_ || applied_screen_ != 0) && place.fits;
        if (shows) {
            const u32 left = box.x + place.left;
            const u32 top = box.y + place.top;
            panel_ = Fit{left, top, place.width, place.height};
            fb_.clear_hole();
            for (u32 y = 0; y < height; ++y) {
                row(y, with_pointer_);
                fb_.put_row(left, top + u64{y} * place.scale, with_pointer_, width, place.scale);
            }
            fb_.set_hole(left, top, left + panel_.width, top + panel_.height);
            Framebuffer::flush();
        }
        busy_.unlock();
        return shows;
    }

    // For an interrupt: puts back what the panel lies over. False, to be
    // tried again, while somebody draws. redraw says that the tasks have to
    // draw the front screen again, for want of a copy of it.
    bool hide_panel_if_idle(bool& redraw) {
        redraw = false;
        if (!busy_.try_lock(kHolder)) {
            return false;
        }
        const Fit panel = panel_;
        drop_panel();
        const u32 bottom = panel.y + panel.height;
        if (panel.height == 0 || covered_) {
            // Whoever took it away draws there.
        } else if (chipset_ && chipset_backed_) {
            for (u32 y = panel.y; y < bottom; ++y) {
                dirty_[y] = 1;
            }
        } else if (chipset_) {
            chipset_stale_ = true;
        } else if (shadowed()) {
            for (u32 y = panel.y; y < bottom; ++y) {
                __builtin_memcpy(with_pointer_, shadow_at(panel.x, y), u64{panel.width} * 4);
                paint_into(with_pointer_, panel.x, y, panel.width);
                fb_.store_row(panel.x, y, with_pointer_, panel.width);
            }
        } else {
            layout_stale_ = true;
            redraw = true;
        }
        Framebuffer::flush();
        busy_.unlock();
        return true;
    }

    // Memory for the copy of the front screen's planes, count bytes, given
    // before init. Planes larger than count are not watched.
    void set_plane_copy(u8* bytes, u64 count) {
        planes_copy_ = bytes;
        planes_copy_capacity_ = bytes != nullptr ? count : 0;
    }

    // Whether a screen's planes are being composed in place, so the chip
    // set must not show them.
    bool planes_held() const { return __atomic_load_n(&holds_, __ATOMIC_SEQ_CST) != 0; }

    // For an interrupt: draws what a program wrote straight into the front
    // screen's planes, which nothing else draws. A copy keeps the planes as
    // drawn; each call compares the next rows of the screen with it, about
    // budget bytes of them, and draws again the rows that differ until about
    // max_pixels host pixels are stored, at least one row. Only when nobody
    // draws, the display is not covered and screen is the screen drawn last,
    // of planes that fit the copy, and they are not held. False when somebody
    // draws.
    bool redraw_written_if_idle(m68k::Machine& m, u32 screen, u32 budget, u64 max_pixels) {
        if (!busy_.try_lock(kHolder)) {
            return false;
        }
        if (!covered_ && !chipset_ && !switching_ && !applied_deep_ && screen != 0 &&
            screen == applied_screen_ && !planes_held()) {
            watch_planes(m, screen, budget, max_pixels);
        }
        Framebuffer::flush();
        busy_.unlock();
        return true;
    }

    u32 box_x() const { return box_x_; }
    u32 box_y() const { return box_y_; }
    u32 box_width() const { return box_width_; }
    u32 box_height() const { return box_height_; }

private:
    static constexpr u32 kBoxWidthUnits = 16;
    static constexpr u32 kBoxHeightUnits = 10;
    // The tables below bound the box; framebuffers beyond it get a box of this size.
    static constexpr u32 kMaxBoxWidth = 4096;
    static constexpr u32 kMaxSide = 4096;
    static constexpr u32 kMaxBoxHeight = kMaxSide;
    // The widest nominal mode size, which the row buffer holds: the widest
    // HOMBRE mode, and a native one of a monitor up to 4096 pixels across.
    static constexpr u32 kMaxModeWidth = 4096;
    static constexpr u32 kDefaultModeWidth = 640;
    static constexpr u32 kDefaultModeHeight = 400;
    static constexpr u32 kDefaultTicks = 22;
    // The pointer pixel is a High Res Laced pixel of the box.
    static constexpr u32 kPointerPixelsAcross = 640;
    static constexpr u32 kPointerPixelsDown = 400;
    static constexpr u32 kMaxPlanes = 8;
    static constexpr u32 kMaxColours = 1u << kMaxPlanes;
    static constexpr u32 kBorder = 0xAAAAAA;
    static constexpr u32 kBars = 0x000000;
    static constexpr u32 kChipsetBorder = 0x000000;
    // Above the rows of any video standard at two rows a line.
    static constexpr u32 kMaxChipsetRows = 2 * kCopperMaxLines;

    // The screens shown, front first, as the display drew them last.
    struct Layout {
        ShownScreen shown[DisplayState::kMaxShownScreens]{};
        u32 count = 0;
        bool operator==(const Layout&) const = default;
    };

    // The colour tables of the screens that have one, which Intuition owns.
    CopperTable* copper_ = nullptr;
    // The rows the redraw draws, when it draws a new table over the old.
    const NothrowArray<u8>* due_ = nullptr;

    // Draws the rows of a screen that changed between before and the table
    // it has now, or the screen in full when that cannot be done.
    static void redraw_copper(void* ctx, m68k::Machine& m, u32 screen,
                              const CopperTable& before) {
        AmigaDisplay& display = *static_cast<AmigaDisplay*>(ctx);
        u32 rows = 0;
        {
            native::Bus b(m);
            rows = b.r16(screen + ndk::sc_Height);
        }
        NothrowArray<u8> due;
        const bool room = due.resize(rows, static_cast<u8>(0));
        const Drawing drawing(display);
        native::Bus b(m);
        const u32 check_rows = b.r16(screen + ndk::sc_Height);
        const u32 width = b.r16(screen + ndk::sc_Width);
        const CopperTable* now = display.copper_for(screen);
        Layout layout{};
        bool full = !room || rows == 0 || check_rows != rows || display.covered_ || display.chipset_ ||
                    display.layout_stale_ || display.box_stale_ || now == nullptr ||
                    !display.take_layout(screen, layout) || !(layout == display.applied_layout_);
        u32 palette[kMaxColours]{};
        if (!full && (!display.read_palette(b, screen, palette) || !b.ok())) {
            full = true;
        }
        u32 index = layout.count;
        if (!full) {
            index = display.index_of(layout, screen);
            if (index == layout.count ||
                !copper_rows_due(before, *now, layout.shown[index].fmt, palette, rows, due)) {
                full = true;
            }
        }
        const Rect all{0, 0, static_cast<i32>(width) - 1, static_cast<i32>(check_rows) - 1};
        if (full) {
            display.draw_screen(m, screen, all, DirtyRows::Shown);
            return;
        }
        display.due_ = &due;
        display.draw_band(b, layout, index, all, display.simple(layout) && index == 0, DirtyRows::Shown);
        display.due_ = nullptr;
        display.sync_pointer();
    }

    bool due_row(i32 y) const {
        return due_ == nullptr ||
               (static_cast<u32>(y) < due_->size() && (*due_)[y] != 0);
    }

    // The CopperSink's swap: waits until nobody draws from the old table.
    static CopperTable* swap_copper(void* ctx, u32 screen, CopperTable* table) {
        AmigaDisplay& display = *static_cast<AmigaDisplay*>(ctx);
        const Drawing drawing(display);
        CopperTable** at = &display.copper_;
        while (*at != nullptr && (*at)->screen != screen) {
            at = &(*at)->next;
        }
        CopperTable* const old = *at;
        CopperTable* const rest = old != nullptr ? old->next : nullptr;
        *at = table != nullptr ? table : rest;
        if (table != nullptr) {
            table->screen = screen;
            table->next = rest;
        }
        if ((old != nullptr && !old->sources.empty()) ||
            (table != nullptr && !table->sources.empty())) {
            display.copy_valid_ = false;
        }
        return old;
    }

    const CopperTable* copper_for(u32 screen) const {
        const CopperTable* at = copper_;
        while (at != nullptr && at->screen != screen) {
            at = at->next;
        }
        return at;
    }

    // How the screen drawn now lies on the box: the size of its view, the
    // view row its first row is on, the host rows it may draw on (end
    // excluded), and the screen column under each host column.
    struct BandMap {
        u32 view_width;
        u32 view_height;
        u32 top;
        u32 first_row;
        u32 end_row;
        const u16* columns;
    };

    // The host column and host row after a band's screen.
    struct Reach {
        u32 right;
        u32 bottom;
    };

    // Holds the display for the code that changes it, which waits for an
    // interrupt's move of the pointer to end. drawing() is true from before
    // the display is held until after it is let go, so that an interrupt
    // that finds it false cannot wait on the code it interrupted.
    struct Drawing {
        explicit Drawing(AmigaDisplay& display) : display(display) {
            __atomic_add_fetch(&display.drawing_, 1, __ATOMIC_SEQ_CST);
            display.busy_.lock(kHolder);
        }
        ~Drawing() {
            Framebuffer::flush();
            display.busy_.unlock();
            __atomic_sub_fetch(&display.drawing_, 1, __ATOMIC_SEQ_CST);
        }
        AmigaDisplay& display;
    };

    // Where the picture on the screen lies.
    Fit shown_box() const {
        return chipset_ ? chipset_fit_ : Fit{box_x_, box_y_, box_width_, box_height_};
    }

    // Lets everything be drawn over the panel again.
    void drop_panel() {
        fb_.clear_hole();
        panel_ = Fit{};
    }

    // A watch under way on another processor has read the count already:
    // the first hold waits for it to leave the display.
    static void hold_planes(void* ctx, bool on) {
        AmigaDisplay& display = *static_cast<AmigaDisplay*>(ctx);
        if (!on) {
            __atomic_sub_fetch(&display.holds_, 1, __ATOMIC_SEQ_CST);
        } else if (__atomic_add_fetch(&display.holds_, 1, __ATOMIC_SEQ_CST) == 1) {
            const Drawing wait(display);
        }
    }

    // The lock notes who holds it for dumps alone; the display does not ask.
    static constexpr u32 kHolder = 0;

    // Where the pointer's image lies, its top left corner, and the part of
    // it shown over the screen, host pixels, right and bottom excluded.
    struct Placement {
        i64 left = 0;
        i64 top = 0;
        u32 x0 = 0;
        u32 y0 = 0;
        u32 x1 = 0;
        u32 y1 = 0;

        bool operator==(const Placement&) const = default;
        bool holds_row(u64 y) const { return y >= y0 && y < y1; }
    };

    // Shows the pointer where it is now, which was at old_x, old_y.
    void show_pointer_moved(m68k::Machine& m, u32 screen, i32 old_x, i32 old_y) {
        if (chipset_) {
            sync_chipset_pointer();
            return;
        }
        if (screen == applied_screen_ && shadowed()) {
            sync_pointer();
            return;
        }
        const Rect dirty = pointer_dirty(old_x, old_y, pointer_x_, pointer_y_);
        if (screen == applied_screen_ && !simple(applied_layout_)) {
            if (covered_ || chipset_) {
                return;
            }
            native::Bus b(m);
            // Moves the pointer's place before its old and new rows are drawn.
            cover_to(u64{box_x_} + box_width_, u64{box_y_} + box_height_);
            draw_layout(b, applied_layout_, dirty, false);
            sync_pointer();
            return;
        }
        draw_screen(m, screen, dirty, DirtyRows::Shown);
    }

    // The layout state_ publishes, or screen alone at the top when it
    // publishes none. False while Intuition writes it: the caller keeps
    // the one it drew last and the refresh Intuition makes next shows the
    // new one.
    bool take_layout(u32 screen, Layout& out) const {
        if (state_ == nullptr || __atomic_load_n(&state_->shown_count, __ATOMIC_ACQUIRE) == 0) {
            // Cleared entry by entry: gcc 12 fails on "out = Layout{}".
            for (u32 i = 1; i < DisplayState::kMaxShownScreens; ++i) {
                out.shown[i] = ShownScreen();
            }
            out.shown[0] = ShownScreen{screen,
                                      screen + ndk::sc_BitMap,
                                      0,
                                      static_cast<u16>(mode_width()),
                                      static_cast<u16>(mode_height()),
                                      state_ != nullptr && state_->mode_deep,
                                      state_ != nullptr ? state_->mode_fmt : PixFmt::Lut8};
            out.count = 1;
            return true;
        }
        const u32 serial = __atomic_load_n(&state_->shown_serial, __ATOMIC_ACQUIRE);
        if ((serial & 1) != 0) {
            return false;
        }
        __builtin_memcpy(out.shown, state_->shown, sizeof out.shown);
        const u32 count = state_->shown_count;
        out.count = count < DisplayState::kMaxShownScreens ? count : DisplayState::kMaxShownScreens;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        return __atomic_load_n(&state_->shown_serial, __ATOMIC_RELAXED) == serial;
    }

    // One screen at the top: the display behaves as it did before layouts.
    static bool simple(const Layout& layout) {
        return layout.count <= 1 && layout.shown[0].top == 0;
    }

    static u32 index_of(const Layout& layout, u32 screen) {
        for (u32 i = 0; i < layout.count; ++i) {
            if (layout.shown[i].screen == screen) {
                return i;
            }
        }
        return layout.count;
    }

    // The host rows of the box screen i of layout shows on.
    screen_stack::Band band_in_box(const Layout& layout, u32 i) const {
        screen_stack::Stacked stacked[DisplayState::kMaxShownScreens]{};
        for (u32 j = 0; j <= i; ++j) {
            stacked[j] = screen_stack::Stacked{layout.shown[j].top,
                                               at_least_one(layout.shown[j].view_height)};
        }
        return screen_stack::band_of(stacked, i, box_height_, [this](u32 top, u32 view_height) {
            return first_host_row(top, view_height);
        });
    }

    // The screen column under each host column for a view view_width wide.
    const u16* columns_for(u32 view_width) {
        if (view_width == applied_width_) {
            return column_x_;
        }
        for (u32 column = 0; column < box_width_; ++column) {
            band_columns_[column] = static_cast<u16>(screen_column(column, view_width));
        }
        return band_columns_;
    }

    BandMap band_map(const Layout& layout, u32 i) {
        const ShownScreen& s = layout.shown[i];
        const screen_stack::Band band = band_in_box(layout, i);
        const u32 width = s.view_width < kMaxModeWidth ? s.view_width : kMaxModeWidth;
        const u32 view_width = at_least_one(width);
        return BandMap{view_width, at_least_one(s.view_height), s.top, band.top, band.bottom,
                       columns_for(view_width)};
    }

    // Draws the part dirty, in the screen's own pixels, of shown screen i
    // of layout on its band. With cover, the pointer covers what the
    // screen reaches, as for one screen at the top. Returns how far the
    // screen reaches on the box.
    Reach draw_band(native::Bus& b, const Layout& layout, u32 i, const Rect& dirty, bool cover,
                    DirtyRows rows) {
        map_ = i == 0 ? front_map_ : band_map(layout, i);
        const ShownScreen& s = layout.shown[i];
        Reach reach{0, map_.first_row};
        FrontScreen screen{};
        u32 palette[kMaxColours]{};
        if (map_.first_row < map_.end_row && read_screen(b, s.screen, s.bitmap, screen) &&
            read_palette(b, s.screen, palette)) {
            const u32 shown_width = screen.width < map_.view_width ? screen.width : map_.view_width;
            const u32 rows_left = map_.view_height > s.top ? map_.view_height - s.top : 0;
            const u32 shown_height = screen.height < rows_left ? screen.height : rows_left;
            reach = Reach{host_column(static_cast<i32>(shown_width)),
                          host_row(static_cast<i32>(shown_height))};
            if (cover) {
                cover_area(shown_width, shown_height);
            }
            bool read = false;
            const CopperTable* copper = copper_for(s.screen);
            // A refresh of the whole screen also draws the rows that a list
            // takes from somewhere else than the screen's bitmap.
            if (dirty.x0 <= 0 && dirty.y0 <= 0 && dirty.x1 >= static_cast<i32>(screen.width) - 1 &&
                dirty.y1 >= static_cast<i32>(screen.height) - 1) {
                rows = DirtyRows::Shown;
            }
            if (s.deep) {
                read = refresh_deep(b, screen.bitmap, screen.bytes_per_row, palette, s.fmt,
                                    shown_width, shown_height, dirty, s.flash, copper, rows);
            } else {
                const bool copied =
                    i == 0 && prepare_copy(b, screen, shown_width, shown_height, copper);
                read = refresh_planes(b, screen.planes, screen.used, screen.bytes_per_row, palette,
                                      shown_width, shown_height, dirty, copied, copper, rows);
            }
            if (!read) {
                // The background goes where the pixels could not be read.
                reach = Reach{0, map_.first_row};
            }
        }
        map_ = front_map_;
        return reach;
    }

    // Draws the part rect of the view, in pixels of the front screen's
    // view: every screen of layout on its band, and the background beside
    // and below each and above them all.
    void draw_layout(native::Bus& b, const Layout& layout, const Rect& rect, bool cover) {
        const i32 x0 = rect.x0 > 0 ? rect.x0 : 0;
        const i32 y0 = rect.y0 > 0 ? rect.y0 : 0;
        const i32 x1 = at_most(rect.x1, applied_width_);
        const i32 y1 = at_most(rect.y1, applied_height_);
        if (x0 > x1 || y0 > y1) {
            return;
        }
        const u32 left = view_column(x0);
        const u32 right = view_column(x1 + 1);
        const u32 top = view_row(y0);
        const u32 bottom = view_row(y1 + 1);
        u32 uncovered = box_height_;
        u32 above_all = backgrounds_[0];
        for (u32 i = 0; i < layout.count && !covered_; ++i) {
            const ShownScreen& s = layout.shown[i];
            const screen_stack::Band band = band_in_box(layout, i);
            uncovered = band.top < uncovered ? band.top : uncovered;
            const u32 background = backgrounds_[i];
            above_all = band.empty() ? above_all : background;
            if (band.empty() || band.bottom <= top || band.top >= bottom) {
                continue;
            }
            const u64 vw = at_least_one(s.view_width);
            const u64 vh = at_least_one(s.view_height);
            const i32 sx0 = static_cast<i32>(u64{static_cast<u32>(x0)} * vw / applied_width_);
            const i32 sy0 = static_cast<i32>(u64{static_cast<u32>(y0)} * vh / applied_height_);
            const i32 sx1 = static_cast<i32>(
                (u64{static_cast<u32>(x1) + 1} * vw + applied_width_ - 1) / applied_width_);
            const i32 sy1 = static_cast<i32>(
                (u64{static_cast<u32>(y1) + 1} * vh + applied_height_ - 1) / applied_height_);
            const i32 above = static_cast<i32>(s.top);
            const Reach reach = draw_band(
                b, layout, i, Rect{sx0, sy0 - above, sx1 - 1, sy1 - 1 - above}, cover && i == 0,
                DirtyRows::Shown);
            const u32 rows_top = band.top > top ? band.top : top;
            const u32 rows_bottom = band.bottom < bottom ? band.bottom : bottom;
            const u32 screen_bottom = reach.bottom < rows_bottom ? reach.bottom : rows_bottom;
            fill_host(reach.right > left ? reach.right : left, rows_top, right, screen_bottom,
                      background);
            fill_host(left, screen_bottom > rows_top ? screen_bottom : rows_top, right,
                      rows_bottom, background);
        }
        if (covered_) {
            // Covered on the way, as by an interrupt: nothing more is drawn.
            return;
        }
        fill_host(left, top, right, uncovered < bottom ? uncovered : bottom, above_all);
    }

    // Reads what goes beside, below and above the screens of layout inside
    // the box: the border colour, black for deep screens, and for screens
    // that lie as a View does each one's own colour 0, which the chips show
    // where they fetch no planes. True when one of them changed.
    bool take_backgrounds(m68k::Machine& m, const Layout& layout) {
        bool changed = false;
        for (u32 i = 0; i < layout.count; ++i) {
            native::Bus b(m);
            u32 rgb = applied_deep_ ? kBars : kBorder;
            if (place_.lines != 0 &&
                !read_background(b, layout.shown[i].screen, rgb)) {
                rgb = kBars;
            }
            changed = changed || rgb != backgrounds_[i];
            backgrounds_[i] = rgb;
        }
        return changed;
    }

    // Colours what lies beside the box. Around a screen that lies as a View
    // does, the rest of the chip set's picture shows the screen's colour 0,
    // and black lies around that.
    void fill_beside_box() {
        const Fit all{0, 0, static_cast<u32>(fb_.width()), static_cast<u32>(fb_.height())};
        const Fit box{box_x_, box_y_, box_width_, box_height_};
        if (place_.lines != 0) {
            fill_between(all, place_.picture, kChipsetBorder);
            fill_between(place_.picture, box, backgrounds_[0]);
        } else {
            fill_between(all, box, applied_deep_ ? kBars : kBorder);
        }
    }

    void draw_screen(m68k::Machine& m, u32 screen, const Rect& dirty, DirtyRows rows) {
        if (covered_ || chipset_) {
            return;
        }
        if (screen == 0) {
            drop_panel();
            clear(kBorder, true);
            // A screen after it may want another colour there.
            beside_due_ = true;
            applied_screen_ = 0;
            applied_layout_ = Layout{};
            area_right_ = box_x_;
            area_bottom_ = box_y_;
            return;
        }
        Layout layout{};
        if (!take_layout(screen, layout)) {
            layout = applied_layout_;
        }
        if (layout.count == 0) {
            return;
        }
        native::Bus b(m);
        // What covered the display may have drawn all over it.
        beside_due_ = beside_due_ || layout_stale_;
        box_stale_ = adopt_front(layout.shown[0].screen) || box_stale_ || layout_stale_;
        if (take_backgrounds(m, layout)) {
            box_stale_ = true;
            beside_due_ = true;
        }
        if (beside_due_) {
            beside_due_ = false;
            fill_beside_box();
        }
        const Layout before = applied_layout_;
        const bool changed = layout_stale_ || !(layout == before);
        layout_stale_ = false;
        applied_layout_ = layout;
        front_map_ = band_map(layout, 0);
        map_ = front_map_;
        const bool one = simple(layout);
        if (!one) {
            cover_to(u64{box_x_} + box_width_, u64{box_y_} + box_height_);
        }
        // A single screen at the top is drawn as asked, the caller drawing
        // all of it after a change; any other change draws every band, and
        // over a box that shows something else everything is drawn.
        if (box_stale_ || (changed && !(one && simple(before)))) {
            draw_layout(b, layout,
                        Rect{0, 0, static_cast<i32>(applied_width_) - 1,
                             static_cast<i32>(applied_height_) - 1},
                        one);
            box_stale_ = covered_;
        } else {
            const u32 i = index_of(layout, screen);
            if (i == layout.count) {
                return;
            }
            draw_band(b, layout, i, dirty, one && i == 0, rows);
        }
        sync_pointer();
    }

    // The front screen's size and bitmap as the display reads them.
    struct FrontScreen {
        u32 screen;
        u32 width;
        u32 height;
        u32 bitmap;
        u32 bytes_per_row;
        u32 used;
        u32 planes[kMaxPlanes];
    };

    // False when the screen cannot be read or is larger than the display
    // takes.
    template <typename Reader>
    static bool read_screen(Reader& b, u32 screen, u32 bitmap, FrontScreen& out) {
        out.screen = screen;
        out.width = b.r16(screen + ndk::sc_Width);
        out.height = b.r16(screen + ndk::sc_Height);
        if (!b.ok() || out.width > kMaxSide || out.height > kMaxSide) {
            return false;
        }
        out.bitmap = bitmap;
        out.bytes_per_row = b.r16(out.bitmap + ndk::bm_BytesPerRow);
        const u32 depth = b.r8(out.bitmap + ndk::bm_Depth);
        out.used = depth < kMaxPlanes ? depth : kMaxPlanes;
        for (u32 plane = 0; plane < kMaxPlanes; ++plane) {
            out.planes[plane] =
                plane < out.used ? b.r32(out.bitmap + ndk::bm_Planes + plane * 4) : 0;
        }
        return b.ok();
    }

    // The screen's colours, as 0xRRGGBB, from its ColorMap.
    template <typename Reader>
    static bool read_palette(Reader& b, u32 screen, u32* palette) {
        const u32 colour_map = b.r32(screen + ndk::sc_ViewPort + ndk::vp_ColorMap);
        const u8 cm_type = static_cast<u8>(b.r8(colour_map + ndk::cm_Type));
        const u32 cm_count = b.r16(colour_map + ndk::cm_Count);
        const u32 table = b.r32(colour_map + ndk::cm_ColorTable);
        const u32 low_table =
            cm_type >= ndk::COLORMAP_TYPE_V39 ? b.r32(colour_map + ndk::cm_LowColorBits) : 0;
        const u32 palette_count = cm_count < kMaxColours ? cm_count : kMaxColours;
        if (low_table != 0) {
            for (u32 pen = 0; pen < palette_count; ++pen) {
                palette[pen] = colour24(b.r16(table + pen * 2), b.r16(low_table + pen * 2));
            }
        } else {
            for (u32 pen = 0; pen < palette_count; ++pen) {
                palette[pen] = colour(b.r16(table + pen * 2));
            }
        }
        return b.ok();
    }

    // The colour 0 of a screen, as read_palette has it.
    static bool read_background(native::Bus& b, u32 screen, u32& rgb) {
        const u32 colour_map = b.r32(screen + ndk::sc_ViewPort + ndk::vp_ColorMap);
        const u32 table = colour_map != 0 ? b.r32(colour_map + ndk::cm_ColorTable) : 0;
        if (table == 0 || b.r16(colour_map + ndk::cm_Count) == 0) {
            return false;
        }
        const u32 low_table = b.r8(colour_map + ndk::cm_Type) >= ndk::COLORMAP_TYPE_V39
                                  ? b.r32(colour_map + ndk::cm_LowColorBits)
                                  : 0;
        const u32 high = b.r16(table);
        rgb = low_table != 0 ? colour24(high, b.r16(low_table)) : colour(high);
        return b.ok();
    }

    // What the copy of the planes holds: the shown part of a screen's planes.
    struct CopiedPlanes {
        u32 screen;
        u32 planes[kMaxPlanes];
        u32 used;
        u32 bytes_per_row;
        u32 width;
        u32 height;

        bool operator==(const CopiedPlanes&) const = default;
    };

    static const u8* readable_bytes(QuietBus& b, u32 addr, u32 bytes) {
        return b.peek_bytes(addr, bytes);
    }

    static const u8* readable_bytes(native::Bus& b, u32 addr, u32 bytes) {
        m68k::Machine& m = b.machine();
        const u32 at = native::guest_address(m, addr);
        return m.mem.range_ok(at, bytes) ? m.mem.base + at : nullptr;
    }

    static bool bytes_are_zero(const u8* bytes, u32 count) {
        for (u32 i = 0; i < count; ++i) {
            if (bytes[i] != 0) {
                return false;
            }
        }
        return true;
    }

    // Makes the copy hold the shown part of front's planes: true when it
    // does, false when they do not fit it. A copy made anew is not what was
    // drawn: it starts as the complement of the planes, so that the watch
    // draws every row once more unless a refresh draws it first.
    template <typename Reader>
    bool prepare_copy(Reader& b, const FrontScreen& front, u32 shown_width, u32 shown_height,
                      const CopperTable* copper) {
        const CopiedPlanes wanted{front.screen,
                                  {front.planes[0], front.planes[1], front.planes[2],
                                   front.planes[3], front.planes[4], front.planes[5],
                                   front.planes[6], front.planes[7]},
                                  front.used,
                                  front.bytes_per_row,
                                  shown_width,
                                  shown_height};
        if (copy_valid_ && copied_ == wanted) {
            return true;
        }
        copy_valid_ = false;
        const u32 row_bytes = (shown_width + 7) / 8;
        const u64 bytes = u64{row_bytes} * shown_height * front.used;
        if (planes_copy_ == nullptr || bytes == 0 || bytes > planes_copy_capacity_ ||
            row_bytes > front.bytes_per_row) {
            return false;
        }
        copied_ = wanted;
        copy_row_bytes_ = row_bytes;
        for (u32 plane = 0; plane < front.used; ++plane) {
            for (u32 y = 0; y < shown_height; ++y) {
                const u32 at = copper_source(copper, y, plane, front.planes[plane],
                                             front.bytes_per_row);
                const u8* from = readable_bytes(b, at, row_bytes);
                u8* to = copy_row(plane, y);
                for (u32 i = 0; i < row_bytes; ++i) {
                    to[i] = static_cast<u8>(~(from != nullptr ? from[i] : 0));
                }
            }
        }
        copy_valid_ = true;
        watch_row_ = 0;
        return true;
    }

    u8* copy_row(u32 plane, u32 y) {
        return planes_copy_ + (u64{plane} * copied_.height + y) * copy_row_bytes_;
    }

    // Compares the next rows of the front screen's planes with the copy,
    // about budget bytes of them, and draws again those that differ until
    // max_pixels host pixels are stored.
    void watch_planes(m68k::Machine& m, u32 screen, u32 budget, u64 max_pixels) {
        QuietBus b(m);
        const bool laid = applied_layout_.count != 0;
        const u32 bitmap = laid ? applied_layout_.shown[0].bitmap : screen + ndk::sc_BitMap;
        const u32 above = laid ? applied_layout_.shown[0].top : 0;
        FrontScreen front{};
        if (!read_screen(b, screen, bitmap, front)) {
            return;
        }
        const u32 rows_left = applied_height_ > above ? applied_height_ - above : 0;
        const u32 shown_width = front.width < applied_width_ ? front.width : applied_width_;
        const u32 shown_height = front.height < rows_left ? front.height : rows_left;
        const CopperTable* copper = copper_for(screen);
        if (!prepare_copy(b, front, shown_width, shown_height, copper)) {
            return;
        }
        bool palette_read = false;
        bool painter_started = false;
        u32 looked = 0;
        u64 stored = 0;
        const u64 row_pixels = host_column(static_cast<i32>(shown_width));
        for (u32 n = 0; n < shown_height && looked < budget && stored < max_pixels && !covered_ &&
                        !planes_held();
             ++n) {
            const u32 y = watch_row_ < shown_height ? watch_row_ : 0;
            watch_row_ = y + 1 < shown_height ? y + 1 : 0;
            const u8* rows[kMaxPlanes]{};
            bool differs = false;
            for (u32 plane = 0; plane < front.used; ++plane) {
                const u32 at = copper_source(copper, y, plane, front.planes[plane],
                                             front.bytes_per_row);
                rows[plane] = readable_bytes(b, at, copy_row_bytes_);
                const u8* kept = copy_row(plane, y);
                if (rows[plane] != nullptr) {
                    differs = differs ||
                              __builtin_memcmp(rows[plane], kept, copy_row_bytes_) != 0;
                } else {
                    differs = differs || !bytes_are_zero(kept, copy_row_bytes_);
                }
            }
            looked += front.used * copy_row_bytes_;
            if (!differs) {
                continue;
            }
            if (!palette_read) {
                palette_read = true;
                if (!read_palette(b, screen, watch_palette_)) {
                    return;
                }
            }
            if (copper != nullptr && !painter_started) {
                painter_started = true;
                painter_.start(*copper, PixFmt::Lut8, watch_palette_);
            }
            const u8* kept[kMaxPlanes]{};
            for (u32 plane = 0; plane < front.used; ++plane) {
                u8* to = copy_row(plane, y);
                if (rows[plane] != nullptr) {
                    __builtin_memcpy(to, rows[plane], copy_row_bytes_);
                } else {
                    __builtin_memset(to, 0, copy_row_bytes_);
                }
                kept[plane] = to;
            }
            if (copper != nullptr) {
                copper_plane_row(*copper, y, kept, front.used, shown_width);
            } else {
                chunky_row(row_, kept, front.used, watch_palette_, 0, shown_width);
            }
            const u32 top = host_row(static_cast<i32>(y));
            const u32 bottom = host_row(static_cast<i32>(y + 1));
            put_host_rows(top, bottom, 0, static_cast<u32>(row_pixels));
            stored += u64{bottom - top} * row_pixels + 1;
        }
        if (stored > 0) {
            sync_pointer();
        }
    }

    // The dirty part of a screen of bitplanes, a row at a time.
    // With copied, the bytes drawn are kept in the copy and drawn from it.
    // False when the planes cannot be read.
    bool refresh_planes(native::Bus& b, const u32* planes, u32 used, u32 bytes_per_row,
                        u32* palette, u32 shown_width, u32 shown_height, const Rect& dirty,
                        bool copied, const CopperTable* copper, DirtyRows rows) {
        const bool row_table = copper != nullptr && !copper->rows.empty();
        const bool by_source = row_table && rows == DirtyRows::Bitmap && !copper->sources.empty();
        // A list can show parts of the bitmap that lie beside or below the
        // part shown without it.
        const i32 last_x = by_source ? dirty.x1 : at_most(dirty.x1, shown_width);
        const i32 last_y = by_source ? dirty.y1 : at_most(dirty.y1, shown_height);
        const i32 first_x = dirty.x0 > 0 ? dirty.x0 : 0;
        const i32 first_y = dirty.y0 > 0 ? dirty.y0 : 0;
        if (first_x > last_x || first_y > last_y) {
            return true;
        }
        const i32 left_x = row_table ? 0 : first_x;
        const i32 right_x = row_table ? static_cast<i32>(shown_width) - 1 : last_x;
        const u32 host_left = host_column(left_x);
        const u32 host_right = host_column(right_x + 1);
        if (host_left == host_right) {
            return true;
        }
        if (!row_table && host_row(first_y) == host_row(last_y + 1)) {
            return true;
        }
        const u32 count = static_cast<u32>(right_x - left_x + 1);
        const u32 first_bx = static_cast<u32>(left_x) >> 3;
        const u32 last_bx = (static_cast<u32>(left_x) + count - 1) >> 3;
        const u32 bx_count = last_bx - first_bx + 1;
        const u8 first_edge = static_cast<u8>(0xFFu >> (static_cast<u32>(left_x) & 7));
        const u8 last_edge = static_cast<u8>(0xFF00u >> ((static_cast<u32>(right_x) & 7) + 1));
        const u32 row_bytes = (shown_width + 7) / 8;
        i32 start_y = first_y;
        i32 end_y = last_y;
        if (by_source) {
            start_y = 0;
            end_y = static_cast<i32>(shown_height) - 1;
        }
        if (copper != nullptr) {
            painter_.start(*copper, PixFmt::Lut8, palette);
        }
        for (i32 y = start_y; y <= end_y && !covered_; ++y) {
            if (!due_row(y)) {
                continue;
            }
            if (by_source &&
                !copper_row_shows(*copper, static_cast<u32>(y), planes, used, bytes_per_row,
                                  row_bytes, static_cast<u32>(first_y),
                                  static_cast<u32>(last_y))) {
                continue;
            }
            const u32 rows_top = host_row(y);
            const u32 rows_bottom = host_row(y + 1);
            if (rows_top == rows_bottom) {
                continue;
            }
            const u8* plane_ptrs[kMaxPlanes]{};
            if (row_table) {
                m68k::Machine& m = b.machine();
                for (u32 plane = 0; plane < used; ++plane) {
                    const u32 at = copper_source(copper, static_cast<u32>(y), plane, planes[plane],
                                                 bytes_per_row);
                    const u32 address = native::guest_address(m, at);
                    const u8* src =
                        m.mem.range_ok(address, row_bytes) ? m.mem.base + address : nullptr;
                    if (copied) {
                        u8* kept = copy_row(plane, static_cast<u32>(y));
                        if (src != nullptr) {
                            __builtin_memcpy(kept, src, row_bytes);
                        } else {
                            __builtin_memset(kept, 0, row_bytes);
                        }
                        plane_ptrs[plane] = kept;
                    } else {
                        plane_ptrs[plane] = src;
                    }
                }
                copper_plane_row(*copper, static_cast<u32>(y), plane_ptrs, used, shown_width);
            } else {
                const u32 row_offset = static_cast<u32>(y) * bytes_per_row;
                for (u32 plane = 0; plane < used; ++plane) {
                    plane_ptrs[plane] = b.bytes_at(planes[plane] + row_offset + first_bx, bx_count);
                }
                if (!b.ok()) {
                    return false;
                }
                for (u32 plane = 0; copied && plane < used; ++plane) {
                    u8* kept = copy_row(plane, static_cast<u32>(y)) + first_bx;
                    keep_drawn_bits(kept, plane_ptrs[plane], bx_count, first_edge, last_edge);
                    plane_ptrs[plane] = kept;
                }
                if (copper != nullptr) {
                    for (u32 bi = 0; bi < bx_count; ++bi) {
                        const u64 packed = packed_planes(plane_ptrs, used, bi);
                        for (u32 k = 0; k < 8; ++k) {
                            pens_[bi * 8 + k] = static_cast<u8>(packed >> (k * 8));
                        }
                    }
                    painter_.to_row(static_cast<u32>(y));
                    painter_.paint(pens_, first_bx * 8, 0, 0xFF, 0, static_cast<u32>(first_x),
                                   count, row_);
                } else {
                    chunky_row(row_, plane_ptrs, used, palette, static_cast<u32>(first_x), count);
                }
            }
            put_host_rows(rows_top, rows_bottom, host_left, host_right);
        }
        return true;
    }

    // Clears the framebuffer, or only the box, to rgb, and the shadow with
    // it: the pointer is gone then.
    void clear(u32 rgb, bool whole) {
        if (whole) {
            fb_.fill(rgb);
        } else {
            fb_.fill_rect(box_x_, box_y_, box_width_, box_height_, rgb);
        }
        pointer_drawn_ = false;
        if (shadowed()) {
            const u32 value = fb_.pixel_value(rgb);
            const u64 count = u64{box_width_} * box_height_;
            for (u64 i = 0; i < count; ++i) {
                shadow_[i] = value;
            }
        }
    }

    bool shadowed() const {
        return shadow_ != nullptr && u64{box_width_} * box_height_ <= shadow_capacity_;
    }

    // The shadow's pixel for host pixel x, y of the box.
    u32* shadow_at(u64 x, u64 y) {
        return shadow_ + (y - box_y_) * box_width_ + (x - box_x_);
    }

    // The pointer shows over the screen's pixels only: those of a screen
    // shown_width by shown_height from the top left corner of its band.
    void cover_area(u32 shown_width, u32 shown_height) {
        cover_to(u64{box_x_} + host_column(static_cast<i32>(shown_width)),
                 u64{box_y_} + host_row(static_cast<i32>(shown_height)));
    }

    // The pointer shows over the box up to right and bottom, excluded.
    void cover_to(u64 right, u64 bottom) {
        area_right_ = static_cast<u32>(right < fb_.width() ? right : fb_.width());
        area_bottom_ = static_cast<u32>(bottom < fb_.height() ? bottom : fb_.height());
        if (!shadowed()) {
            // Without a shadow the pointer is drawn into the screen's rows,
            // where it is now.
            take_pointer_shape();
            drawn_ = place(pointer_x_, pointer_y_);
            pointer_drawn_ = pointer_visible_;
        }
    }

    // Makes the pointer's shape that of the state; true when it changed.
    bool take_pointer_shape() {
        const PointerShape& shape = pointer_shape();
        if (__builtin_memcmp(&shape, &shape_, sizeof shape_) == 0) {
            return false;
        }
        shape_ = shape;
        return true;
    }

    void put_pointer_at(PointerAt at) {
        pointer_x_ = at.x;
        pointer_y_ = at.y;
        pointer_mode_width_ = mode_width();
        pointer_mode_height_ = mode_height();
    }

    // Where the pointer at x, y lies. Over the chip set's picture that is in
    // the mode it was moved in: the box takes a new mode only when the
    // picture ends.
    Placement place(i32 x, i32 y) const {
        const NormalPlace chip =
            chipset_ ? normal_place(static_cast<u32>(fb_.width()),
                                    static_cast<u32>(fb_.height()), chipset_frame_,
                                    normal_lines(mode_width(), mode_height()))
                     : NormalPlace{};
        if (chipset_ && (chip.lines == 0 || chip.box.width == 0 || chip.box.height == 0)) {
            return Placement{};
        }
        const i64 box_left = chipset_ ? static_cast<i64>(chip.box.x)
                                      : static_cast<i64>(box_x_);
        const i64 box_top = chipset_ ? static_cast<i64>(chip.box.y)
                                     : static_cast<i64>(box_y_);
        const i64 box_right = chipset_ ? box_left + chip.box.width : area_right_;
        const i64 box_bottom = chipset_ ? box_top + chip.box.height : area_bottom_;
        const i64 px = chipset_
                           ? (x >= 0 ? static_cast<i64>(chip.first_column(
                                           static_cast<u32>(x), pointer_mode_width_))
                                     : static_cast<i64>(x) * chip.box.width / pointer_mode_width_)
                           : host_x(x);
        const i64 py = chipset_
                           ? (y >= 0 ? static_cast<i64>(chip.first_row(
                                           static_cast<u32>(y), pointer_mode_height_))
                                     : static_cast<i64>(y) * chip.box.height / pointer_mode_height_)
                           : host_y(y);
        const i64 left = box_left + px - static_cast<i64>(shape_.hot_x) * pointer_pixel_width_;
        const i64 top = box_top + py - static_cast<i64>(shape_.hot_y) * pointer_pixel_height_;
        const i64 right = left + i64{shape_.width < kMaxPointerWidth ? shape_.width
                                                                     : kMaxPointerWidth} *
                                     pointer_pixel_width_;
        const i64 bottom = top + i64{shape_.height < kMaxPointerHeight ? shape_.height
                                                                       : kMaxPointerHeight} *
                                     pointer_pixel_height_;
        const i64 x0 = left > box_left ? left : box_left;
        const i64 y0 = top > box_top ? top : box_top;
        const i64 x1 = right < box_right ? right : box_right;
        const i64 y1 = bottom < box_bottom ? bottom : box_bottom;
        if (x0 >= x1 || y0 >= y1) {
            return Placement{left, top, 0, 0, 0, 0};
        }
        return Placement{left, top, static_cast<u32>(x0), static_cast<u32>(y0),
                         static_cast<u32>(x1), static_cast<u32>(y1)};
    }

    // Marks the host rows a chipset pointer placement covers dirty.
    void mark_pointer_dirty(const Placement& p) {
        if (p.x0 >= p.x1 || dirty_ == nullptr || !chipset_ || !chipset_backed_) {
            return;
        }
        const u64 bottom = u64{chipset_fit_.y} + chipset_fit_.height;
        for (u64 y = p.y0; y < p.y1 && y < dirty_rows_ && y < fb_.height(); ++y) {
            if (y >= chipset_fit_.y && y < bottom) {
                dirty_[y] = 1;
            }
        }
    }

    // Moves the chipset pointer to where the state wants it, marking the
    // rows of its old and new places dirty. True when it moved or changed.
    bool update_chipset_pointer() {
        if (!chipset_) {
            return false;
        }
        const bool show = chipset_pointer_ && pointer_visible_ && chipset_backed_;
        const bool reshaped = show && take_pointer_shape();
        const Placement next = show ? place(pointer_x_, pointer_y_) : Placement{};
        const bool next_drawn = show && next.x0 < next.x1;
        if (!reshaped && pointer_drawn_ == next_drawn &&
            (!pointer_drawn_ || next == drawn_)) {
            return false;
        }
        if (pointer_drawn_) {
            mark_pointer_dirty(drawn_);
        }
        drawn_ = next;
        pointer_drawn_ = next_drawn;
        if (next_drawn) {
            mark_pointer_dirty(next);
        }
        return true;
    }

    // Copies dirty chipset rows to the framebuffer, with the pointer over
    // the rows it covers. The caller holds the display lock.
    u64 present_chipset_locked() {
        if (!chipset_ || !chipset_backed_ || covered_ || switching_) {
            return 0;
        }
        const u32 bottom = chipset_fit_.y + chipset_fit_.height;
        if (chipset_border_due_) {
            chipset_border_due_ = false;
            fill_between(Fit{0, 0, static_cast<u32>(fb_.width()),
                             static_cast<u32>(fb_.height())},
                         chipset_fit_, kChipsetBorder);
        }
        const bool pointer = chipset_pointer_ && pointer_drawn_;
        const u32 width = chipset_fit_.width;
        u64 stored = 0;
        for (u32 y = chipset_fit_.y; y < bottom && y < fb_.height(); ++y) {
            if (dirty_[y] == 0) {
                continue;
            }
            dirty_[y] = 0;
            if (pointer && drawn_.holds_row(y)) {
                copy_row_wide(with_pointer_, back_row(y), width);
                paint_into(with_pointer_, chipset_fit_.x, y, width);
                fb_.store_row_wide(chipset_fit_.x, y, with_pointer_, width);
            } else {
                fb_.store_row_wide(chipset_fit_.x, y, back_row(y), width);
            }
            stored += width;
        }
        return stored;
    }

    // Shows the chipset pointer at its new place, or puts back the picture
    // where it was. The caller holds the display lock.
    void sync_chipset_pointer() {
        if (!chipset_ || covered_) {
            return;
        }
        if (update_chipset_pointer()) {
            (void)present_chipset_locked();
        }
    }

    // With a shadow, shows the pointer as the state wants it: at its place
    // in its shape, or not at all.
    void sync_pointer() {
        if (chipset_) {
            if (!covered_) {
                sync_chipset_pointer();
            }
            return;
        }
        if (!shadowed() || covered_) {
            return;
        }
        const bool reshaped = take_pointer_shape();
        if (!pointer_visible_ || applied_screen_ == 0) {
            put_pointer(Placement{});
            return;
        }
        const Placement next = place(pointer_x_, pointer_y_);
        if (!pointer_drawn_ || next != drawn_ || reshaped) {
            put_pointer(next);
        }
    }

    // Puts back from the shadow what the pointer covers and does not cover
    // at next, then draws it at next. Only the two rectangles are written.
    void put_pointer(const Placement& next) {
        if (pointer_drawn_) {
            for (u64 y = drawn_.y0; y < drawn_.y1; ++y) {
                if (!next.holds_row(y)) {
                    restore(drawn_.x0, drawn_.x1, y);
                    continue;
                }
                restore(drawn_.x0, next.x0 < drawn_.x1 ? next.x0 : drawn_.x1, y);
                restore(next.x1 > drawn_.x0 ? next.x1 : drawn_.x0, drawn_.x1, y);
            }
        }
        drawn_ = next;
        pointer_drawn_ = next.x0 < next.x1;
        const u64 width = next.x1 - next.x0;
        for (u64 y = next.y0; y < next.y1 && pointer_drawn_; ++y) {
            __builtin_memcpy(with_pointer_, shadow_at(next.x0, y), width * 4);
            paint_into(with_pointer_, next.x0, y, width);
            fb_.store_row(next.x0, y, with_pointer_, width);
        }
    }

    void restore(u64 x0, u64 x1, u64 y) {
        if (x0 < x1) {
            fb_.store_row(x0, y, shadow_at(x0, y), x1 - x0);
        }
    }

    // Paints the drawn pointer over row, the count host pixels of row y from
    // column left.
    void paint_into(u32* row, u64 left, u64 y, u64 count) const {
        const u64 first = left > drawn_.x0 ? left : drawn_.x0;
        const u64 end = left + count < drawn_.x1 ? left + count : drawn_.x1;
        if (!pointer_drawn_ || !drawn_.holds_row(y) || first >= end) {
            return;
        }
        paint_pointer(shape_, drawn_.left, drawn_.top, pointer_pixel_width_,
                      pointer_pixel_height_,
                      Rect{static_cast<i32>(first), static_cast<i32>(y),
                           static_cast<i32>(end - 1), static_cast<i32>(y)},
                      [this, row, left](i64 x, i64, i64 width, i64, u32 rgb) {
                          const u32 value = fb_.pixel_value(rgb);
                          for (i64 i = 0; i < width; ++i) {
                              row[static_cast<u64>(x) - left + i] = value;
                          }
                      });
    }

    static u32 at_least_one(u32 value) { return value > 0 ? value : 1; }

    // The nominal size of the front screen's mode as state publishes it, bounded
    // so that it fits the row buffer and the tables.
    u32 mode_width() const {
        const u32 width = state_ != nullptr ? state_->mode_width : kDefaultModeWidth;
        return at_least_one(width < kMaxModeWidth ? width : kMaxModeWidth);
    }

    u32 mode_height() const {
        const u32 height = state_ != nullptr ? state_->mode_height : kDefaultModeHeight;
        return at_least_one(height < kMaxSide ? height : kMaxSide);
    }

    u32 mode_ticks_x() const {
        const u32 ticks = state_ != nullptr ? state_->mode_ticks_x : kDefaultTicks;
        return ticks != 0 ? ticks : kDefaultTicks;
    }

    u32 mode_ticks_y() const {
        const u32 ticks = state_ != nullptr ? state_->mode_ticks_y : kDefaultTicks;
        return ticks != 0 ? ticks : kDefaultTicks;
    }

    // Makes the box show screen in the mode and pixel shape of the state. A
    // change of them keeps the picture in the box until the caller draws all
    // of it, so that no empty box shows in between; beside the box goes the
    // border colour when the box moved or the kind changed. The pointer keeps
    // its place on the monitor, not its screen pixel. True when it changed.
    bool adopt_front(u32 screen) {
        const u32 width = mode_width();
        const u32 height = mode_height();
        const u32 ticks_x = mode_ticks_x();
        const u32 ticks_y = mode_ticks_y();
        const bool deep = state_ != nullptr && state_->mode_deep;
        NormalPlace place = wanted_place();
        if (screen == applied_screen_ && width == applied_width_ && height == applied_height_ &&
            ticks_x == applied_ticks_x_ && ticks_y == applied_ticks_y_ &&
            deep == applied_deep_ && place == place_) {
            return false;
        }
        const Fit before{box_x_, box_y_, box_width_, box_height_};
        put_pointer_at(PointerAt{
            static_cast<i32>(static_cast<i64>(pointer_x_) * width / pointer_mode_width_),
            static_cast<i32>(static_cast<i64>(pointer_y_) * height / pointer_mode_height_)});
        applied_screen_ = screen;
        applied_width_ = width;
        applied_height_ = height;
        applied_ticks_x_ = ticks_x;
        applied_ticks_y_ = ticks_y;
        copy_valid_ = false;
        // With an adapter that changes mode, the display takes a deep
        // screen's own size, and the size it started in for an Amiga one.
        const bool kind_changed = deep != applied_deep_;
        bool switched = false;
        if (mode_switch_ != nullptr) {
            // The adapter's framebuffer may be the same memory mapped
            // otherwise: what goes to the old one goes first.
            Framebuffer::flush();
            switching_ = true;
            const u32 want_width = deep ? width : home_width_;
            const u32 want_height = deep ? height : home_height_;
            Framebuffer next;
            switched = (want_width != fb_.width() || want_height != fb_.height()) &&
                       mode_switch_(want_width, want_height, next);
            // A size the adapter cannot show falls back to the starting size,
            // and the screen is scaled into that.
            if (!switched && deep && (want_width != fb_.width() || want_height != fb_.height()) &&
                (fb_.width() != home_width_ || fb_.height() != home_height_)) {
                switched = mode_switch_(home_width_, home_height_, next);
            }
            if (switched) {
                fb_ = next;
                note_back_buffer();
            }
            switching_ = false;
        }
        // A deep screen's pixels are square: it fills as much of the
        // framebuffer as its shape allows, with black beside it. An Amiga
        // screen gets the box its pixel shape allows between it and 16:10,
        // with the border colour beside it, or the place of a View.
        applied_deep_ = deep;
        const u32 shape_width = static_cast<u32>(u64{width} * ticks_x);
        const u32 shape_height = static_cast<u32>(u64{height} * ticks_y);
        Fit box = deep ? fit_square(static_cast<u32>(fb_.width()), static_cast<u32>(fb_.height()),
                                    width, height)
                       : fit_amiga(static_cast<u32>(fb_.width()),
                                   static_cast<u32>(fb_.height()), shape_width, shape_height,
                                   kMaxBoxWidth, kMaxBoxHeight);
        box.width = box.width < kMaxBoxWidth ? box.width : kMaxBoxWidth;
        box.height = box.height < kMaxBoxHeight ? box.height : kMaxBoxHeight;
        // The pointer is as large in either box.
        const Fit usual = box;
        place = wanted_place();
        const bool place_changed = !(place == place_);
        place_ = place;
        if (place.lines != 0) {
            box = place.box;
        }
        const bool box_moved = !(box == before);
        if (box_moved || switched) {
            drop_panel();
        }
        box_x_ = box.x;
        box_y_ = box.y;
        box_width_ = box.width;
        box_height_ = box.height;
        if (deep) {
            pointer_pixel_width_ = at_least_one(usual.width / width);
            pointer_pixel_height_ = at_least_one(usual.height / height);
        } else {
            pointer_pixel_width_ = at_least_one(usual.width / kPointerPixelsAcross);
            pointer_pixel_height_ = at_least_one(usual.height / kPointerPixelsDown);
        }
        map_mode();
        pointer_drawn_ = false;
        // The chip set's display may have drawn outside the box, and a new
        // framebuffer holds nothing yet.
        if (switched) {
            clear(deep ? kBars : kBorder, true);
        }
        beside_due_ = beside_due_ || deep || kind_changed || chipset_left_ || box_moved ||
                      place_changed;
        chipset_left_ = false;
        return true;
    }

    // Where the front screen goes when it lies as a View does: only one
    // that a normal display of the chip set holds.
    NormalPlace wanted_place() const {
        if (state_ == nullptr || !state_->mode_as_view || state_->mode_deep) {
            return NormalPlace{};
        }
        const NormalPlace place =
            normal_place(static_cast<u32>(fb_.width()), static_cast<u32>(fb_.height()),
                         chipset_frame_, normal_lines(mode_width(), mode_height()));
        return place.picture.width <= kMaxBoxWidth && place.picture.height <= kMaxBoxHeight
                   ? place
                   : NormalPlace{};
    }

    // Clears the framebuffer for the chip set's display, fits the frame of
    // its window that is shown, and looks up the window's column under every
    // host column and the first host row of every row, so that drawing a row
    // divides nothing. A row outside the frame covers no host row. A line
    // holds rows_per_line rows, which share the frame's lines in the box.
    void enter_chipset(u32 width, u32 height, u32 aspect_width, const WindowFrame& frame,
                       u32 rows_per_line) {
        // One over the same picture stays.
        const Fit before = shown_box();
        chipset_ = true;
        chipset_stale_ = false;
        chipset_width_ = width;
        chipset_height_ = height;
        chipset_rows_per_line_ = rows_per_line;
        chipset_aspect_ = aspect_width;
        chipset_frame_ = frame;
        const Fit box = fit_square(static_cast<u32>(fb_.width()), static_cast<u32>(fb_.height()),
                                   frame.width, frame.height);
        chipset_fit_ = Fit{box.x, box.y, box.width < kMaxBoxWidth ? box.width : kMaxBoxWidth,
                           box.height};
        if (!(chipset_fit_ == before)) {
            drop_panel();
        }
        // Each host column and row is looked up through the frame, from its
        // edge into the window, so that a normal display in it rounds the
        // same on every side.
        for (u32 column = 0; column < chipset_fit_.width; ++column) {
            const u64 at = (u64{frame.left} * box.width + u64{column} * frame.width) * width /
                           (u64{box.width} * aspect_width);
            chipset_column_[column] = static_cast<u16>(at < width ? at : width - 1);
        }
        const u32 rows = height * rows_per_line;
        const u32 frame_top = frame.top * rows_per_line;
        const u32 frame_height = frame.height * rows_per_line;
        for (u32 row = 0; row <= rows; ++row) {
            const u32 past = row < frame_top ? 0 : row - frame_top;
            const u32 in = past < frame_height ? past : frame_height;
            chipset_row_top_[row] =
                static_cast<u32>(box.y + u64{in} * box.height / frame_height);
        }
        pointer_drawn_ = false;
        chipset_backed_ = can_back_chipset();
        // What is shown stays until the first frame is whole, so that a
        // program that goes back and forth between a screen and the chip
        // set's picture shows no black in between.
        chipset_border_due_ = chipset_backed_;
        if (chipset_backed_) {
            clear_back(kChipsetBorder);
        } else {
            fb_.fill(kChipsetBorder);
        }
    }

    void note_back_buffer() {
        const bool backs = shadow_ != nullptr && dirty_ != nullptr &&
                           u64{fb_.width()} * fb_.height() <= shadow_capacity_ &&
                           fb_.height() <= dirty_rows_;
        __atomic_store_n(&backs_framebuffer_, backs, __ATOMIC_RELEASE);
    }

    // Whether the shadow holds the chip set picture's box and dirty marks
    // every framebuffer row it lies on.
    bool can_back_chipset() const {
        return shadow_ != nullptr && dirty_ != nullptr && chipset_fit_.width != 0 &&
               u64{chipset_fit_.x} + chipset_fit_.width <= fb_.width() &&
               u64{chipset_fit_.y} + chipset_fit_.height <= fb_.height() &&
               u64{chipset_fit_.width} * chipset_fit_.height <= shadow_capacity_ &&
               u64{chipset_fit_.y} + chipset_fit_.height <= dirty_rows_;
    }

    // The back buffer's first pixel of framebuffer row y, which lies on
    // chipset_fit_.
    u32* back_row(u32 y) { return shadow_ + u64{y - chipset_fit_.y} * chipset_fit_.width; }

    // Copies count pixels to to eight bytes at a time: the kernel's memcpy,
    // a byte at a time, is too slow for a row drawn every frame.
    static void copy_row_wide(u32* to, const u32* from, u64 count) {
        if (count != 0 && (reinterpret_cast<u64>(to) & 7) != 0) {
            *to++ = *from++;
            --count;
        }
        u64 pairs = count / 2;
        asm volatile("rep movsq" : "+D"(to), "+S"(from), "+c"(pairs) : : "memory");
        if (count % 2 != 0) {
            *to = *from;
        }
    }

    // Colour rgb on the part of outer that inner, which lies in it, leaves.
    void fill_between(const Fit& outer, const Fit& inner, u32 rgb) {
        const u32 right = inner.x + inner.width;
        const u32 bottom = inner.y + inner.height;
        const u32 outer_right = outer.x + outer.width;
        const u32 outer_bottom = outer.y + outer.height;
        fill_span(outer.x, outer.y, outer_right, inner.y, rgb);
        fill_span(outer.x, inner.y, inner.x, bottom, rgb);
        fill_span(right, inner.y, outer_right, bottom, rgb);
        fill_span(outer.x, bottom, outer_right, outer_bottom, rgb);
    }

    // The framebuffer from left, top to right, bottom, both excluded.
    void fill_span(u32 left, u32 top, u32 right, u32 bottom, u32 rgb) {
        if (left < right && top < bottom) {
            fb_.fill_rect(left, top, right - left, bottom - top, rgb);
        }
    }

    // Clears the back buffer's box to rgb and marks every host row of it
    // dirty.
    void clear_back(u32 rgb) {
        const u32 value = fb_.pixel_value(rgb);
        for (u32 x = 0; x < chipset_fit_.width; ++x) {
            plain_[x] = value;
        }
        const u32 bottom = chipset_fit_.y + chipset_fit_.height;
        for (u32 y = chipset_fit_.y; y < bottom; ++y) {
            copy_row_wide(back_row(y), plain_, chipset_fit_.width);
            dirty_[y] = 1;
        }
    }

    void note_unbuffered() {
        if (unbuffered_note_ == UnbufferedNote::None) {
            unbuffered_note_ = UnbufferedNote::Pending;
        }
    }

    // Row row of the chip set's window, its pixels in 0xRRGGBB, on the host
    // rows it covers. Rows go from 0 to height * rows_per_line. Each pixel
    // is put in the framebuffer's order once, in row_, however many host
    // columns show it. With a back buffer the rows go there and are marked
    // dirty, storing nothing in the framebuffer; without one they go
    // straight to it. Returns the host pixels stored in the framebuffer.
    u64 put_chipset_row(u32 row, const u32* pixels) {
        if (row >= chipset_height_ * chipset_rows_per_line_ ||
            chipset_row_top_[row] == chipset_row_top_[row + 1]) {
            return 0;
        }
        const u32 width = chipset_fit_.width;
        for (u32 x = 0; x < chipset_width_; ++x) {
            row_[x] = fb_.pixel_value(pixels[x]);
        }
        for (u32 i = 0; i < width; ++i) {
            plain_[i] = row_[chipset_column_[i]];
        }
        u64 stored = 0;
        const u32 bottom = chipset_row_top_[row + 1];
        for (u32 y = chipset_row_top_[row]; y < bottom && y < fb_.height(); ++y) {
            if (chipset_backed_) {
                copy_row_wide(back_row(y), plain_, width);
                dirty_[y] = 1;
            } else {
                fb_.store_row_wide(chipset_fit_.x, y, plain_, width);
                stored += width;
            }
        }
        return stored;
    }

    // The dirty part of a deep screen, a row at a time: its pixels from the
    // bitmap's pixel memory, through the palette on LUT8. A screen of more
    // than 8 bits a pixel has its colours inverted while it flashes. False
    // when it cannot be read.
    bool refresh_deep(native::Bus& b, u32 bitmap, u32 bytes_per_row, u32* palette,
                      PixFmt fmt, u32 shown_width, u32 shown_height, const Rect& dirty,
                      bool flash, const CopperTable* copper, DirtyRows rows) {
        const u32 step = bytes_per_pixel(fmt);
        const u32 pixels = b.r32(bitmap + ndk::bm_Planes);
        const bool row_table = copper != nullptr && !copper->rows.empty();
        const bool by_source = row_table && rows == DirtyRows::Bitmap && !copper->sources.empty();
        const i32 last_x = by_source ? dirty.x1 : at_most(dirty.x1, shown_width);
        const i32 last_y = by_source ? dirty.y1 : at_most(dirty.y1, shown_height);
        const i32 first_x = dirty.x0 > 0 ? dirty.x0 : 0;
        const i32 first_y = dirty.y0 > 0 ? dirty.y0 : 0;
        if (!b.ok() || u64{shown_width} * step > bytes_per_row) {
            return false;
        }
        if (first_x > last_x || first_y > last_y) {
            return true;
        }
        const i32 left_x = row_table ? 0 : first_x;
        const i32 right_x = row_table ? static_cast<i32>(shown_width) - 1 : last_x;
        const u32 host_left = host_column(left_x);
        const u32 host_right = host_column(right_x + 1);
        if (host_left == host_right) {
            return true;
        }
        if (!row_table && host_row(first_y) == host_row(last_y + 1)) {
            return true;
        }
        const u32 count = static_cast<u32>(right_x - left_x + 1);
        const u32 bytes = shown_width * step;
        i32 start_y = first_y;
        i32 end_y = last_y;
        if (by_source) {
            start_y = 0;
            end_y = static_cast<i32>(shown_height) - 1;
        }
        if (copper != nullptr) {
            painter_.start(*copper, fmt, palette);
        }
        for (i32 y = start_y; y <= end_y && !covered_; ++y) {
            if (!due_row(y)) {
                continue;
            }
            if (by_source &&
                !copper_row_shows(*copper, static_cast<u32>(y), &pixels, 1, bytes_per_row, bytes,
                                  static_cast<u32>(first_y), static_cast<u32>(last_y))) {
                continue;
            }
            const u32 rows_top = host_row(y);
            const u32 rows_bottom = host_row(y + 1);
            if (rows_top == rows_bottom) {
                continue;
            }
            const u8* src = nullptr;
            if (row_table) {
                painter_.to_row(static_cast<u32>(y));
                const CopperRow row = copper_row(*copper, static_cast<u32>(y));
                if (copper->sources.empty()) {
                    src = b.bytes_at(pixels + static_cast<u32>(y) * bytes_per_row, bytes);
                    if (src == nullptr) {
                        return false;
                    }
                } else {
                    const u32 at = copper_source(copper, static_cast<u32>(y), 0, pixels,
                                                 bytes_per_row);
                    const u32 aligned = at - (at - pixels) % step;
                    m68k::Machine& m = b.machine();
                    const u32 address = native::guest_address(m, aligned);
                    if (m.mem.range_ok(address, bytes)) {
                        src = m.mem.base + address;
                    }
                }
                painter_.paint(src, 0, row.shift[0], row.planes, row.exclusive, 0, shown_width,
                               row_);
            } else {
                if (copper != nullptr) {
                    painter_.to_row(static_cast<u32>(y));
                }
                src = b.bytes_at(pixels + static_cast<u32>(y) * bytes_per_row +
                                     static_cast<u32>(first_x) * step,
                                 count * step);
                if (src == nullptr) {
                    return false;
                }
                if (copper != nullptr) {
                    painter_.paint(src, static_cast<u32>(first_x), 0, 0xFF, 0,
                                   static_cast<u32>(first_x), count, row_);
                } else {
                    row_to_framebuffer(fmt, src, count, palette, true, row_ + first_x);
                }
            }
            if (flash && fmt != PixFmt::Lut8) {
                const u32 flash_from = row_table ? 0 : static_cast<u32>(first_x);
                for (u32 i = 0; i < count; ++i) {
                    row_[flash_from + i] ^= 0xFFFFFFu;
                }
            }
            put_host_rows(rows_top, rows_bottom, host_left, host_right);
        }
        return true;
    }

    // The first host column and row of the box that show a column and a row
    // of a view of the size given, and what a host column and row show: the
    // view fills the box, or lies in it as the chip set's picture has it.
    u32 first_host_column(u32 x, u32 view_width) const {
        return place_.lines != 0
                   ? place_.first_column(x, view_width)
                   : static_cast<u32>((u64{x} * box_width_ + view_width - 1) / view_width);
    }
    u32 first_host_row(u32 y, u32 view_height) const {
        return place_.lines != 0 ? place_.first_row(y, view_height)
                                 : screen_stack::first_row(y, view_height, box_height_);
    }
    u32 screen_column(u32 host, u32 view_width) const {
        return place_.lines != 0 ? place_.column_at(host, view_width)
                                 : static_cast<u32>(u64{host} * view_width / box_width_);
    }
    u32 screen_row(u32 host, u32 view_height) const {
        return place_.lines != 0 ? place_.row_at(host, view_height)
                                 : static_cast<u32>(u64{host} * view_height / box_height_);
    }

    // Looks up, for every host column and row of the box, the screen pixel it
    // shows in the applied mode.
    void map_mode() {
        for (u32 column = 0; column < box_width_; ++column) {
            column_x_[column] = static_cast<u16>(screen_column(column, applied_width_));
        }
        for (u32 row = 0; row < box_height_; ++row) {
            row_y_[row] = static_cast<u16>(screen_row(row, applied_height_));
        }
        front_map_ = BandMap{applied_width_, applied_height_, 0, 0, box_height_, column_x_};
        map_ = front_map_;
    }

    // The first host column of the box that shows screen column x of the
    // band's view, or the column after the last when x is the view width. A
    // column no host column shows has the same value as the next, so that
    // its range is empty.
    u32 host_column(i32 x) const {
        return first_host_column(static_cast<u32>(x), map_.view_width);
    }

    // The first host row of the box that shows view row y of the band,
    // kept inside the band it may draw on.
    u32 host_row(i32 y) const {
        const u32 row = first_host_row(map_.top + static_cast<u32>(y), map_.view_height);
        return row < map_.first_row ? map_.first_row : row > map_.end_row ? map_.end_row : row;
    }

    // The first host column and row of a pixel of the front screen's view.
    u32 view_column(i32 x) const {
        return first_host_column(static_cast<u32>(x), applied_width_);
    }

    u32 view_row(i32 y) const {
        return first_host_row(static_cast<u32>(y), applied_height_);
    }

    // The position of a screen pixel as host pixels from the top left of the box.
    i64 host_x(i32 x) const {
        if (place_.lines != 0 && x >= 0) {
            return first_host_column(static_cast<u32>(x), applied_width_);
        }
        return i64{x} * box_width_ / applied_width_;
    }
    i64 host_y(i32 y) const {
        if (place_.lines != 0 && y >= 0) {
            return first_host_row(static_cast<u32>(y), applied_height_);
        }
        return i64{y} * box_height_ / applied_height_;
    }

    // Takes into the copy only the bits of the pixels drawn: the edge bytes
    // keep the rest as drawn before, so that the watch still finds a write
    // beside the drawn pixels in the same byte.
    static void keep_drawn_bits(u8* kept, const u8* from, u32 count, u8 first_edge,
                                u8 last_edge) {
        for (u32 i = 0; i < count; ++i) {
            u8 mask = 0xFF;
            if (i == 0) {
                mask &= first_edge;
            }
            if (i + 1 == count) {
                mask &= last_edge;
            }
            kept[i] = static_cast<u8>((kept[i] & ~mask) | (from[i] & mask));
        }
    }

    // The pen bits of the eight pixels of byte bi of each plane, one byte a
    // pixel in the u64. A null plane reads as zeros.
    static u64 packed_planes(const u8* const* plane_ptrs, u32 used, u32 bi) {
        u64 packed = 0;
        for (u32 plane = 0; plane < used; ++plane) {
            const u8* bytes = plane_ptrs[plane];
            packed |= kBitSpread.entries[bytes != nullptr ? bytes[bi] : 0] << plane;
        }
        return packed;
    }

    // Converts count pixels of one screen row, starting at x, into row[x...],
    // from the bytes of each plane that hold them.
    static void chunky_row(u32* row, const u8* const* plane_ptrs, u32 used, const u32* palette,
                           u32 x, u32 count) {
        u32 remaining = count;
        for (u32 bi = 0; remaining > 0; ++bi) {
            const u64 packed = packed_planes(plane_ptrs, used, bi);
            const u32 bit_off = x & 7;
            const u32 avail = 8 - bit_off;
            const u32 chunk = remaining < avail ? remaining : avail;
            if (chunk == 8) {
                row[x + 0] = palette[packed & 0xFF];
                row[x + 1] = palette[(packed >> 8) & 0xFF];
                row[x + 2] = palette[(packed >> 16) & 0xFF];
                row[x + 3] = palette[(packed >> 24) & 0xFF];
                row[x + 4] = palette[(packed >> 32) & 0xFF];
                row[x + 5] = palette[(packed >> 40) & 0xFF];
                row[x + 6] = palette[(packed >> 48) & 0xFF];
                row[x + 7] = palette[(packed >> 56) & 0xFF];
            } else {
                u64 p = packed >> (bit_off * 8);
                for (u32 k = 0; k < chunk; ++k) {
                    row[x + k] = palette[p & 0xFF];
                    p >>= 8;
                }
            }
            x += chunk;
            remaining -= chunk;
        }
    }

    // Screen row y of the planes at rows, null for one of zeros, from its left
    // edge, into row_ with the list's colours.
    void copper_plane_row(const CopperTable& table, u32 y, const u8* const* rows, u32 used,
                          u32 shown_width) {
        painter_.to_row(y);
        const CopperRow row = copper_row(table, y);
        if (row.shift[0] == row.shift[1]) {
            for (u32 bi = 0; bi * 8 < shown_width; ++bi) {
                const u64 packed = packed_planes(rows, used, bi);
                for (u32 k = 0; k < 8; ++k) {
                    pens_[bi * 8 + k] = static_cast<u8>(packed >> (k * 8));
                }
            }
            painter_.paint(pens_, 0, row.shift[0], row.planes, row.exclusive, 0, shown_width,
                           row_);
            return;
        }
        for (u32 bi = 0; bi * 8 < shown_width; ++bi) {
            const u64 packed = packed_planes(rows, used, bi);
            const u64 odd = packed & 0x5555555555555555ULL;
            const u64 even = packed & 0xAAAAAAAAAAAAAAAAULL;
            for (u32 k = 0; k < 8; ++k) {
                pens_[bi * 8 + k] = static_cast<u8>(odd >> (k * 8));
                pens_even_[bi * 8 + k] = static_cast<u8>(even >> (k * 8));
            }
        }
        const u32 s0 = row.shift[0];
        const u32 s1 = row.shift[1];
        for (u32 x = shown_width; x-- > 0;) {
            const u32 odd = x >= s0 ? pens_[x - s0] : 0;
            const u32 even = x >= s1 ? pens_even_[x - s1] : 0;
            pens_[x] = static_cast<u8>(odd | even);
        }
        painter_.paint(pens_, 0, 0, row.planes, row.exclusive, 0, shown_width, row_);
    }

    // The shape the pointer is drawn in: the one the state publishes, else the arrow.
    const PointerShape& pointer_shape() const {
        return state_ != nullptr && state_->pointer != nullptr ? *state_->pointer
                                                               : kDefaultPointerShape;
    }

    // The screen pixels under the pointer rectangles at two positions, empty
    // when the rectangles lie outside the box.
    Rect pointer_dirty(i32 x0, i32 y0, i32 x1, i32 y1) const {
        const PointerShape& shape = pointer_shape();
        const i64 hot_x = static_cast<i64>(shape.hot_x) * pointer_pixel_width_;
        const i64 hot_y = static_cast<i64>(shape.hot_y) * pointer_pixel_height_;
        const i64 image_width = static_cast<i64>(shape.width) * pointer_pixel_width_;
        const i64 image_height = static_cast<i64>(shape.height) * pointer_pixel_height_;
        const i64 left_a = host_x(x0);
        const i64 left_b = host_x(x1);
        const i64 top_a = host_y(y0);
        const i64 top_b = host_y(y1);
        const i64 left = (left_a < left_b ? left_a : left_b) - hot_x;
        const i64 top = (top_a < top_b ? top_a : top_b) - hot_y;
        const i64 right = (left_a > left_b ? left_a : left_b) - hot_x + image_width - 1;
        const i64 bottom = (top_a > top_b ? top_a : top_b) - hot_y + image_height - 1;
        const i64 first_column = left > 0 ? left : 0;
        const i64 first_row = top > 0 ? top : 0;
        const i64 box_right = static_cast<i64>(box_width_) - 1;
        const i64 box_bottom = static_cast<i64>(box_height_) - 1;
        const i64 last_column = right < box_right ? right : box_right;
        const i64 last_row = bottom < box_bottom ? bottom : box_bottom;
        if (first_column > last_column || first_row > last_row) {
            return Rect{0, 0, -1, -1};
        }
        return Rect{column_x_[first_column], row_y_[first_row], column_x_[last_column],
                    row_y_[last_row]};
    }

    // Shows the screen row in row_ on the host rows rows_top to rows_bottom
    // (excluded) of the box, from host column host_left to host_right
    // (excluded), with the pointer over it, and keeps it in the shadow. The
    // host row is built in memory, the pointer included, and stored once for
    // each row it shows on, so that nothing is read back from video memory.
    void put_host_rows(u32 rows_top, u32 rows_bottom, u32 host_left, u32 host_right) {
        const u64 left = u64{box_x_} + host_left;
        if (left >= fb_.width()) {
            return;
        }
        const u64 room = fb_.width() - left;
        const u64 span = host_right - host_left < room ? host_right - host_left : room;
        for (u64 i = 0; i < span; ++i) {
            plain_[i] = fb_.pixel_value(row_[map_.columns[host_left + i]]);
        }
        store_plain_rows(rows_top, rows_bottom, left, span);
    }

    // Fills host columns host_left to host_right and rows rows_top to
    // rows_bottom of the box, ends excluded, with rgb, the pointer over it.
    void fill_host(u32 host_left, u32 rows_top, u32 host_right, u32 rows_bottom, u32 rgb) {
        if (host_left >= host_right || rows_top >= rows_bottom) {
            return;
        }
        const u64 left = u64{box_x_} + host_left;
        if (left >= fb_.width()) {
            return;
        }
        const u64 room = fb_.width() - left;
        const u64 span = host_right - host_left < room ? host_right - host_left : room;
        const u32 value = fb_.pixel_value(rgb);
        for (u64 i = 0; i < span; ++i) {
            plain_[i] = value;
        }
        store_plain_rows(rows_top, rows_bottom, left, span);
    }

    // Stores plain_, span pixels from framebuffer column left, on the host
    // rows given, with the pointer over it, and keeps it in the shadow.
    void store_plain_rows(u32 rows_top, u32 rows_bottom, u64 left, u64 span) {
        const bool shadowed = this->shadowed();
        for (u32 host_row = rows_top; host_row < rows_bottom; ++host_row) {
            const u64 y = u64{box_y_} + host_row;
            if (y >= fb_.height()) {
                break;
            }
            if (shadowed) {
                __builtin_memcpy(shadow_at(left, y), plain_, span * 4);
            }
            const u32* pixels = plain_;
            if (pointer_drawn_ && drawn_.holds_row(y)) {
                __builtin_memcpy(with_pointer_, plain_, span * 4);
                paint_into(with_pointer_, left, y, span);
                pixels = with_pointer_;
            }
            fb_.store_row(left, y, pixels, span);
        }
    }

    static i32 at_most(i32 value, u32 side) {
        const i32 maximum = static_cast<i32>(side) - 1;
        return value < maximum ? value : maximum;
    }

    // The 0xRRGGBB colour of a colour table word, a nibble times 17.
    static constexpr u32 colour(u32 rgb) {
        const u32 red = ((rgb >> 8) & 0xF) * 0x11;
        const u32 green = ((rgb >> 4) & 0xF) * 0x11;
        const u32 blue = (rgb & 0xF) * 0x11;
        return (red << 16) | (green << 8) | blue;
    }

    // The 0xRRGGBB colour combining high nibbles (ColorTable) and low nibbles
    // (LowColorBits).
    static constexpr u32 colour24(u32 hi, u32 lo) {
        const u32 red = (((hi >> 8) & 0xF) << 4) | ((lo >> 8) & 0xF);
        const u32 green = (((hi >> 4) & 0xF) << 4) | ((lo >> 4) & 0xF);
        const u32 blue = ((hi & 0xF) << 4) | (lo & 0xF);
        return (red << 16) | (green << 8) | blue;
    }

    Framebuffer fb_{};
    // The panel over the picture, of no height without one.
    Fit panel_{};
    u32 box_x_ = 0;
    u32 box_y_ = 0;
    u32 box_width_ = 0;
    u32 box_height_ = 0;
    u32 pointer_pixel_width_ = 1;
    u32 pointer_pixel_height_ = 1;
    // What the box shows: the front screen and its mode's nominal size, and
    // the screen pixel under each host column and row of the box.
    u32 applied_screen_ = 0;
    bool applied_deep_ = false;
    u32 home_width_ = 0;
    u32 home_height_ = 0;
    ModeSwitch mode_switch_ = nullptr;
    u32 row_[kMaxModeWidth]{};
    u8 pens_[kMaxModeWidth + 8]{};
    u8 pens_even_[kMaxModeWidth + 8]{};
    // Only who holds the display uses the painter.
    CopperPainter painter_{};
    // One host row of the box as the framebuffer holds it, without and with
    // the pointer.
    u32 plain_[kMaxBoxWidth]{};
    u32 with_pointer_[kMaxBoxWidth]{};
    u32 pointer_mode_width_ = kDefaultModeWidth;
    u32 pointer_mode_height_ = kDefaultModeHeight;
    u32 applied_width_ = kDefaultModeWidth;
    u32 applied_height_ = kDefaultModeHeight;
    u32 applied_ticks_x_ = kDefaultTicks;
    u32 applied_ticks_y_ = kDefaultTicks;
    u16 column_x_[kMaxBoxWidth]{};
    u16 row_y_[kMaxBoxHeight]{};
    Layout applied_layout_{};
    // The front screen's band, and the band drawn now, which is the
    // front's between draws: the watch and the pointer use it.
    BandMap front_map_{kDefaultModeWidth, kDefaultModeHeight, 0, 0, 0, column_x_};
    BandMap map_{kDefaultModeWidth, kDefaultModeHeight, 0, 0, 0, column_x_};
    // The screen column under each host column for a view of another width.
    u16 band_columns_[kMaxBoxWidth]{};
    // Set when something covered the display: the next refresh draws the
    // whole layout again.
    volatile bool layout_stale_ = false;
    // The pointer position in pixels of the applied mode.
    i32 pointer_x_ = 0;
    i32 pointer_y_ = 0;
    bool pointer_visible_ = false;
    // The box as drawn without the pointer, box_width_ pixels a row; while
    // the chip set's display is shown, the chip set's back buffer instead.
    u32* shadow_ = nullptr;
    u64 shadow_capacity_ = 0;
    // One byte per framebuffer row marking the back buffer's rows that
    // changed since the last present, with the number of rows it has room
    // for.
    u8* dirty_ = nullptr;
    u64 dirty_rows_ = 0;
    // The host pixels of the screen the pointer may cover, from the box's top
    // left corner to these, excluded.
    u32 area_right_ = 0;
    u32 area_bottom_ = 0;
    // The pointer as it is drawn: with a shadow, in the framebuffer; without
    // one, into the rows of the screen the next refresh draws.
    PointerShape shape_ = kDefaultPointerShape;
    Placement drawn_{};
    bool pointer_drawn_ = false;
    const DisplayState* state_ = nullptr;
    volatile bool covered_ = false;
    volatile bool switching_ = false;
    // The chip set's display: whether it is shown, its window and where
    // that lies, whether it was covered since it was drawn, whether the
    // front screen is to clear the whole framebuffer when it comes back,
    // whether its box is drawn in the back buffer, and whether the owner was
    // told the back buffer is missing.
    bool chipset_ = false;
    bool chipset_pointer_ = false;
    bool backs_framebuffer_ = false;
    bool chipset_stale_ = false;
    bool chipset_left_ = false;
    bool box_stale_ = false;  // the box still shows what was there before
    bool beside_due_ = false;  // so does what lies beside it
    // The place of the front screen when it lies as a View does, and the
    // background of each screen of the layout.
    NormalPlace place_{};
    u32 backgrounds_[DisplayState::kMaxShownScreens]{};
    bool chipset_backed_ = false;
    bool chipset_border_due_ = false;  // the first frame has yet to be shown
    u32 chipset_width_ = 0;
    u32 chipset_height_ = 0;
    u32 chipset_rows_per_line_ = 1;
    u32 chipset_aspect_ = 0;
    WindowFrame chipset_frame_{};
    Fit chipset_fit_{};
    u16 chipset_column_[kMaxBoxWidth]{};
    u32 chipset_row_top_[kMaxChipsetRows + 1]{};
    // None before the chip set's display first drew without a back buffer,
    // Pending until the owner takes the note, Taken after.
    enum class UnbufferedNote : u8 { None, Pending, Taken };
    UnbufferedNote unbuffered_note_ = UnbufferedNote::None;
    // The copy of the front screen's planes as drawn, what it holds, the
    // bytes of each of its rows, and the row the watch looks at next, with
    // the colours it draws in.
    u8* planes_copy_ = nullptr;
    u64 planes_copy_capacity_ = 0;
    CopiedPlanes copied_{};
    bool copy_valid_ = false;
    u32 copy_row_bytes_ = 0;
    u32 watch_row_ = 0;
    u32 watch_palette_[kMaxColours]{};
    u32 drawing_ = 0;
    u32 holds_ = 0;
    SpinLock busy_;
};

}
