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
#include "../common/libs/gfx.hpp"
#include "../common/pixel_format.hpp"
#include "../common/libs/native.hpp"
#include "../common/pointer_paint.hpp"
#include "../common/spin_lock.hpp"
#include "../common/types.hpp"
#include "framebuffer.hpp"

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

private:
    m68k::Machine& m_;
    u32 mask_;
    bool ok_ = true;
};

// Draws the front screen's bitplanes into the framebuffer. The nominal area
// of the screen's display mode fills the box, the largest 16:10 rectangle the
// framebuffer holds, centred. Each host pixel shows the screen pixel it falls
// in, so a mode that does not divide the box evenly has some pixels one host
// pixel wider than others. The rest of the framebuffer, and the part of the
// box a smaller screen does not cover, is in the border colour.
//
// The pointer lies over the screen like a sprite. With a shadow, a copy in
// memory of the box as drawn without the pointer, a move puts back the
// pixels where the pointer was from the copy and draws it where it goes:
// only those two rectangles reach video memory, which is slow to write and
// slower to read. Without a shadow large enough for the box, a move draws
// the screen under both places again from its bitmap.
//
// While a program shows the chip set's own display, its lines fill the
// framebuffer instead, and the front screen and the pointer are not drawn
// until the program gives the display back.
//
// A program may write straight into the front screen's planes, as on an
// Amiga, where the display shows whatever they hold. A copy of the planes
// as drawn lets an interrupt find such writes, a few rows at a time, and
// draw the rows they changed.
class AmigaDisplay {
public:
    constexpr AmigaDisplay() = default;

    // Memory for the shadow, count pixels, given before init. A box larger
    // than count is drawn without it.
    void set_shadow(u32* pixels, u64 count) {
        shadow_ = pixels;
        shadow_capacity_ = pixels != nullptr ? count : 0;
    }

    // Fits the box to the framebuffer and clears the framebuffer to the
    // border colour.
    void init(Framebuffer fb) {
        fb_ = fb;
        home_width_ = fb_.width();
        home_height_ = fb_.height();
        fit_amiga_box();
        applied_deep_ = false;
        applied_screen_ = 0;
        applied_width_ = kDefaultModeWidth;
        applied_height_ = kDefaultModeHeight;
        map_mode();
        clear(kBorder, true);
    }

    // A display adapter that can change mode: a deep screen then gets a
    // display of its own size, and an Amiga screen the size the display
    // started in. Without one the size never changes.
    using ModeSwitch = bool (*)(u32 width, u32 height, Framebuffer& out);
    void set_mode_switch(ModeSwitch mode_switch) { mode_switch_ = mode_switch; }

private:
    // The 16:10 box of the current framebuffer, for Amiga screens.
    void fit_amiga_box() {
        const u64 width = fb_.width();
        const u64 height = fb_.height();
        u64 box_width = width;
        u64 box_height = width * kBoxHeightUnits / kBoxWidthUnits;
        if (box_height > height) {
            box_height = height;
            box_width = height * kBoxWidthUnits / kBoxHeightUnits;
        }
        if (box_width > kMaxBoxWidth) {
            box_width = kMaxBoxWidth;
            box_height = kMaxBoxHeight;
        }
        box_width_ = static_cast<u32>(box_width);
        box_height_ = static_cast<u32>(box_height);
        box_x_ = centred(width, box_width);
        box_y_ = centred(height, box_height);
        amiga_box_ = Fit{box_x_, box_y_, box_width_, box_height_};
        pointer_pixel_width_ = at_least_one(box_width_ / kPointerPixelsAcross);
        pointer_pixel_height_ = at_least_one(box_height_ / kPointerPixelsDown);
    }

public:
    // While covered, as by the system monitor, nothing is drawn; the owner
    // refreshes the front screen after uncovering it. An interrupt may cover
    // the display, which then stops at the row it is on.
    void set_covered(bool covered) {
        covered_ = covered;
        // What covered the chip set's display is drawn over in full.
        chipset_stale_ = chipset_stale_ || (!covered && chipset_);
    }

    // A refresh is under way, or the adapter is changing mode: what an
    // interrupt must not draw over or take the framebuffer in.
    bool drawing() const { return __atomic_load_n(&drawing_, __ATOMIC_ACQUIRE) != 0; }
    bool switching_mode() const { return switching_; }

    const Framebuffer& framebuffer() const { return fb_; }

    DisplaySink sink() { return DisplaySink{&AmigaDisplay::refresh, this}; }
    PlaneHold plane_hold() { return PlaneHold{&AmigaDisplay::hold_planes, this}; }

    // Draws the pointer in the shape state publishes, without it the arrow,
    // and fits the mode state publishes for the front screen to the box.
    void follow_pointer_shape(const DisplayState& state) { state_ = &state; }

    // Draws the pixels of dirty, clipped to the part of the screen inside its
    // mode's nominal area. A change of screen or mode first clears the box to
    // the border colour, so the caller redraws the whole screen then. Screen 0
    // clears the framebuffer to the border colour, and a screen larger than
    // 4096 pixels on a side is ignored.
    static void refresh(void* ctx, m68k::Machine& m, u32 screen, const Rect& dirty) {
        AmigaDisplay& display = *static_cast<AmigaDisplay*>(ctx);
        if (display.covered_) {
            return;
        }
        const Drawing drawing(display);
        display.draw_screen(m, screen, dirty);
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

    // A pointer position in pixels of the applied mode.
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
        const PointerAt at = where();
        pointer_x_ = at.x;
        pointer_y_ = at.y;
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
        const bool idle = !covered_ && !chipset_ && shadowed() && applied_screen_ != 0;
        if (idle) {
            const PointerAt at = where();
            pointer_x_ = at.x;
            pointer_y_ = at.y;
            const Placement next = place(at.x, at.y);
            if (pointer_visible_ && (!pointer_drawn_ || next != drawn_)) {
                put_pointer(next);
            }
        }
        Framebuffer::flush();
        busy_.unlock();
        return idle;
    }

    // For an interrupt: shows the chip set's display, a window of width
    // columns by height rows scaled to fit the framebuffer as a picture
    // aspect_width square pixels wide, as move_pointer_if_idle draws, only
    // when nobody draws, the display is not covered and the adapter keeps
    // its mode. draw(put, whole) puts rows of width 0xRRGGBB pixels through
    // put(row, pixels), which returns the host pixels it stored; whole says
    // the framebuffer was cleared, so every row is to be put. False when it
    // drew nothing, as for a window wider than kMaxModeWidth or higher than
    // kMaxChipsetRows.
    template <typename Draw>
    bool draw_chipset_if_idle(u32 width, u32 height, u32 aspect_width, Draw draw) {
        if (!busy_.try_lock(kHolder)) {
            return false;
        }
        const bool idle = !covered_ && !switching_ && width > 0 && width <= kMaxModeWidth &&
                          height > 0 && height <= kMaxChipsetRows && aspect_width > 0;
        if (idle) {
            const bool whole = !chipset_ || chipset_stale_ || width != chipset_width_ ||
                               height != chipset_height_ || aspect_width != chipset_aspect_;
            if (whole) {
                enter_chipset(width, height, aspect_width);
            }
            draw([this](u32 row, const u32* pixels) { return put_chipset_row(row, pixels); },
                 whole);
        }
        Framebuffer::flush();
        busy_.unlock();
        return idle;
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

    // Memory for the copy of the front screen's planes, count bytes, given
    // before init. Planes larger than count are not watched.
    void set_plane_copy(u8* bytes, u64 count) {
        planes_copy_ = bytes;
        planes_copy_capacity_ = bytes != nullptr ? count : 0;
    }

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
    static constexpr u32 kMaxBoxHeight = kMaxBoxWidth * kBoxHeightUnits / kBoxWidthUnits;
    // The widest nominal mode size, which the row buffer holds: the widest
    // HOMBRE mode, and a native one of a monitor up to 4096 pixels across.
    static constexpr u32 kMaxModeWidth = 4096;
    static constexpr u32 kDefaultModeWidth = 640;
    static constexpr u32 kDefaultModeHeight = 400;
    // The pointer pixel is a High Res Laced pixel of the box.
    static constexpr u32 kPointerPixelsAcross = 640;
    static constexpr u32 kPointerPixelsDown = 400;
    static constexpr u32 kMaxSide = 4096;
    static constexpr u32 kMaxPlanes = 8;
    static constexpr u32 kMaxColours = 1u << kMaxPlanes;
    static constexpr u32 kBorder = 0xAAAAAA;
    static constexpr u32 kBars = 0x000000;
    static constexpr u32 kChipsetBorder = 0x000000;
    // Above the lines of any video standard.
    static constexpr u32 kMaxChipsetRows = 512;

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

    bool planes_held() const { return __atomic_load_n(&holds_, __ATOMIC_SEQ_CST) != 0; }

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
        if (screen == applied_screen_ && shadowed()) {
            sync_pointer();
            return;
        }
        draw_screen(m, screen, pointer_dirty(old_x, old_y, pointer_x_, pointer_y_));
    }

    void draw_screen(m68k::Machine& m, u32 screen, const Rect& dirty) {
        if (covered_ || chipset_) {
            return;
        }
        if (screen == 0) {
            clear(kBorder, true);
            applied_screen_ = 0;
            area_right_ = box_x_;
            area_bottom_ = box_y_;
            return;
        }
        native::Bus b(m);
        FrontScreen front{};
        u32 palette[kMaxColours]{};
        if (!read_screen(b, screen, front) || !read_palette(b, screen, palette)) {
            return;
        }
        adopt_front(screen);
        // TODO: scroll a screen larger than its mode's nominal area (autoscroll).
        const u32 shown_width = front.width < applied_width_ ? front.width : applied_width_;
        const u32 shown_height = front.height < applied_height_ ? front.height : applied_height_;
        cover_area(shown_width, shown_height);
        if (applied_deep_) {
            refresh_deep(b, front.bitmap, front.bytes_per_row, palette, shown_width,
                         shown_height, dirty);
        } else {
            const bool copied = prepare_copy(b, front, shown_width, shown_height);
            refresh_planes(b, front.planes, front.used, front.bytes_per_row, palette, shown_width,
                           shown_height, dirty, copied);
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
    static bool read_screen(Reader& b, u32 screen, FrontScreen& out) {
        out.screen = screen;
        out.width = b.r16(screen + ndk::sc_Width);
        out.height = b.r16(screen + ndk::sc_Height);
        if (!b.ok() || out.width > kMaxSide || out.height > kMaxSide) {
            return false;
        }
        out.bitmap = screen + ndk::sc_BitMap;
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

    // Makes the copy hold the shown part of front's planes: true when it
    // does, false when they do not fit it. A copy made anew is not what was
    // drawn: it starts as the complement of the planes, so that the watch
    // draws every row once more unless a refresh draws it first.
    template <typename Reader>
    bool prepare_copy(Reader& b, const FrontScreen& front, u32 shown_width, u32 shown_height) {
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
                const u8* from = b.bytes_at(front.planes[plane] + y * front.bytes_per_row,
                                            row_bytes);
                if (from == nullptr) {
                    return false;
                }
                u8* to = copy_row(plane, y);
                for (u32 i = 0; i < row_bytes; ++i) {
                    to[i] = static_cast<u8>(~from[i]);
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
        FrontScreen front{};
        if (!read_screen(b, screen, front)) {
            return;
        }
        const u32 shown_width = front.width < applied_width_ ? front.width : applied_width_;
        const u32 shown_height = front.height < applied_height_ ? front.height : applied_height_;
        if (!prepare_copy(b, front, shown_width, shown_height)) {
            return;
        }
        bool palette_read = false;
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
                rows[plane] = b.bytes_at(front.planes[plane] + y * front.bytes_per_row,
                                         copy_row_bytes_);
                if (rows[plane] == nullptr) {
                    return;
                }
                differs = differs ||
                          __builtin_memcmp(rows[plane], copy_row(plane, y), copy_row_bytes_) != 0;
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
            const u8* kept[kMaxPlanes]{};
            for (u32 plane = 0; plane < front.used; ++plane) {
                __builtin_memcpy(copy_row(plane, y), rows[plane], copy_row_bytes_);
                kept[plane] = copy_row(plane, y);
            }
            chunky_row(row_, kept, front.used, watch_palette_, 0, shown_width);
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
    void refresh_planes(native::Bus& b, const u32* planes, u32 used, u32 bytes_per_row,
                        const u32* palette, u32 shown_width, u32 shown_height, const Rect& dirty,
                        bool copied) {
        const i32 last_x = at_most(dirty.x1, shown_width);
        const i32 last_y = at_most(dirty.y1, shown_height);
        const i32 first_x = dirty.x0 > 0 ? dirty.x0 : 0;
        const i32 first_y = dirty.y0 > 0 ? dirty.y0 : 0;
        if (first_x > last_x || first_y > last_y) {
            return;
        }
        const u32 host_left = host_column(first_x);
        const u32 host_right = host_column(last_x + 1);
        const u32 host_top = host_row(first_y);
        const u32 host_bottom = host_row(last_y + 1);
        if (host_left == host_right || host_top == host_bottom) {
            return;
        }
        const u32 count = static_cast<u32>(last_x - first_x + 1);
        const u32 first_bx = static_cast<u32>(first_x) >> 3;
        const u32 last_bx = (static_cast<u32>(first_x) + count - 1) >> 3;
        const u32 bx_count = last_bx - first_bx + 1;
        const u8 first_edge = static_cast<u8>(0xFFu >> (static_cast<u32>(first_x) & 7));
        const u8 last_edge = static_cast<u8>(0xFF00u >> ((static_cast<u32>(last_x) & 7) + 1));
        for (i32 y = first_y; y <= last_y && !covered_; ++y) {
            const u32 rows_top = host_row(y);
            const u32 rows_bottom = host_row(y + 1);
            if (rows_top == rows_bottom) {
                continue;
            }
            const u32 row_offset = static_cast<u32>(y) * bytes_per_row;
            const u8* plane_ptrs[kMaxPlanes]{};
            for (u32 plane = 0; plane < used; ++plane) {
                plane_ptrs[plane] = b.bytes_at(planes[plane] + row_offset + first_bx, bx_count);
            }
            if (!b.ok()) {
                return;
            }
            for (u32 plane = 0; copied && plane < used; ++plane) {
                u8* kept = copy_row(plane, static_cast<u32>(y)) + first_bx;
                keep_drawn_bits(kept, plane_ptrs[plane], bx_count, first_edge, last_edge);
                plane_ptrs[plane] = kept;
            }
            chunky_row(row_, plane_ptrs, used, palette, static_cast<u32>(first_x), count);
            put_host_rows(rows_top, rows_bottom, host_left, host_right);
        }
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
    // shown_width by shown_height from the box's top left corner.
    void cover_area(u32 shown_width, u32 shown_height) {
        const u64 right = u64{box_x_} + host_column(static_cast<i32>(shown_width));
        const u64 bottom = u64{box_y_} + host_row(static_cast<i32>(shown_height));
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

    // Where the pointer at x, y of the applied mode lies.
    Placement place(i32 x, i32 y) const {
        const i64 left = box_x_ + host_offset(x, box_width_, applied_width_) -
                         static_cast<i64>(shape_.hot_x) * pointer_pixel_width_;
        const i64 top = box_y_ + host_offset(y, box_height_, applied_height_) -
                        static_cast<i64>(shape_.hot_y) * pointer_pixel_height_;
        const i64 right = left + i64{shape_.width < kMaxPointerWidth ? shape_.width
                                                                     : kMaxPointerWidth} *
                                     pointer_pixel_width_;
        const i64 bottom = top + i64{shape_.height < kMaxPointerHeight ? shape_.height
                                                                       : kMaxPointerHeight} *
                                     pointer_pixel_height_;
        const i64 x0 = left > box_x_ ? left : box_x_;
        const i64 y0 = top > box_y_ ? top : box_y_;
        const i64 x1 = right < area_right_ ? right : area_right_;
        const i64 y1 = bottom < area_bottom_ ? bottom : area_bottom_;
        if (x0 >= x1 || y0 >= y1) {
            return Placement{left, top, 0, 0, 0, 0};
        }
        return Placement{left, top, static_cast<u32>(x0), static_cast<u32>(y0),
                         static_cast<u32>(x1), static_cast<u32>(y1)};
    }

    // With a shadow, shows the pointer as the state wants it: at its place
    // in its shape, or not at all.
    void sync_pointer() {
        if (!shadowed() || covered_ || chipset_) {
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

    // Makes the box show screen in the mode of the state. A change of either
    // clears the box to the border colour, and the pointer keeps its place on
    // the monitor, not its screen pixel.
    void adopt_front(u32 screen) {
        const u32 width = mode_width();
        const u32 height = mode_height();
        const bool deep = state_ != nullptr && state_->mode_deep;
        if (screen == applied_screen_ && width == applied_width_ && height == applied_height_ &&
            deep == applied_deep_) {
            return;
        }
        pointer_x_ = static_cast<i32>(static_cast<i64>(pointer_x_) * width / applied_width_);
        pointer_y_ = static_cast<i32>(static_cast<i64>(pointer_y_) * height / applied_height_);
        applied_screen_ = screen;
        applied_width_ = width;
        applied_height_ = height;
        copy_valid_ = false;
        // With an adapter that changes mode, the display takes a deep
        // screen's own size, and the size it started in for an Amiga one.
        bool kind_changed = deep != applied_deep_;
        if (mode_switch_ != nullptr) {
            // The adapter's framebuffer may be the same memory mapped
            // otherwise: what goes to the old one goes first.
            Framebuffer::flush();
            switching_ = true;
            const u32 want_width = deep ? width : home_width_;
            const u32 want_height = deep ? height : home_height_;
            Framebuffer next;
            bool switched = (want_width != fb_.width() || want_height != fb_.height()) &&
                            mode_switch_(want_width, want_height, next);
            // A size the adapter cannot show falls back to the starting size,
            // and the screen is scaled into that.
            if (!switched && deep && (want_width != fb_.width() || want_height != fb_.height()) &&
                (fb_.width() != home_width_ || fb_.height() != home_height_)) {
                switched = mode_switch_(home_width_, home_height_, next);
            }
            if (switched) {
                fb_ = next;
                fit_amiga_box();
                kind_changed = true;
            }
            switching_ = false;
        }
        // A deep screen's pixels are square: it fills as much of the
        // framebuffer as its shape allows, with black beside it. An Amiga
        // screen fills the 16:10 box, with the border colour beside it.
        applied_deep_ = deep;
        const Fit box = deep ? fit_square(static_cast<u32>(fb_.width()),
                                          static_cast<u32>(fb_.height()), width, height)
                             : amiga_box_;
        box_x_ = box.x;
        box_y_ = box.y;
        box_width_ = box.width < kMaxBoxWidth ? box.width : kMaxBoxWidth;
        box_height_ = box.height < kMaxBoxHeight ? box.height : kMaxBoxHeight;
        if (deep) {
            pointer_pixel_width_ = at_least_one(box_width_ / width);
            pointer_pixel_height_ = at_least_one(box_height_ / height);
        } else {
            pointer_pixel_width_ = at_least_one(box_width_ / kPointerPixelsAcross);
            pointer_pixel_height_ = at_least_one(box_height_ / kPointerPixelsDown);
        }
        map_mode();
        // The chip set's display may have drawn outside the box.
        clear(deep ? kBars : kBorder, deep || kind_changed || chipset_left_);
        chipset_left_ = false;
    }

    // Clears the framebuffer for the chip set's display, fits its window and
    // looks up the window's column under every host column and the first
    // host row of every row, so that drawing a row divides nothing.
    void enter_chipset(u32 width, u32 height, u32 aspect_width) {
        chipset_ = true;
        chipset_stale_ = false;
        chipset_width_ = width;
        chipset_height_ = height;
        chipset_aspect_ = aspect_width;
        const Fit fit = fit_square(static_cast<u32>(fb_.width()), static_cast<u32>(fb_.height()),
                                   aspect_width, height);
        chipset_fit_ = Fit{fit.x, fit.y, fit.width < kMaxBoxWidth ? fit.width : kMaxBoxWidth,
                           fit.height};
        for (u32 column = 0; column < chipset_fit_.width; ++column) {
            chipset_column_[column] = static_cast<u16>(u64{column} * width / chipset_fit_.width);
        }
        for (u32 row = 0; row <= height; ++row) {
            chipset_row_top_[row] = static_cast<u32>(fit.y + u64{row} * fit.height / height);
        }
        pointer_drawn_ = false;
        fb_.fill(kChipsetBorder);
    }

    // Row row of the chip set's window, its pixels in 0xRRGGBB, on the host
    // rows it covers. Returns the host pixels stored. Each pixel is put in
    // the framebuffer's order once, in row_, however many host columns show
    // it.
    u64 put_chipset_row(u32 row, const u32* pixels) {
        if (row >= chipset_height_) {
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
            fb_.store_row_wide(chipset_fit_.x, y, plain_, width);
            stored += width;
        }
        return stored;
    }

    // The dirty part of a deep screen, a row at a time: its pixels from the
    // bitmap's pixel memory, through the palette on LUT8.
    void refresh_deep(native::Bus& b, u32 bitmap, u32 bytes_per_row, const u32* palette,
                      u32 shown_width, u32 shown_height, const Rect& dirty) {
        const PixFmt fmt = state_->mode_fmt;
        const u32 step = bytes_per_pixel(fmt);
        const u32 pixels = b.r32(bitmap + ndk::bm_Planes);
        const i32 last_x = at_most(dirty.x1, shown_width);
        const i32 last_y = at_most(dirty.y1, shown_height);
        const i32 first_x = dirty.x0 > 0 ? dirty.x0 : 0;
        const i32 first_y = dirty.y0 > 0 ? dirty.y0 : 0;
        if (!b.ok() || first_x > last_x || first_y > last_y ||
            u64{shown_width} * step > bytes_per_row) {
            return;
        }
        const u32 host_left = host_column(first_x);
        const u32 host_right = host_column(last_x + 1);
        const u32 host_top = host_row(first_y);
        const u32 host_bottom = host_row(last_y + 1);
        if (host_left == host_right || host_top == host_bottom) {
            return;
        }
        const u32 count = static_cast<u32>(last_x - first_x + 1);
        for (i32 y = first_y; y <= last_y && !covered_; ++y) {
            const u32 rows_top = host_row(y);
            const u32 rows_bottom = host_row(y + 1);
            if (rows_top == rows_bottom) {
                continue;
            }
            const u8* src = b.bytes_at(pixels + static_cast<u32>(y) * bytes_per_row +
                                           static_cast<u32>(first_x) * step,
                                       count * step);
            if (src == nullptr) {
                return;
            }
            row_to_framebuffer(fmt, src, count, palette, true, row_ + first_x);
            put_host_rows(rows_top, rows_bottom, host_left, host_right);
        }
    }

    // Looks up, for every host column and row of the box, the screen pixel it
    // shows in the applied mode.
    void map_mode() {
        for (u32 column = 0; column < box_width_; ++column) {
            column_x_[column] = static_cast<u16>(column * applied_width_ / box_width_);
        }
        for (u32 row = 0; row < box_height_; ++row) {
            row_y_[row] = static_cast<u16>(row * applied_height_ / box_height_);
        }
    }

    // The first host column of the box that shows screen column x, or the
    // column after the last when x is the screen width. A column no host
    // column shows has the same value as the next, so that its range is empty.
    u32 host_column(i32 x) const {
        return (static_cast<u32>(x) * box_width_ + applied_width_ - 1) / applied_width_;
    }

    u32 host_row(i32 y) const {
        return (static_cast<u32>(y) * box_height_ + applied_height_ - 1) / applied_height_;
    }

    // The position of a screen pixel as host pixels from the top left of the box.
    static i64 host_offset(i32 screen_pixel, u32 box_side, u32 mode_side) {
        return static_cast<i64>(screen_pixel) * box_side / mode_side;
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

    // Converts count pixels of one screen row, starting at x, into row[x...],
    // from the bytes of each plane that hold them.
    static void chunky_row(u32* row, const u8* const* plane_ptrs, u32 used, const u32* palette,
                           u32 x, u32 count) {
        u32 remaining = count;
        for (u32 bi = 0; remaining > 0; ++bi) {
            u64 packed = 0;
            for (u32 plane = 0; plane < used; ++plane) {
                packed |= kBitSpread.entries[plane_ptrs[plane][bi]] << plane;
            }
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
        const i64 left_a = host_offset(x0, box_width_, applied_width_);
        const i64 left_b = host_offset(x1, box_width_, applied_width_);
        const i64 top_a = host_offset(y0, box_height_, applied_height_);
        const i64 top_b = host_offset(y1, box_height_, applied_height_);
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
            plain_[i] = fb_.pixel_value(row_[column_x_[host_left + i]]);
        }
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

    // The offset of a box that fits wholly in the framebuffer, 0 when it
    // does not.
    static u32 centred(u64 framebuffer_side, u64 screen_side) {
        return screen_side < framebuffer_side
                   ? static_cast<u32>((framebuffer_side - screen_side) / 2)
                   : 0;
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
    Fit amiga_box_{};
    u32 row_[kMaxModeWidth]{};
    // One host row of the box as the framebuffer holds it, without and with
    // the pointer.
    u32 plain_[kMaxBoxWidth]{};
    u32 with_pointer_[kMaxBoxWidth]{};
    u32 applied_width_ = kDefaultModeWidth;
    u32 applied_height_ = kDefaultModeHeight;
    u16 column_x_[kMaxBoxWidth]{};
    u16 row_y_[kMaxBoxHeight]{};
    // The pointer position in pixels of the applied mode.
    i32 pointer_x_ = 0;
    i32 pointer_y_ = 0;
    bool pointer_visible_ = false;
    // The box as drawn without the pointer, box_width_ pixels a row.
    u32* shadow_ = nullptr;
    u64 shadow_capacity_ = 0;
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
    // that lies, whether it was covered since it was drawn, and whether the
    // front screen is to clear the whole framebuffer when it comes back.
    bool chipset_ = false;
    bool chipset_stale_ = false;
    bool chipset_left_ = false;
    u32 chipset_width_ = 0;
    u32 chipset_height_ = 0;
    u32 chipset_aspect_ = 0;
    Fit chipset_fit_{};
    u16 chipset_column_[kMaxBoxWidth]{};
    u32 chipset_row_top_[kMaxChipsetRows + 1]{};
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
