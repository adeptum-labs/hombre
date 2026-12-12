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

#include "graphics_internal.hpp"

namespace hombre {

using namespace graphics_detail;

namespace {

// --- regions -----------------------------------------------------------------

using ndk::Region_SIZEOF;
using ndk::RegionRectangle_SIZEOF;
using ndk::rg_bounds;
using ndk::rg_RegionRectangle;
using ndk::rr_bounds;
using ndk::rr_Next;
using ndk::rr_Prev;

void write_rect(Bus& b, u32 at, const Rect& r) {
    b.w16(at, static_cast<u32>(r.x0));
    b.w16(at + 2, static_cast<u32>(r.y0));
    b.w16(at + 4, static_cast<u32>(r.x1));
    b.w16(at + 6, static_cast<u32>(r.y1));
}

bool load_region(Bus& b, u32 region, RectSet& out) {
    out.count = 0;
    const Rect bounds = read_rect(b, region + rg_bounds);
    u32 rr = b.r32(region + rg_RegionRectangle);
    for (u32 i = 0; rr != 0 && i < kMaxRegionRects && b.ok(); ++i) {
        const Rect r = read_rect(b, rr + rr_bounds);
        out.add(Rect{r.x0 + bounds.x0, r.y0 + bounds.y0, r.x1 + bounds.x0, r.y1 + bounds.y0});
        rr = b.r32(rr + rr_Next);
    }
    return b.ok();
}

Rect intersect(const Rect& a, const Rect& c) {
    return Rect{a.x0 > c.x0 ? a.x0 : c.x0, a.y0 > c.y0 ? a.y0 : c.y0,
                a.x1 < c.x1 ? a.x1 : c.x1, a.y1 < c.y1 ? a.y1 : c.y1};
}

// The parts of a outside cut, added to out.
void subtract(const Rect& a, const Rect& cut, RectSet& out) {
    const Rect c = intersect(a, cut);
    if (c.x1 < c.x0 || c.y1 < c.y0) {
        out.add(a);
        return;
    }
    out.add(Rect{a.x0, a.y0, a.x1, c.y0 - 1});
    out.add(Rect{a.x0, c.y1 + 1, a.x1, a.y1});
    out.add(Rect{a.x0, c.y0, c.x0 - 1, c.y1});
    out.add(Rect{c.x1 + 1, c.y0, a.x1, c.y1});
}

// The set minus r.
void subtract_rect(RectSet& set, const Rect& r) {
    static constinit RectSet scratch{};
    scratch.count = 0;
    scratch.overflow = false;
    for (u32 i = 0; i < set.count; ++i) {
        subtract(set.rects[i], r, scratch);
    }
    set.overflow |= scratch.overflow;
    set.count = 0;
    for (u32 i = 0; i < scratch.count; ++i) {
        set.add(scratch.rects[i]);
    }
}

// The set with r added, the rectangles kept disjoint.
void add_rect(RectSet& set, const Rect& r) {
    static constinit RectSet pieces{};
    pieces.count = 0;
    pieces.overflow = false;
    pieces.add(r);
    for (u32 i = 0; i < set.count; ++i) {
        subtract_rect(pieces, set.rects[i]);
    }
    set.overflow |= pieces.overflow;
    for (u32 i = 0; i < pieces.count; ++i) {
        set.add(pieces.rects[i]);
    }
}

}

// Frees the RegionRectangles of region and writes set as its new list
// and bounds. False, with the region unchanged, if memory runs out.
bool GraphicsNatives::store_region(Graphics& g, Bus& b, u32 region, const RectSet& set) {
    if (set.overflow) {
        return false;
    }
    Rect bounds{0, 0, -1, -1};
    for (u32 i = 0; i < set.count; ++i) {
        bounds = unite(bounds, set.rects[i]);
    }
    if (set.count == 0) {
        bounds = Rect{0, 0, 0, 0};
    }
    u32 first = 0;
    u32 prev = 0;
    for (u32 i = 0; i < set.count; ++i) {
        const u32 rr = g.exec_->alloc_mem(RegionRectangle_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (rr == 0) {
            for (u32 at = first; at != 0;) {
                const u32 next = b.r32(at + rr_Next);
                g.exec_->free_mem(at, RegionRectangle_SIZEOF);
                at = next;
            }
            return false;
        }
        const Rect& r = set.rects[i];
        write_rect(b, rr + rr_bounds,
                   Rect{r.x0 - bounds.x0, r.y0 - bounds.y0, r.x1 - bounds.x0, r.y1 - bounds.y0});
        b.w32(rr + rr_Prev, prev);
        if (prev != 0) {
            b.w32(prev + rr_Next, rr);
        } else {
            first = rr;
        }
        prev = rr;
    }
    clear_rects(g, b, region);
    write_rect(b, region + rg_bounds, bounds);
    b.w32(region + rg_RegionRectangle, first);
    return b.ok();
}

void GraphicsNatives::clear_rects(Graphics& g, Bus& b, u32 region) {
    u32 rr = b.r32(region + rg_RegionRectangle);
    for (u32 i = 0; rr != 0 && i < kMaxRegionRects && b.ok(); ++i) {
        const u32 next = b.r32(rr + rr_Next);
        g.exec_->free_mem(rr, RegionRectangle_SIZEOF);
        rr = next;
    }
    b.w32(region + rg_RegionRectangle, 0);
}

void GraphicsNatives::new_region(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).exec_->alloc_mem(Region_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR));
}

void GraphicsNatives::dispose_region(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 region = m.cpu.a[0];
    if (region == 0) {
        return;
    }
    clear_rects(g, b, region);
    g.exec_->free_mem(region, Region_SIZEOF);
}

void GraphicsNatives::clear_region(void* ctx, Machine& m) {
    Bus b(m);
    const u32 region = m.cpu.a[0];
    if (region == 0) {
        return;
    }
    clear_rects(of(ctx), b, region);
    write_rect(b, region + rg_bounds, Rect{0, 0, 0, 0});
}

// OrRectRegion, AndRectRegion, ClearRectRegion and XorRectRegion: a0
// region, a1 rectangle; TRUE unless memory runs out.
void GraphicsNatives::rect_op(void* ctx, Machine& m, int op) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 region = m.cpu.a[0];
    if (region == 0 || m.cpu.a[1] == 0) {
        native::set_result(m, 0);
        return;
    }
    const Rect r = rect_arg(b, m.cpu.a[1]);
    static constinit RectSet set{};
    set.overflow = false;
    if (!load_region(b, region, set)) {
        return;
    }
    switch (op) {
    case 0:  // or
        add_rect(set, r);
        break;
    case 1: {  // and
        static constinit RectSet kept{};
        kept.count = 0;
        kept.overflow = false;
        for (u32 i = 0; i < set.count; ++i) {
            kept.add(intersect(set.rects[i], r));
        }
        set = kept;
        break;
    }
    case 2:  // clear
        subtract_rect(set, r);
        break;
    default: {  // xor: what one of them covers and not the other
        static constinit RectSet outside{};
        outside.count = 0;
        outside.overflow = false;
        outside.add(r);
        for (u32 i = 0; i < set.count; ++i) {
            subtract_rect(outside, set.rects[i]);
        }
        subtract_rect(set, r);
        for (u32 i = 0; i < outside.count; ++i) {
            set.add(outside.rects[i]);
        }
        set.overflow |= outside.overflow;
        break;
    }
    }
    native::set_result(m, store_region(g, b, region, set) ? 1 : 0);
}

// OrRegionRegion and AndRegionRegion: a0 source, a1 destination.
void GraphicsNatives::region_op(void* ctx, Machine& m, bool both) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 source = m.cpu.a[0];
    const u32 dest = m.cpu.a[1];
    if (source == 0 || dest == 0) {
        native::set_result(m, 0);
        return;
    }
    static constinit RectSet a{};
    static constinit RectSet d{};
    a.overflow = false;
    d.overflow = false;
    if (!load_region(b, source, a) || !load_region(b, dest, d)) {
        return;
    }
    if (both) {
        static constinit RectSet kept{};
        kept.count = 0;
        kept.overflow = false;
        for (u32 i = 0; i < d.count; ++i) {
            for (u32 j = 0; j < a.count; ++j) {
                kept.add(intersect(d.rects[i], a.rects[j]));
            }
        }
        d = kept;
    } else {
        for (u32 j = 0; j < a.count; ++j) {
            add_rect(d, a.rects[j]);
        }
    }
    native::set_result(m, store_region(g, b, dest, d) ? 1 : 0);
}

}
