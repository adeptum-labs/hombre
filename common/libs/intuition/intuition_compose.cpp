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

#include "intuition_internal.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

// Holds the display's reading of the planes for as long as it lives.
class HeldPlanes {
public:
    explicit HeldPlanes(PlaneHold hold) : hold_(hold) { set(true); }
    ~HeldPlanes() { set(false); }
    HeldPlanes(const HeldPlanes&) = delete;
    HeldPlanes& operator=(const HeldPlanes&) = delete;

private:
    void set(bool on) {
        if (hold_.hold != nullptr) {
            hold_.hold(hold_.ctx, on);
        }
    }
    PlaneHold hold_;
};

// An Elementary window narrower than its two top corners keeps them square,
// as the painter draws it.
bool has_rounded_corners(u32 screen_depth, u32 window_flags, i32 width) {
    const chrome::Skin skin = chrome::skin_for_depth(screen_depth);
    return chrome::has_rounded_corners(skin) &&
           (window_flags & (ndk::WFLG_BORDERLESS | ndk::WFLG_BACKDROP)) == 0 &&
           (skin != chrome::Skin::Elementary || width >= 11);
}

}

void Intuition::compose(u32 screen, Rect r) {
    const raster::AccelGuard accel;
    if (screen == 0 || machine_ == nullptr) {
        return;
    }
    ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr || srec->width == 0 || srec->height == 0) {
        return;
    }
    const i32 sw = static_cast<i32>(srec->width);
    const i32 sh = static_cast<i32>(srec->height);
    if (r.x0 < 0) {
        r.x0 = 0;
    }
    if (r.y0 < 0) {
        r.y0 = 0;
    }
    if (r.x1 >= sw) {
        r.x1 = sw - 1;
    }
    if (r.y1 >= sh) {
        r.y1 = sh - 1;
    }
    if (r.x1 < r.x0 || r.y1 < r.y0) {
        return;
    }
    if (batching()) {
        srec->pending = unite_rect(srec->pending, r);
        return;
    }
    // A task that holds the screen's bitmap locked keeps it as it is; what
    // changed is composed once it lets go.
    if (graphics_->bitmap_held_elsewhere(srec->shown)) {
        srec->held = unite_rect(srec->held, r);
        arm_release_wake();
        return;
    }
    r = unite_rect(r, srec->held);
    srec->held = Rect{0, 0, -1, -1};
    // A palette that moved is seen once, at every depth: shade tables or
    // not, the screen takes the display's count before the change runs.
    if (palette_moved(*srec)) {
        ask_change(Change{Change::Kind::PaletteMoved, screen});
        if (chrome::style_for_depth(srec->depth) == chrome::Style::Modern) {
            rebuild_shade_tables(*srec);
        }
    }
    Bus b(*machine_);
    raster::Bitmap dst{};
    raster::Bitmap backdrop{};
    if (!raster::load_bitmap(b, srec->shown, dst) ||
        !raster::load_bitmap(b, srec->backdrop_bitmap, backdrop)) {
        return;
    }
    // A bitmap a buffer swap installed holds what the program drew: that
    // is the backdrop now, and the copy of what compose left is stale.
    if (srec->retake) {
        srec->retake = false;
        raster::copy_rect(b, dst, 0, 0, backdrop, 0, 0, sw, sh);
        srec->composed.clear();
    }
    // A planar screen's planes are built up in place, erased first: the
    // display must not show them until the rectangle is whole and reported.
    // It reads those of the front screen, and with the screens' copper list
    // of the ones behind it too.
    const bool read = display_ != nullptr && !srec->surface.deep &&
                      (display_->front_screen == screen || screens_copper_shown_);
    const HeldPlanes held(read ? display_->plane_hold : PlaneHold{nullptr, nullptr});
    adopt_screen_writes(b, *srec, dst, r);
    raster::copy_rect(b, backdrop, r.x0, r.y0, dst, r.x0, r.y0, r.x1 - r.x0 + 1, r.y1 - r.y0 + 1);

    std::vector<const WindowRecord*> order;
    order.reserve(window_records_.size());
    u32 win = srec->first_window;
    while (win != 0 && order.size() <= window_records_.size()) {
        const WindowRecord* wrec = find_window_record(win);
        if (wrec == nullptr) {
            break;
        }
        order.push_back(wrec);
        win = wrec->next_window;
    }
    // A title bar shown in front of the backdrop windows goes over them and
    // behind every other window: backdrop windows are the backmost.
    const Rect bar = srec->show_title && !srec->quiet
                         ? intersect_rect(Rect{0, 0, sw - 1, srec->metrics.bar_height() - 1}, r)
                         : Rect{0, 0, -1, -1};
    bool backdrops_drawn = false;
    const auto bar_over_backdrops = [&]() {
        if (backdrops_drawn && !empty_rect(bar)) {
            raster::copy_rect(b, backdrop, bar.x0, bar.y0, dst, bar.x0, bar.y0,
                              bar.x1 - bar.x0 + 1, bar.y1 - bar.y0 + 1);
        }
        backdrops_drawn = false;
    };
    for (auto from_back = order.rbegin(); from_back != order.rend(); ++from_back) {
        const WindowRecord* wrec = *from_back;
        const bool backdrop_window = (wrec->flags & ndk::WFLG_BACKDROP) != 0;
        if (!backdrop_window) {
            bar_over_backdrops();
        }
        if (has_shadow(srec->depth, wrec->flags) && wrec->width > 0 && wrec->height > 0) {
            const i32 wleft = wrec->left;
            const i32 wtop = wrec->top;
            const i32 wright = wleft + wrec->width - 1;
            const i32 wbottom = wtop + wrec->height - 1;
            struct ShadowBand {
                Rect rect;
                const u8* table;
                u32 percent;
            };
            const ShadowBand bands[4] = {
                {Rect{wright + 1, wtop + 4, wright + 2, wbottom}, srec->strong_shade, 70},
                {Rect{wright + 3, wtop + 4, wright + 4, wbottom + 2}, srec->light_shade, 85},
                {Rect{wleft + 4, wbottom + 1, wright + 2, wbottom + 2}, srec->strong_shade, 70},
                {Rect{wleft + 4, wbottom + 3, wright + 4, wbottom + 4}, srec->light_shade, 85},
            };
            for (const ShadowBand& band : bands) {
                const Rect clipped = intersect_rect(band.rect, r);
                if (clipped.x0 <= clipped.x1 && clipped.y0 <= clipped.y1) {
                    raster::shade_rect(b, dst, clipped, band.table, band.percent);
                }
            }
        }
        const i32 wx0 = r.x0 > wrec->left ? r.x0 : wrec->left;
        const i32 wy0 = r.y0 > wrec->top ? r.y0 : wrec->top;
        const i32 wx1 =
            r.x1 < wrec->left + wrec->width - 1 ? r.x1 : wrec->left + wrec->width - 1;
        const i32 wy1 =
            r.y1 < wrec->top + wrec->height - 1 ? r.y1 : wrec->top + wrec->height - 1;
        if (wx0 <= wx1 && wy0 <= wy1) {
            raster::Bitmap wbm{};
            if (raster::load_bitmap(b, wrec->bitmap, wbm)) {
                if (has_rounded_corners(srec->depth, wrec->flags, wrec->width)) {
                    const chrome::Skin skin = chrome::skin_for_depth(srec->depth);
                    raster::copy_rect_skip(b, wbm, wx0 - wrec->left, wy0 - wrec->top, dst, wx0,
                                           wy0, wx1 - wx0 + 1, wy1 - wy0 + 1, wrec->width,
                                           chrome::corner_insets(skin),
                                           chrome::corner_inset_rows(skin));
                } else {
                    raster::copy_rect(b, wbm, wx0 - wrec->left, wy0 - wrec->top, dst, wx0, wy0,
                                      wx1 - wx0 + 1, wy1 - wy0 + 1);
                }
            }
        }
        backdrops_drawn = backdrops_drawn || backdrop_window;
    }
    bar_over_backdrops();
    if (b.ok() && drag_box_.screen == screen) {
        draw_drag_box(b, dst, *srec, r);
    }
    if (b.ok() && icon_drag_.screen == screen) {
        raster::RastPortView view{};
        view.bitmap = dst;
        view.clip = raster::Clip{r.x0, r.y0, r.x1, r.y1};
        view.ok = true;
        for (usize i = 0; i < icon_drag_.icons.size() && b.ok(); ++i) {
            if (!empty_rect(intersect_rect(icon_drag_.rects[i], r))) {
                const DragIcon& icon = icon_drag_.icons[i];
                draw_image_view(b, view, icon.image, icon.x, icon.y, Complement::None, false);
            }
        }
    }
    if (b.ok() && menu_.active && menu_.screen == screen) {
        draw_menu_overlay(b, dst, r);
    }
    // The display and the kept copy read the pixels the accelerator drew.
    raster::cpu_access(dst);
    if (b.ok()) {
        keep_composed(b, *srec, dst, r);
    }
    if (b.ok() && display_ != nullptr && display_shows(*display_, screen) &&
        display_->sink.refresh != nullptr) {
        display_->sink.refresh(display_->sink.ctx, *machine_, screen, r);
    }
}

namespace {

// Whether the planar bitmap has planes compose can compare, and fits a
// copy whose size a u32 holds.
bool comparable_planes(const raster::Bitmap& bm) {
    if (bm.deep || bm.depth == 0 || bm.depth > 8 || bm.bytes_per_row == 0 || bm.rows == 0) {
        return false;
    }
    if (static_cast<u64>(bm.bytes_per_row) * bm.rows * bm.depth > 0xFFFFFFFFull) {
        return false;
    }
    for (u32 p = 0; p < bm.depth; ++p) {
        if (bm.planes[p] == 0 || bm.planes[p] == 0xFFFFFFFFu) {
            return false;
        }
    }
    return true;
}

u32 plane_bytes(const raster::Bitmap& bm) {
    return bm.bytes_per_row * bm.rows;
}

// Whether the copy kept is of this bitmap as it is now: the same planes,
// rows, row length and depth.
bool kept_matches(const raster::Bitmap& bm, const u32* planes, u32 bytes_per_row, u32 rows,
                  u32 depth) {
    if (bm.bytes_per_row != bytes_per_row || bm.rows != rows || bm.depth != depth) {
        return false;
    }
    for (u32 p = 0; p < 8; ++p) {
        if ((p < bm.depth ? bm.planes[p] : 0) != planes[p]) {
            return false;
        }
    }
    return true;
}

// r inside the bitmap's pixels; empty when none of it is.
Rect clip_to_planes(const Rect& r, const raster::Bitmap& bm) {
    Rect c = r;
    const i64 right = static_cast<i64>(bm.bytes_per_row) * 8 - 1;
    const i64 bottom = static_cast<i64>(bm.rows) - 1;
    if (c.x0 < 0) {
        c.x0 = 0;
    }
    if (c.y0 < 0) {
        c.y0 = 0;
    }
    if (c.x1 > right) {
        c.x1 = static_cast<i32>(right);
    }
    if (c.y1 > bottom) {
        c.y1 = static_cast<i32>(bottom);
    }
    return c;
}

u8 load_byte(const u8* at) {
    return __atomic_load_n(at, __ATOMIC_RELAXED);
}

// The bits of byte column col of a row that lie in x0 to x1.
u8 column_mask(u32 col, i32 x0, i32 x1) {
    u8 mask = 0xFF;
    if (static_cast<i32>(col * 8) < x0) {
        mask &= static_cast<u8>(0xFFu >> (x0 - static_cast<i32>(col * 8)));
    }
    if (static_cast<i32>(col * 8 + 7) > x1) {
        mask &= static_cast<u8>(0xFFu << (static_cast<i32>(col * 8 + 7) - x1));
    }
    return mask;
}

}

bool Intuition::keeps_planes_of(const ScreenRecord& srec, const raster::Bitmap& dst) {
    return !srec.composed_deep && comparable_planes(dst) &&
           srec.composed.size() == plane_bytes(dst) * dst.depth &&
           kept_matches(dst, srec.composed_planes, srec.composed_bytes_per_row,
                        srec.composed_rows, srec.composed_depth);
}

void Intuition::take_composed(Bus& b, ScreenRecord& srec, const raster::Bitmap& dst, u32 row,
                              u32 col, u8 bits) {
    const u32 bytes = plane_bytes(dst);
    for (u32 p = 0; p < dst.depth; ++p) {
        u8& kept = srec.composed[p * bytes + row + col];
        const u8 now = load_byte(b.bytes_at(dst.planes[p] + row + col, 1));
        kept = static_cast<u8>((kept & ~bits) | (now & bits));
    }
}

void Intuition::keep_composed(Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                              const Rect& r) {
    if (dst.deep) {
        keep_composed_pixels(b, srec, dst, r);
        return;
    }
    if (!comparable_planes(dst)) {
        srec.composed.clear();
        return;
    }
    const u32 bytes = plane_bytes(dst);
    const bool fresh =
        srec.composed_deep || srec.composed.size() != bytes * dst.depth ||
        !kept_matches(dst, srec.composed_planes, srec.composed_bytes_per_row,
                      srec.composed_rows, srec.composed_depth);
    Rect keep = clip_to_planes(r, dst);
    if (fresh) {
        // A new bitmap, or one changed, is taken whole, as it is now.
        if (!srec.composed.resize(bytes * dst.depth, 0)) {
            srec.composed.clear();
            return;
        }
        for (u32 p = 0; p < 8; ++p) {
            srec.composed_planes[p] = p < dst.depth ? dst.planes[p] : 0;
        }
        srec.composed_bytes_per_row = dst.bytes_per_row;
        srec.composed_rows = dst.rows;
        srec.composed_depth = dst.depth;
        srec.composed_deep = false;
        keep = Rect{0, 0, static_cast<i32>(dst.bytes_per_row * 8) - 1,
                    static_cast<i32>(dst.rows) - 1};
    }
    if (keep.x1 < keep.x0 || keep.y1 < keep.y0) {
        return;
    }
    const u32 col0 = static_cast<u32>(keep.x0) / 8;
    const u32 col1 = static_cast<u32>(keep.x1) / 8;
    for (u32 p = 0; p < dst.depth; ++p) {
        for (i32 y = keep.y0; y <= keep.y1; ++y) {
            const u32 row = static_cast<u32>(y) * dst.bytes_per_row;
            const u8* src = b.bytes_at(dst.planes[p] + row + col0, col1 - col0 + 1);
            if (src == nullptr) {
                return;
            }
            u8* kept = &srec.composed[p * bytes + row];
            for (u32 col = col0; col <= col1; ++col) {
                const u8 mask = column_mask(col, keep.x0, keep.x1);
                kept[col] = static_cast<u8>((kept[col] & ~mask) | (load_byte(src + col - col0) & mask));
            }
        }
    }
}

void Intuition::adopt_screen_writes(Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                                    const Rect& area) {
    if (dst.deep) {
        adopt_pixel_writes(b, srec, dst, area);
        return;
    }
    if (!keeps_planes_of(srec, dst)) {
        return;
    }
    const Rect r = clip_to_planes(area, dst);
    if (r.x1 < r.x0 || r.y1 < r.y0) {
        return;
    }
    struct Owner {
        Rect box;
        raster::Bitmap bitmap;
    };
    std::vector<Owner> owners;
    bool listed = false;
    const u32 bytes = plane_bytes(dst);
    const u32 col0 = static_cast<u32>(r.x0) / 8;
    const u32 col1 = static_cast<u32>(r.x1) / 8;
    raster::Bitmap backdrop{};
    for (i32 y = r.y0; y <= r.y1; ++y) {
        const u32 row = static_cast<u32>(y) * dst.bytes_per_row;
        for (u32 col = col0; col <= col1; ++col) {
            u8 changed = 0;
            for (u32 p = 0; p < dst.depth; ++p) {
                const u8* at = b.bytes_at(dst.planes[p] + row + col, 1);
                if (at == nullptr) {
                    return;
                }
                changed |= static_cast<u8>(load_byte(at) ^ srec.composed[p * bytes + row + col]);
            }
            changed &= column_mask(col, r.x0, r.x1);
            if (changed == 0) {
                continue;
            }
            if (!listed) {
                // The windows from the front back, each with its bitmap.
                listed = true;
                if (!raster::load_bitmap(b, srec.backdrop_bitmap, backdrop)) {
                    return;
                }
                u32 win = srec.first_window;
                while (win != 0 && owners.size() <= window_records_.size()) {
                    const WindowRecord* wrec = find_window_record(win);
                    if (wrec == nullptr) {
                        break;
                    }
                    Owner owner{Rect{wrec->left, wrec->top, wrec->left + wrec->width - 1,
                                     wrec->top + wrec->height - 1},
                                raster::Bitmap{}};
                    if (raster::load_bitmap(b, wrec->bitmap, owner.bitmap)) {
                        owners.push_back(owner);
                    }
                    win = wrec->next_window;
                }
            }
            for (u32 bit = 0; bit < 8; ++bit) {
                if ((changed & (0x80u >> bit)) == 0) {
                    continue;
                }
                const i32 x = static_cast<i32>(col * 8 + bit);
                u32 written = 0;
                u32 before = 0;
                for (u32 p = 0; p < dst.depth; ++p) {
                    const u8 mask = static_cast<u8>(0x80u >> bit);
                    if ((load_byte(b.bytes_at(dst.planes[p] + row + col, 1)) & mask) != 0) {
                        written |= 1u << p;
                    }
                    if ((srec.composed[p * bytes + row + col] & mask) != 0) {
                        before |= 1u << p;
                    }
                }
                const raster::Bitmap* target = &backdrop;
                i32 tx = x;
                i32 ty = y;
                for (const Owner& owner : owners) {
                    if (x >= owner.box.x0 && x <= owner.box.x1 && y >= owner.box.y0 &&
                        y <= owner.box.y1) {
                        target = &owner.bitmap;
                        tx = x - owner.box.x0;
                        ty = y - owner.box.y0;
                        break;
                    }
                }
                // What the owner drew there since wins over the write.
                if (raster::read_pixel(b, *target, tx, ty) == before) {
                    raster::write_pixel(b, *target, tx, ty, written);
                }
            }
            // Each write is taken once.
            take_composed(b, srec, dst, row, col, changed);
        }
    }
}

namespace {

// Whether the chunky bitmap has rows compose can compare, in a copy whose
// size a u32 holds.
bool comparable_pixels(const raster::Bitmap& bm) {
    return bm.deep && bm.pixels != 0 && bm.width != 0 && bm.rows != 0 &&
           static_cast<u64>(bm.width) * bytes_per_pixel(bm.fmt) <= bm.bytes_per_row &&
           static_cast<u64>(bm.bytes_per_row) * bm.rows <= 0xFFFFFFFFull;
}

// r inside the chunky bitmap's pixels; empty when none of it is.
Rect clip_to_pixels(const Rect& r, const raster::Bitmap& bm) {
    return Rect{std::max(r.x0, 0), std::max(r.y0, 0),
                std::min(r.x1, static_cast<i32>(bm.width) - 1),
                std::min(r.y1, static_cast<i32>(bm.rows) - 1)};
}

// Stores at x, y of target the value written over before on the screen's
// bitmap, unless what is there is no longer before: then the owner drew
// there since, and that wins.
void adopt_pixel(Bus& b, const raster::Bitmap& target, i32 x, i32 y, const raster::Bitmap& dst,
                 u32 before, u32 written) {
    if (!target.deep || x < 0 || y < 0 || static_cast<u32>(x) >= target.width ||
        static_cast<u32>(y) >= target.rows) {
        return;
    }
    const u32 ux = static_cast<u32>(x);
    const u32 uy = static_cast<u32>(y);
    const u32 there = raster::chunky::read_value(b, target, ux, uy);
    if (target.fmt == dst.fmt) {
        if (there == before) {
            raster::chunky::write_value(b, target, ux, uy, written);
        }
        return;
    }
    if (raster::chunky::value_rgb(target, there) == raster::chunky::value_rgb(dst, before)) {
        raster::chunky::write_value(
            b, target, ux, uy,
            raster::chunky::rgb_value(target, raster::chunky::value_rgb(dst, written)));
    }
}

}

bool Intuition::keeps_pixels_of(const ScreenRecord& srec, const raster::Bitmap& dst) {
    return srec.composed_deep && srec.composed_fmt == dst.fmt &&
           srec.composed_planes[0] == dst.pixels &&
           srec.composed_bytes_per_row == dst.bytes_per_row && srec.composed_rows == dst.rows &&
           srec.composed.size() == dst.bytes_per_row * dst.rows;
}

void Intuition::keep_composed_pixels(Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                                     const Rect& r) {
    if (!comparable_pixels(dst)) {
        srec.composed.clear();
        return;
    }
    Rect keep = clip_to_pixels(r, dst);
    if (!keeps_pixels_of(srec, dst)) {
        // A new bitmap, or one changed, is taken whole, as it is now.
        if (!srec.composed.resize(dst.bytes_per_row * dst.rows, 0)) {
            srec.composed.clear();
            return;
        }
        for (u32 p = 0; p < 8; ++p) {
            srec.composed_planes[p] = p == 0 ? dst.pixels : 0;
        }
        srec.composed_bytes_per_row = dst.bytes_per_row;
        srec.composed_rows = dst.rows;
        srec.composed_depth = dst.depth;
        srec.composed_deep = true;
        srec.composed_fmt = dst.fmt;
        keep = Rect{0, 0, static_cast<i32>(dst.width) - 1, static_cast<i32>(dst.rows) - 1};
    }
    if (keep.x1 < keep.x0 || keep.y1 < keep.y0) {
        return;
    }
    const u32 bpp = bytes_per_pixel(dst.fmt);
    const u32 count = static_cast<u32>(keep.x1 - keep.x0 + 1);
    const u32 x0 = static_cast<u32>(keep.x0);
    for (i32 y = keep.y0; y <= keep.y1; ++y) {
        const u32 uy = static_cast<u32>(y);
        const u8* src = raster::chunky::row(b, dst, x0, uy, count);
        if (src == nullptr) {
            srec.composed.clear();
            return;
        }
        __builtin_memcpy(&srec.composed[uy * dst.bytes_per_row + x0 * bpp], src, count * bpp);
    }
}

void Intuition::adopt_pixel_writes(Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                                   const Rect& area) {
    if (!comparable_pixels(dst) || !keeps_pixels_of(srec, dst)) {
        return;
    }
    const Rect r = clip_to_pixels(area, dst);
    if (r.x1 < r.x0 || r.y1 < r.y0) {
        return;
    }
    struct Owner {
        Rect box;
        raster::Bitmap bitmap;
    };
    std::vector<Owner> owners;
    bool listed = false;
    raster::Bitmap backdrop{};
    const u32 bpp = bytes_per_pixel(dst.fmt);
    const u32 count = static_cast<u32>(r.x1 - r.x0 + 1);
    const u32 x0 = static_cast<u32>(r.x0);
    for (i32 y = r.y0; y <= r.y1; ++y) {
        const u32 uy = static_cast<u32>(y);
        const u8* now = raster::chunky::row(b, dst, x0, uy, count);
        if (now == nullptr) {
            return;
        }
        u8* kept = &srec.composed[uy * dst.bytes_per_row + x0 * bpp];
        if (__builtin_memcmp(now, kept, count * bpp) == 0) {
            continue;
        }
        if (!listed) {
            // The windows from the front back, each with its bitmap.
            listed = true;
            if (!raster::load_bitmap(b, srec.backdrop_bitmap, backdrop)) {
                return;
            }
            u32 win = srec.first_window;
            while (win != 0 && owners.size() <= window_records_.size()) {
                const WindowRecord* wrec = find_window_record(win);
                if (wrec == nullptr) {
                    break;
                }
                Owner owner{Rect{wrec->left, wrec->top, wrec->left + wrec->width - 1,
                                 wrec->top + wrec->height - 1},
                            raster::Bitmap{}};
                if (raster::load_bitmap(b, wrec->bitmap, owner.bitmap)) {
                    owners.push_back(owner);
                }
                win = wrec->next_window;
            }
        }
        for (u32 i = 0; i < count; ++i) {
            const u8* at = now + i * bpp;
            u8* was = kept + i * bpp;
            const u32 written = load_pixel(dst.fmt, at);
            const u32 before = load_pixel(dst.fmt, was);
            if (written == before) {
                continue;
            }
            const i32 x = r.x0 + static_cast<i32>(i);
            const raster::Bitmap* target = &backdrop;
            i32 tx = x;
            i32 ty = y;
            for (const Owner& owner : owners) {
                if (x >= owner.box.x0 && x <= owner.box.x1 && y >= owner.box.y0 &&
                    y <= owner.box.y1) {
                    target = &owner.bitmap;
                    tx = x - owner.box.x0;
                    ty = y - owner.box.y0;
                    break;
                }
            }
            adopt_pixel(b, *target, tx, ty, dst, before, written);
            // Each write is taken once.
            store_pixel(dst.fmt, was, written);
        }
    }
}

void Intuition::adopt_screen_writes(u32 screen) {
    const ScreenRecord* srec = find_screen_record(screen);
    if (srec != nullptr) {
        adopt_screen_writes(screen, Rect{0, 0, static_cast<i32>(srec->width) - 1,
                                         static_cast<i32>(srec->height) - 1});
    }
}

void Intuition::adopt_screen_writes(u32 screen, const Rect& r) {
    ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr || machine_ == nullptr || srec->width == 0 || srec->height == 0) {
        return;
    }
    Bus b(*machine_);
    raster::Bitmap dst{};
    if (!raster::load_bitmap(b, srec->shown, dst)) {
        return;
    }
    adopt_screen_writes(b, *srec, dst, r);
}

bool Intuition::shares_screen_bitmap_allowed(const WindowRecord& rec,
                                             const ScreenRecord& srec) const {
    if ((rec.flags & (ndk::WFLG_BACKDROP | ndk::WFLG_BORDERLESS)) !=
            (ndk::WFLG_BACKDROP | ndk::WFLG_BORDERLESS) ||
        (rec.flags & ndk::WFLG_GIMMEZEROZERO) != 0 ||
        (rec.flags & ndk::WFLG_REFRESHBITS) == ndk::WFLG_SUPER_BITMAP ||
        rec.inner_layer != 0) {
        return false;
    }
    if (srec.surface.deep || srec.addr == default_screen_ || srec.buffer_count != 0 ||
        srec.shown != srec.addr + ndk::sc_BitMap || rec.bitmap == 0 || machine_ == nullptr) {
        return false;
    }
    Bus b(*machine_);
    const u32 depth = b.r8(srec.addr + ndk::sc_BitMap + ndk::bm_Depth);
    const u32 window_depth = b.r8(rec.bitmap + ndk::bm_Depth);
    return b.ok() && depth == window_depth;
}

void Intuition::share_screen_bitmap(WindowRecord& rec) {
    if (machine_ == nullptr) {
        return;
    }
    ScreenRecord* srec = find_screen_record(rec.screen);
    if (srec == nullptr || !shares_screen_bitmap_allowed(rec, *srec)) {
        return;
    }
    Bus b(*machine_);
    b.w32(rec.rp + ndk::rp_BitMap, rec.screen + ndk::sc_BitMap);
    b.w32(rec.layer + ndk::ly_SuperBitMap, 0);
    follow_window_bitmap(rec);
    rec.shares_screen_bitmap = true;
}

void Intuition::unshare_screen_bitmap(WindowRecord& rec) {
    if (!rec.shares_screen_bitmap) {
        return;
    }
    const Rect box{rec.left, rec.top, rec.left + rec.width - 1, rec.top + rec.height - 1};
    adopt_screen_writes(rec.screen, box);
    if (machine_ != nullptr) {
        Bus b(*machine_);
        b.w32(rec.rp + ndk::rp_BitMap, rec.bitmap);
        b.w32(rec.layer + ndk::ly_SuperBitMap, rec.bitmap);
        follow_window_bitmap(rec);
    }
    rec.shares_screen_bitmap = false;
}

void Intuition::follow_window_bitmap(const WindowRecord& rec) {
    Bus b(*machine_);
    const u32 bitmap = b.r32(rec.rp + ndk::rp_BitMap);
    const u32 super = b.r32(rec.layer + ndk::ly_SuperBitMap);
    for (const u32 info : gadget_infos_) {
        if (b.r32(info + ndk::gi_Window) == rec.addr) {
            b.w32(b.r32(info + ndk::gi_RastPort) + ndk::rp_BitMap, bitmap);
        }
    }
    for (const Block& block : blocks_) {
        if (block.window == rec.addr && block.layer != 0) {
            const u32 rp = block.layer_rp != 0 ? block.layer_rp
                                               : b.r32(block.layer + ndk::ly_rp);
            if (rp != 0) {
                b.w32(rp + ndk::rp_BitMap, bitmap);
            }
            b.w32(block.layer + ndk::ly_SuperBitMap, super);
        }
    }
}

void Intuition::unshare_screen_windows(u32 screen) {
    for (WindowRecord& rec : window_records_) {
        if (rec.screen == screen && rec.shares_screen_bitmap) {
            unshare_screen_bitmap(rec);
        }
    }
}

void Intuition::take_window_drawing(const WindowRecord& rec, const Rect& area) {
    ScreenRecord* srec = find_screen_record(rec.screen);
    if (srec == nullptr || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    raster::Bitmap dst{};
    raster::Bitmap window{};
    if (!raster::load_bitmap(b, srec->shown, dst) ||
        !raster::load_bitmap(b, rec.bitmap, window)) {
        return;
    }
    Rect r = area;
    if (r.x0 < rec.left) {
        r.x0 = rec.left;
    }
    if (r.y0 < rec.top) {
        r.y0 = rec.top;
    }
    if (r.x0 < 0) {
        r.x0 = 0;
    }
    if (r.y0 < 0) {
        r.y0 = 0;
    }
    if (r.x1 > rec.left + rec.width - 1) {
        r.x1 = rec.left + rec.width - 1;
    }
    if (r.y1 > rec.top + rec.height - 1) {
        r.y1 = rec.top + rec.height - 1;
    }
    if (r.x1 >= static_cast<i32>(srec->width)) {
        r.x1 = static_cast<i32>(srec->width) - 1;
    }
    if (r.y1 >= static_cast<i32>(srec->height)) {
        r.y1 = static_cast<i32>(srec->height) - 1;
    }
    r = clip_to_planes(r, dst);
    if (r.x1 < r.x0 || r.y1 < r.y0) {
        return;
    }
    const i32 dx = r.x0 - rec.left;
    const i32 dy = r.y0 - rec.top;
    if (!keeps_planes_of(*srec, dst)) {
        raster::copy_rect(b, dst, r.x0, r.y0, window, dx, dy, r.x1 - r.x0 + 1,
                          r.y1 - r.y0 + 1);
        return;
    }
    const u32 bytes = plane_bytes(dst);
    const u32 col0 = static_cast<u32>(r.x0) / 8;
    const u32 col1 = static_cast<u32>(r.x1) / 8;
    for (i32 y = r.y0; y <= r.y1; ++y) {
        const u32 row = static_cast<u32>(y) * dst.bytes_per_row;
        for (u32 col = col0; col <= col1; ++col) {
            u8 changed = 0;
            for (u32 p = 0; p < dst.depth; ++p) {
                const u8* at = b.bytes_at(dst.planes[p] + row + col, 1);
                if (at == nullptr) {
                    return;
                }
                const u8 kept = srec->composed[p * bytes + row + col];
                changed |= static_cast<u8>(load_byte(at) ^ kept);
            }
            changed &= column_mask(col, r.x0, r.x1);
            if (changed == 0) {
                continue;
            }
            for (u32 bit = 0; bit < 8; ++bit) {
                const u8 mask = static_cast<u8>(0x80u >> bit);
                if ((changed & mask) == 0) {
                    continue;
                }
                u32 pen = 0;
                for (u32 p = 0; p < dst.depth; ++p) {
                    const u8* at = b.bytes_at(dst.planes[p] + row + col, 1);
                    if (at != nullptr && (load_byte(at) & mask) != 0) {
                        pen |= 1u << p;
                    }
                }
                const i32 x = static_cast<i32>(col * 8 + bit);
                raster::write_pixel(b, window, x - rec.left, y - rec.top, pen);
            }
            take_composed(b, *srec, dst, row, col, changed);
        }
    }
}

bool Intuition::palette_moved(ScreenRecord& srec) {
    if (display_ == nullptr) {
        return false;
    }
    u32 colour0 = srec.palette_colour0;
    if (machine_ != nullptr && srec.colors != 0) {
        Bus b(*machine_);
        colour0 = (static_cast<u32>(b.r16(srec.colors)) << 16) |
                  (srec.low_colors != 0 ? b.r16(srec.low_colors) : 0);
    }
    const bool moved = srec.palette_gen != display_->palette_gen ||
                       colour0 != srec.palette_colour0;
    if (moved) {
        srec.palette_gen = display_->palette_gen;
        srec.palette_colour0 = colour0;
    }
    return moved;
}

void Intuition::rebuild_shade_tables(ScreenRecord& srec) {
    if (machine_ == nullptr || srec.depth == 0 || srec.depth > 8) {
        return;
    }
    const u32 count = 1u << srec.depth;
    for (u32 i = 0; i < 256; ++i) {
        srec.strong_shade[i] = static_cast<u8>(i);
        srec.light_shade[i] = static_cast<u8>(i);
    }
    Bus b(*machine_);
    const u32 map = b.r32(srec.addr + ndk::sc_ViewPort + ndk::vp_ColorMap);
    if (map == 0 || !b.ok()) {
        return;
    }
    const u8 cm_type = static_cast<u8>(b.r8(map + ndk::cm_Type));
    const u32 cm_count = b.r16(map + ndk::cm_Count);
    const u32 table = b.r32(map + ndk::cm_ColorTable);
    const u32 low_table =
        cm_type >= ndk::COLORMAP_TYPE_V39 ? b.r32(map + ndk::cm_LowColorBits) : 0;
    if (!b.ok() || table == 0) {
        return;
    }
    const u32 n = cm_count < count ? cm_count : count;
    u8 red[256]{};
    u8 green[256]{};
    u8 blue[256]{};
    u32 lum[256]{};
    for (u32 i = 0; i < n; ++i) {
        const u32 hi = b.r16(table + i * 2);
        if (low_table != 0) {
            const u32 lo = b.r16(low_table + i * 2);
            red[i] = static_cast<u8>((((hi >> 8) & 0xF) << 4) | ((lo >> 8) & 0xF));
            green[i] = static_cast<u8>((((hi >> 4) & 0xF) << 4) | ((lo >> 4) & 0xF));
            blue[i] = static_cast<u8>(((hi & 0xF) << 4) | (lo & 0xF));
        } else {
            red[i] = static_cast<u8>(((hi >> 8) & 0xF) * 0x11);
            green[i] = static_cast<u8>(((hi >> 4) & 0xF) * 0x11);
            blue[i] = static_cast<u8>((hi & 0xF) * 0x11);
        }
        lum[i] = 299u * red[i] + 587u * green[i] + 114u * blue[i];
    }
    if (!b.ok()) {
        return;
    }
    for (u32 p = 0; p < n; ++p) {
        const i32 str_r = (static_cast<i32>(red[p]) * 70 + 50) / 100;
        const i32 str_g = (static_cast<i32>(green[p]) * 70 + 50) / 100;
        const i32 str_b = (static_cast<i32>(blue[p]) * 70 + 50) / 100;
        const i32 lgt_r = (static_cast<i32>(red[p]) * 85 + 50) / 100;
        const i32 lgt_g = (static_cast<i32>(green[p]) * 85 + 50) / 100;
        const i32 lgt_b = (static_cast<i32>(blue[p]) * 85 + 50) / 100;
        u32 best_strong = p;
        u32 best_strong_dist = 0xFFFFFFFFu;
        u32 best_light = p;
        u32 best_light_dist = 0xFFFFFFFFu;
        for (u32 q = 0; q < n; ++q) {
            if (q == p || lum[q] >= lum[p]) {
                continue;
            }
            const i32 drs = static_cast<i32>(red[q]) - str_r;
            const i32 dgs = static_cast<i32>(green[q]) - str_g;
            const i32 dbs = static_cast<i32>(blue[q]) - str_b;
            const u32 dist_s = static_cast<u32>(drs * drs + dgs * dgs + dbs * dbs);
            if (dist_s < best_strong_dist) {
                best_strong_dist = dist_s;
                best_strong = q;
            }
            const i32 drl = static_cast<i32>(red[q]) - lgt_r;
            const i32 dgl = static_cast<i32>(green[q]) - lgt_g;
            const i32 dbl = static_cast<i32>(blue[q]) - lgt_b;
            const u32 dist_l = static_cast<u32>(drl * drl + dgl * dgl + dbl * dbl);
            if (dist_l < best_light_dist) {
                best_light_dist = dist_l;
                best_light = q;
            }
        }
        srec.strong_shade[p] = static_cast<u8>(best_strong);
        srec.light_shade[p] = static_cast<u8>(best_light);
    }
    if (display_ != nullptr) {
        srec.palette_gen = display_->palette_gen;
        srec.palette_colour0 = (static_cast<u32>(b.r16(table)) << 16) |
                               (low_table != 0 ? b.r16(low_table) : 0);
    }
}

bool Intuition::shade_tables(u32 screen, const u8*& strong, const u8*& light) {
    ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr || chrome::skin_for_depth(srec->depth) == chrome::Skin::Classic) {
        return false;
    }
    if (palette_moved(*srec)) {
        ask_change(Change{Change::Kind::PaletteMoved, screen});
        rebuild_shade_tables(*srec);
    }
    strong = srec->strong_shade;
    light = srec->light_shade;
    return true;
}

u32 Intuition::backdrop_rastport(u32 screen) const {
    const ScreenRecord* rec = find_screen_record(screen);
    return rec != nullptr ? rec->backdrop_rp : 0;
}

void Intuition::on_damage(void* ctx, Machine&, u32 bitmap, u32 layer, const Rect& rect) {
    if (ctx == nullptr || bitmap == 0 || rect.x1 < rect.x0 || rect.y1 < rect.y0) {
        return;
    }
    Intuition& self = *static_cast<Intuition*>(ctx);
    for (const WindowRecord& wrec : self.window_records_) {
        if (wrec.bitmap == bitmap) {
            const Rect screen_rect{rect.x0 + wrec.left, rect.y0 + wrec.top,
                                   rect.x1 + wrec.left, rect.y1 + wrec.top};
            self.compose(wrec.screen, screen_rect);
            return;
        }
    }
    for (const ScreenRecord& srec : self.screen_records_) {
        if (srec.backdrop_bitmap == bitmap) {
            self.compose(srec.addr, rect);
            return;
        }
        // A write into the screen's own bitmap goes to the window it shows
        // in at once, so that what the window draws later covers it. A draw
        // through a window that shares the bitmap is copied into the
        // window's own bitmap first, and the screen composed over it.
        if (srec.shown == bitmap) {
            if (layer != 0) {
                for (const WindowRecord& wrec : self.window_records_) {
                    const bool requester_layer =
                        std::any_of(self.blocks_.begin(), self.blocks_.end(),
                                    [&](const Block& block) {
                                        return block.window == wrec.addr && block.layer == layer;
                                    });
                    if (wrec.shares_screen_bitmap && wrec.screen == srec.addr &&
                        (wrec.layer == layer || wrec.inner_layer == layer || requester_layer)) {
                        self.take_window_drawing(wrec, rect);
                        self.compose(srec.addr, rect);
                        return;
                    }
                }
            }
            self.adopt_screen_writes(srec.addr, rect);
            return;
        }
    }
}

}
