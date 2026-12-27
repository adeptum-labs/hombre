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

#include "bitmap.hpp"

#include "../../graphics/graphics.hpp"
#include "../../intuition/intuition.hpp"
#include "../../raster.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;

namespace {

constexpr const char* kDataTypes = "datatypes.library";
constexpr u16 kDataTypesVersion = 39;
constexpr u32 kNewObject = 48;      // NewDTObjectA
constexpr u32 kDisposeObject = 54;  // DisposeDTObject

constexpr u32 DTA_Dummy = 0x80001000;
constexpr u32 DTA_GroupID = DTA_Dummy + 102;
constexpr u32 PDTA_BitMapHeader = DTA_Dummy + 201;
constexpr u32 PDTA_BitMap = DTA_Dummy + 202;
constexpr u32 PDTA_Remap = DTA_Dummy + 211;
constexpr u32 PDTA_Screen = DTA_Dummy + 212;
constexpr u32 PDTA_FreeSourceBitMap = DTA_Dummy + 213;
constexpr u32 PDTA_DestBitMap = DTA_Dummy + 215;
constexpr u32 PDTA_DestMode = DTA_Dummy + 251;
constexpr u32 PDTA_UseFriendBitMap = DTA_Dummy + 255;
constexpr u32 PDTA_AlphaChannel = DTA_Dummy + 256;
constexpr u32 PDTA_MaskPlane = DTA_Dummy + 258;
constexpr u32 PMODE_V43 = 1;
constexpr u32 OBP_Precision = 0x84000000;
constexpr u32 GID_PICTURE = 0x70696374;
constexpr u32 DTM_PROCLAYOUT = 0x602;

constexpr u32 kCopyMinterm = 0xC0;
constexpr u32 kMaskMinterm = 0xE0;

// A scaled picture is made in pieces of so many pixels. One that fits in a
// piece is kept for the next drawing.
constexpr i32 kPiecePixels = 1 << 16;

bool empty(const Rect& r) { return r.x1 < r.x0 || r.y1 < r.y0; }

Rect cut(const Rect& a, const Rect& b) {
    return Rect{std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1),
                std::min(a.y1, b.y1)};
}

i32 signed_word(u32 data) { return static_cast<__INT16_TYPE__>(data & 0xFFFF); }

bool load_any(Bus& b, u32 at, raster::Bitmap& out) {
    return at != 0 &&
           raster::load_bitmap(b, at, out, raster::kMaxBlitBytesPerRow, raster::kMaxBlitRows);
}

u32 mask_row(const raster::Bitmap& bitmap) {
    return bitmap.deep ? (bitmap.width + 15) / 16 * 2 : bitmap.bytes_per_row;
}

// The pixel as it is stored: its colour, or its pen.
u32 stored(Bus& b, const raster::Bitmap& from, u32 x, u32 y) {
    if (from.deep) {
        const u32 bytes = bytes_per_pixel(from.fmt);
        const u8* at = b.bytes_at(from.pixels + y * from.bytes_per_row + x * bytes, bytes);
        return at != nullptr ? load_pixel(from.fmt, at) : 0;
    }
    u32 pen = 0;
    for (u32 plane = 0; plane < from.depth && plane < 8; ++plane) {
        const u32 bits = b.r8(from.planes[plane] + y * from.bytes_per_row + x / 8);
        pen |= (bits >> (7 - x % 8) & 1) << plane;
    }
    return pen;
}

void store(Bus& b, const raster::Bitmap& to, u32 x, u32 y, u32 value) {
    if (to.deep) {
        const u32 at = to.pixels + y * to.bytes_per_row + x * bytes_per_pixel(to.fmt);
        if (to.fmt == PixFmt::Argb32) {
            b.w32(at, value);
        } else if (to.fmt == PixFmt::Rgb16) {
            b.w16(at, value);
        } else {
            b.w8(at, value);
        }
        return;
    }
    for (u32 plane = 0; plane < to.depth && plane < 8; ++plane) {
        if ((value >> plane & 1) != 0) {
            const u32 at = to.planes[plane] + y * to.bytes_per_row + x / 8;
            b.w8(at, b.r8(at) | 0x80u >> (x % 8));
        }
    }
}

// The mean colour of the pixels of an ARGB32 bitmap in r, those that are
// seen more counting for more.
u32 mean(Bus& b, const raster::Bitmap& from, const Rect& r, bool see_through) {
    u64 alpha = 0;
    u64 sum[3] = {};
    for (i32 y = r.y0; y <= r.y1; ++y) {
        const u32 at = from.pixels + static_cast<u32>(y) * from.bytes_per_row +
                       static_cast<u32>(r.x0) * 4;
        const u8* p = b.bytes_at(at, static_cast<u32>(width_of(r)) * 4);
        for (i32 x = r.x0; p != nullptr && x <= r.x1; ++x, p += 4) {
            const u32 a = see_through ? p[0] : 0xFF;
            alpha += a;
            for (u32 i = 0; i < 3; ++i) {
                sum[i] += u64{a} * p[i + 1];
            }
        }
    }
    if (alpha == 0) {
        return 0;
    }
    const u64 count = static_cast<u64>(width_of(r)) * static_cast<u64>(height_of(r));
    u32 out = static_cast<u32>((alpha + count / 2) / count) << 24;
    for (u32 i = 0; i < 3; ++i) {
        out |= static_cast<u32>((sum[i] + alpha / 2) / alpha) << (16 - 8 * i);
    }
    return out;
}

}

bool Bitmap::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "imageclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "BITMAP_GetClass"}};
    records_.clear();
    return offer(host, kLeaf, "images/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void Bitmap::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Bitmap>(ctx).get_class_body());
}

u32 Bitmap::BITMAP_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "BITMAP_GetClass", get_class_vector, 0,
                                      {},           false,             0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 Bitmap::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Bitmap& self = owner<Bitmap>(ctx);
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
        const u32 count = boopsi.call_super(cl, object, msg);
        return count + self.set(b, object, b.r32(msg + 4), false);
    }
    case OM_GET: {
        u32 value = 0;
        if (!self.get(object, b.r32(msg + 4), value)) {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE:
        self.dispose(object);
        return boopsi.call_super(cl, object, msg);
    case IM_DRAW:
    case IM_DRAWFRAME:
        self.draw(b, object, msg, method == IM_DRAWFRAME);
        return 0;
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 Bitmap::make(Bus& b, u32 cl, u32 object, u32 msg) {
    const u32 made = boopsi().call_super(cl, object, msg);
    if (made == 0) {
        return 0;
    }
    if (records_.add(made) == nullptr) {
        boopsi().dispose_object(made);
        return 0;
    }
    set(b, made, b.r32(msg + 4), true);
    for (u32 which = 0; which < kPictures; ++which) {
        // Reading a file runs the code of others, so the record is found
        // again after each.
        const Record* r = records_.find(made);
        if (r == nullptr) {
            return 0;
        }
        Picture picture = r->pictures[which];
        if (picture.name == 0 || picture.bitmap != 0 ||
            !load(b, picture, r->screen, r->precision)) {
            continue;
        }
        Record* const now = records_.find(made);
        if (now == nullptr) {
            unload(picture);
            return 0;
        }
        now->pictures[which] = picture;
    }
    const Record* r = records_.find(made);
    if (r == nullptr || !b.ok() || empty(part_of(b, r->pictures[kNormal]))) {
        if (boopsi().is_object(made)) {
            boopsi().dispose_object(made);
        }
        return 0;
    }
    size(b, made, *r);
    return made;
}

void Bitmap::dispose(u32 object) {
    const Record* found = records_.find(object);
    Record r = found != nullptr ? *found : Record{};
    records_.remove(object);
    gone(object);
    for (Picture& picture : r.pictures) {
        unload(picture);
    }
}

bool Bitmap::load(Bus& b, Picture& p, u32 screen, u32 precision) {
    if (screen == 0) {
        return false;
    }
    p.library = exec_->open_library(kDataTypes, kDataTypesVersion);
    if (p.library == 0) {
        return false;
    }
    {
        const GuestTags tags(*machine_, *exec_,
                             {{DTA_GroupID, GID_PICTURE},
                              {PDTA_Remap, 1},
                              {PDTA_Screen, screen},
                              {PDTA_FreeSourceBitMap, 1},
                              {PDTA_DestMode, PMODE_V43},
                              {PDTA_UseFriendBitMap, 1},
                              {OBP_Precision, precision}});
        LibraryCall call;
        call.d[0] = p.name;
        call.a[0] = tags.list();
        if (tags.list() == 0 || !exec_->call_library(p.library, kNewObject, call, p.object)) {
            p.object = 0;
        }
    }
    if (p.object != 0 && boopsi().is_object(p.object)) {
        const u32 layout[] = {DTM_PROCLAYOUT, 0, 1};
        boopsi().send(boopsi().class_of(p.object), p.object, layout, 3);
        if (boopsi().is_object(p.object)) {
            const u32 header = attr_of(p.object, PDTA_BitMapHeader);
            p.bitmap = attr_of(p.object, PDTA_DestBitMap);
            p.bitmap = p.bitmap != 0 ? p.bitmap : attr_of(p.object, PDTA_BitMap);
            p.mask = attr_of(p.object, PDTA_MaskPlane);
            p.alpha = attr_of(p.object, PDTA_AlphaChannel) != 0;
            p.full_width = header != 0 ? word(b, header) : 0;
            p.full_height = header != 0 ? word(b, header + 2) : 0;
        }
    }
    if (empty(part_of(b, p)) || !b.ok()) {
        unload(p);
        return false;
    }
    return true;
}

void Bitmap::unload(Picture& p) {
    drop(p.scaled);
    if (p.object != 0) {
        LibraryCall call;
        call.a[0] = p.object;
        u32 ignored = 0;
        exec_->call_library(p.library, kDisposeObject, call, ignored);
        p.object = 0;
        p.bitmap = 0;
        p.mask = 0;
    }
    if (p.library != 0) {
        exec_->close_library(p.library);
        p.library = 0;
    }
}

void Bitmap::drop(Copy& copy) {
    if (copy.bitmap != 0) {
        graphics_->free_bitmap(copy.bitmap);
    }
    if (copy.mask != 0) {
        exec_->free_mem(copy.mask, copy.mask_bytes);
    }
    copy = {};
}

u32 Bitmap::set(Bus& b, u32 object, u32 list, bool fresh) {
    u32 count = 0;
    bool sized = false;
    for (Tags t(b, list); t.next(); ++count) {
        Record* r = records_.find(object);
        if (r == nullptr) {
            return count;
        }
        const i32 number = static_cast<i32>(t.data);
        const auto part = [&](Which which) -> Picture& {
            sized = true;
            drop(r->pictures[which].scaled);
            return r->pictures[which];
        };
        // The size of a scaled picture of a file once it is there.
        const bool scales = !fresh && r->scalable && r->pictures[kNormal].object != 0;
        const auto own = [&](Which which) {
            Picture& p = part(which);
            if (p.object == 0) {
                p.bitmap = t.data;
            }
        };
        switch (t.tag) {
        case IA_Width:
            r->width = signed_word(t.data);
            sized = true;
            break;
        case IA_Height:
            r->height = signed_word(t.data);
            sized = true;
            break;
        case IA_Scalable:
            r->scalable = t.data != 0;
            sized = true;
            break;
        case BITMAP_Screen:
            r->screen = t.data;
            break;
        case BITMAP_Precision:
            r->precision = t.data;
            break;
        case BITMAP_Masking:
            r->masking = t.data != 0;
            part(kNormal);
            part(kSelected);
            part(kDisabled);
            break;
        case BITMAP_HasAlpha:
            r->has_alpha = t.data != 0;
            part(kNormal);
            part(kSelected);
            part(kDisabled);
            break;
        case BITMAP_SourceFile:
        case BITMAP_SelectSourceFile:
        case BITMAP_DisabledSourceFile:
            if (fresh) {
                r->pictures[t.tag == BITMAP_SourceFile         ? kNormal
                            : t.tag == BITMAP_SelectSourceFile ? kSelected
                                                               : kDisabled]
                    .name = t.data;
            }
            break;
        case BITMAP_BitMap:
            own(kNormal);
            break;
        case BITMAP_SelectBitMap:
            own(kSelected);
            break;
        case BITMAP_DisabledBitMap:
            own(kDisabled);
            break;
        case BITMAP_Width:
            (scales ? r->width : part(kNormal).width) = number;
            sized = true;
            break;
        case BITMAP_Height:
            (scales ? r->height : part(kNormal).height) = number;
            sized = true;
            break;
        case BITMAP_SelectWidth:
            part(kSelected).width = number;
            break;
        case BITMAP_SelectHeight:
            part(kSelected).height = number;
            break;
        case BITMAP_DisabledWidth:
            part(kDisabled).width = number;
            break;
        case BITMAP_DisabledHeight:
            part(kDisabled).height = number;
            break;
        case BITMAP_OffsetX:
            part(kNormal).x = number;
            break;
        case BITMAP_OffsetY:
            part(kNormal).y = number;
            break;
        case BITMAP_SelectOffsetX:
            part(kSelected).x = number;
            break;
        case BITMAP_SelectOffsetY:
            part(kSelected).y = number;
            break;
        case BITMAP_DisabledOffsetX:
            part(kDisabled).x = number;
            break;
        case BITMAP_DisabledOffsetY:
            part(kDisabled).y = number;
            break;
        case BITMAP_MaskPlane:
        case BITMAP_SelectMaskPlane:
        case BITMAP_DisabledMaskPlane: {
            Picture& p = part(t.tag == BITMAP_MaskPlane         ? kNormal
                              : t.tag == BITMAP_SelectMaskPlane ? kSelected
                                                                : kDisabled);
            p.mask = p.object == 0 ? t.data : p.mask;
            break;
        }
        default:
            --count;
            break;
        }
    }
    if (const Record* r = records_.find(object); r != nullptr && sized && !fresh) {
        size(b, object, *r);
    }
    return count;
}

bool Bitmap::get(u32 object, u32 attr, u32& value) const {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return false;
    }
    Bus b(*machine_);
    const Picture& normal = r->pictures[kNormal];
    const Picture& selected = r->pictures[kSelected];
    const Picture& disabled = r->pictures[kDisabled];
    const auto wide = [&](const Picture& p) {
        return static_cast<u32>(std::max(0, width_of(part_of(b, p))));
    };
    const auto high = [&](const Picture& p) {
        return static_cast<u32>(std::max(0, height_of(part_of(b, p))));
    };
    switch (attr) {
    case BITMAP_SourceFile:
        value = normal.name;
        return true;
    case BITMAP_SelectSourceFile:
        value = selected.name;
        return true;
    case BITMAP_DisabledSourceFile:
        value = disabled.name;
        return true;
    case BITMAP_Screen:
        value = r->screen;
        return true;
    case BITMAP_Precision:
        value = r->precision;
        return true;
    case BITMAP_Masking:
        value = r->masking ? 1 : 0;
        return true;
    case BITMAP_HasAlpha:
        value = r->has_alpha ? 1 : 0;
        return true;
    case IA_Scalable:
        value = r->scalable ? 1 : 0;
        return true;
    case IA_SupportsDisable:
        value = 1;
        return true;
    case BITMAP_BitMap:
        value = normal.bitmap;
        return true;
    case BITMAP_SelectBitMap:
        value = selected.bitmap;
        return true;
    case BITMAP_DisabledBitMap:
        value = disabled.bitmap;
        return true;
    case BITMAP_Width:
        value = wide(normal);
        return true;
    case BITMAP_Height:
        value = high(normal);
        return true;
    case BITMAP_SelectWidth:
        value = wide(selected);
        return true;
    case BITMAP_SelectHeight:
        value = high(selected);
        return true;
    case BITMAP_DisabledWidth:
        value = wide(disabled);
        return true;
    case BITMAP_DisabledHeight:
        value = high(disabled);
        return true;
    case BITMAP_MaskPlane:
        value = normal.mask;
        return true;
    case BITMAP_SelectMaskPlane:
        value = selected.mask;
        return true;
    case BITMAP_DisabledMaskPlane:
        value = disabled.mask;
        return true;
    case BITMAP_OffsetX:
        value = static_cast<u32>(normal.x);
        return true;
    case BITMAP_OffsetY:
        value = static_cast<u32>(normal.y);
        return true;
    case BITMAP_SelectOffsetX:
        value = static_cast<u32>(selected.x);
        return true;
    case BITMAP_SelectOffsetY:
        value = static_cast<u32>(selected.y);
        return true;
    case BITMAP_DisabledOffsetX:
        value = static_cast<u32>(disabled.x);
        return true;
    case BITMAP_DisabledOffsetY:
        value = static_cast<u32>(disabled.y);
        return true;
    default:
        return false;
    }
}

Rect Bitmap::part_of(Bus& b, const Picture& p) const {
    constexpr Rect kNothing{0, 0, -1, -1};
    raster::Bitmap bitmap{};
    if (!load_any(b, p.bitmap, bitmap)) {
        return kNothing;
    }
    // A bitmap of planes is a multiple of 16 pixels wide; the picture's own
    // width is told by the program or the file.
    i64 wide = raster::pixel_width(bitmap);
    i64 high = bitmap.rows;
    if (p.object != 0) {
        wide = std::min<i64>(wide, p.full_width);
        high = std::min<i64>(high, p.full_height);
    }
    const i64 x = std::max(0, p.x);
    const i64 y = std::max(0, p.y);
    const i64 width = p.width > 0 ? p.width : wide - x;
    const i64 height = p.height > 0 ? p.height : high - y;
    if (p.object == 0 && (p.width <= 0 || p.height <= 0)) {
        return kNothing;
    }
    const i64 right = std::min(wide, x + width);
    const i64 bottom = std::min(high, y + height);
    return right > x && bottom > y
               ? Rect{static_cast<i32>(x), static_cast<i32>(y), static_cast<i32>(right) - 1,
                      static_cast<i32>(bottom) - 1}
               : kNothing;
}

void Bitmap::size(Bus& b, u32 object, const Record& r) {
    i32 width = 0;
    i32 height = 0;
    for (const Picture& p : r.pictures) {
        const Rect part = part_of(b, p);
        width = std::max(width, width_of(part));
        height = std::max(height, height_of(part));
    }
    const auto fit = [&r](i32 asked, i32 own) {
        return static_cast<u32>(asked < 0 ? own : r.scalable ? asked : std::max(asked, own));
    };
    b.w16(object + ig_Width, std::min(fit(r.width, width), 0x7FFFu));
    b.w16(object + ig_Height, std::min(fit(r.height, height), 0x7FFFu));
}

void Bitmap::blit(u32 rp, u32 bitmap, u32 mask, bool alpha, i32 sx, i32 sy, const Rect& to) {
    if (alpha) {
        graphics_->blt_alpha_rastport(bitmap, sx, sy, rp, to.x0, to.y0, width_of(to),
                                      height_of(to));
    } else if (mask != 0) {
        graphics_->blt_mask_bitmap_rastport(bitmap, sx, sy, rp, to.x0, to.y0, width_of(to),
                                            height_of(to), kMaskMinterm, mask);
    } else {
        graphics_->blt_bitmap_rastport(bitmap, sx, sy, rp, to.x0, to.y0, width_of(to),
                                       height_of(to), kCopyMinterm);
    }
}

void Bitmap::draw(Bus& b, u32 object, u32 msg, bool framed) {
    const Record* r = records_.find(object);
    const u32 rp = b.r32(msg + imp_RPort);
    const u32 state = b.r32(msg + imp_State);
    const u32 draw_info = b.r32(msg + imp_DrInfo);
    const i32 x = word(b, msg + imp_OffsetX) + word(b, object + ig_LeftEdge);
    const i32 y = word(b, msg + imp_OffsetY) + word(b, object + ig_TopEdge);
    i32 width = word(b, object + ig_Width);
    i32 height = word(b, object + ig_Height);
    if (framed && r != nullptr && r->scalable) {
        width = word(b, msg + imp_Width);
        height = word(b, msg + imp_Height);
    }
    if (r == nullptr || rp == 0 || width <= 0 || height <= 0 || !b.ok()) {
        return;
    }
    const bool disabled = state == IDS_DISABLED || state == kSelectedDisabled;
    const bool selected =
        state == IDS_SELECTED || state == IDS_INACTIVESELECTED || state == kSelectedDisabled;
    const Which wanted = disabled ? kDisabled : selected ? kSelected : kNormal;
    const bool ghost = disabled && r->pictures[kDisabled].bitmap == 0;
    const Which which = r->pictures[wanted].bitmap != 0                  ? wanted
                        : selected && r->pictures[kSelected].bitmap != 0 ? kSelected
                                                                         : kNormal;
    const Picture& p = r->pictures[which];
    const Rect part = part_of(b, p);
    const bool see_through = r->masking || r->has_alpha;
    if (empty(part)) {
        return;
    }
    if (r->scalable && (width != width_of(part) || height != height_of(part))) {
        draw_scaled(b, object, rp, which, part, Rect{x, y, x + width - 1, y + height - 1},
                    see_through);
    } else {
        const DeepBitmap* from = graphics_->deep(p.bitmap);
        const bool alpha = see_through && (p.alpha || r->has_alpha) && from != nullptr &&
                           from->fmt == PixFmt::Argb32 &&
                           graphics_->deep(b.r32(rp + rp_BitMap)) != nullptr;
        const i32 left = x + (width - width_of(part)) / 2;
        const i32 top = y + (height - height_of(part)) / 2;
        blit(rp, p.bitmap, r->masking ? p.mask : 0, alpha, part.x0, part.y0,
             Rect{left, top, left + width_of(part) - 1, top + height_of(part) - 1});
    }
    if (ghost) {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (painter.ok()) {
            paint_ghost(painter.canvas(), Rect{x, y, x + width - 1, y + height - 1});
        }
    }
}

void Bitmap::draw_scaled(Bus& b, u32 object, u32 rp, Which which, const Rect& part,
                         const Rect& to, bool see_through) {
    const i32 width = width_of(to);
    const i32 height = height_of(to);
    const Rect whole{0, 0, width - 1, height - 1};
    const raster::RastPortView view = raster::load_rastport(b, rp);
    // What can be seen of it, from its own corner.
    const Rect seen = cut(whole, Rect{view.clip.x0 - view.origin_x - to.x0,
                                      view.clip.y0 - view.origin_y - to.y0,
                                      view.clip.x1 - view.origin_x - to.x0,
                                      view.clip.y1 - view.origin_y - to.y0});
    if (!view.ok || empty(seen)) {
        return;
    }
    const bool keep = static_cast<i64>(width) * height <= kPiecePixels;
    const Rect wanted = keep ? whole : seen;
    const i32 rows = keep ? height : std::max(1, kPiecePixels / width_of(wanted));
    for (i32 top = wanted.y0; top <= wanted.y1; top += rows) {
        Record* r = records_.find(object);
        if (r == nullptr) {
            return;
        }
        Picture& p = r->pictures[which];
        const Rect piece{wanted.x0, top, wanted.x1, std::min(top + rows - 1, wanted.y1)};
        Copy copy = p.scaled;
        if (!keep || copy.bitmap == 0 || copy.width != width || copy.height != height) {
            copy = scale(b, p, part, width, height, piece, see_through);
            if (keep) {
                drop(p.scaled);
                p.scaled = copy;
            }
        }
        if (copy.bitmap == 0) {
            return;
        }
        const DeepBitmap* from = graphics_->deep(copy.bitmap);
        const bool alpha = see_through && (p.alpha || r->has_alpha) && from != nullptr &&
                           from->fmt == PixFmt::Argb32 && view.bitmap.deep;
        blit(rp, copy.bitmap, copy.mask, alpha, 0, 0,
             Rect{to.x0 + piece.x0, to.y0 + piece.y0, to.x0 + piece.x1, to.y0 + piece.y1});
        if (!keep) {
            drop(copy);
        }
    }
}

Bitmap::Copy Bitmap::scale(Bus& b, const Picture& p, const Rect& part, i32 width, i32 height,
                           const Rect& piece, bool see_through) {
    Copy out;
    raster::Bitmap from{};
    if (!load_any(b, p.bitmap, from)) {
        return out;
    }
    const u32 columns = static_cast<u32>(width_of(piece));
    const u32 rows = static_cast<u32>(height_of(piece));
    out.bitmap = graphics_->alloc_bitmap(columns, rows, std::min(from.depth, 8u), BMF_CLEAR,
                                         from.deep ? p.bitmap : 0);
    out.width = width;
    out.height = height;
    raster::Bitmap to{};
    if (!load_any(b, out.bitmap, to)) {
        drop(out);
        return out;
    }
    const bool blends = from.deep && from.fmt == PixFmt::Argb32 && (p.alpha || p.mask == 0);
    const bool masked = see_through && p.mask != 0;
    if (masked) {
        out.mask_bytes = mask_row(to) * rows;
        out.mask = exec_->alloc_mem(out.mask_bytes, MEMF_PUBLIC | MEMF_CLEAR);
        if (out.mask == 0) {
            drop(out);
            return out;
        }
    }
    // Where a place of the scaled picture begins in the part.
    const auto begin = [](i32 at, i32 size, i32 own) {
        return static_cast<i32>(static_cast<i64>(at) * own / size);
    };
    const auto middle = [](i32 at, i32 size, i32 own) {
        return static_cast<u32>((2 * static_cast<i64>(at) + 1) * own / (2 * static_cast<i64>(size)));
    };
    for (u32 row = 0; row < rows && b.ok(); ++row) {
        const i32 y = piece.y0 + static_cast<i32>(row);
        const i32 y0 = part.y0 + begin(y, height, height_of(part));
        const i32 y1 = std::max(y0, part.y0 + begin(y + 1, height, height_of(part)) - 1);
        const u32 near_y = static_cast<u32>(part.y0) + middle(y, height, height_of(part));
        for (u32 column = 0; column < columns; ++column) {
            const i32 x = piece.x0 + static_cast<i32>(column);
            const u32 near_x = static_cast<u32>(part.x0) + middle(x, width, width_of(part));
            if (blends) {
                const i32 x0 = part.x0 + begin(x, width, width_of(part));
                const i32 x1 = std::max(x0, part.x0 + begin(x + 1, width, width_of(part)) - 1);
                store(b, to, column, row, mean(b, from, Rect{x0, y0, x1, y1}, see_through));
            } else {
                store(b, to, column, row, stored(b, from, near_x, near_y));
            }
            if (masked) {
                const u32 bits = b.r8(p.mask + near_y * mask_row(from) + near_x / 8);
                if ((bits >> (7 - near_x % 8) & 1) != 0) {
                    const u32 at = out.mask + row * mask_row(to) + column / 8;
                    b.w8(at, b.r8(at) | 0x80u >> (column % 8));
                }
            }
        }
    }
    return out;
}

}
