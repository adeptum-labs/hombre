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

#include "button.hpp"

#include "../../graphics/graphics.hpp"
#include "../../input_device/input_device.hpp"
#include "../../intuition/intuition.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Canvas;
using sombrero::Edges;

namespace {

// The room round what a button shows, inside its frame.
constexpr i32 kPadX = 4;
constexpr i32 kPadY = 2;
constexpr i32 kMarkWidth = 14;
constexpr i32 kMarkHeight = 9;

// struct BitMap
constexpr u32 bm_BytesPerRow = 0;
constexpr u32 bm_Rows = 2;

constexpr u32 kRawSpace = 0x40;
constexpr u32 kRawTab = 0x42;
constexpr u32 kRawEnter = 0x43;
constexpr u32 kRawReturn = 0x44;
constexpr u32 kRawEscape = 0x45;
constexpr u32 kShift = 3;

void block(const Canvas& c, const Rect& at, i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
    paint_fill(c, Rect{at.x0 + x0, at.y0 + y0, at.x0 + x1, at.y0 + y1}, pen);
}

void outline(const Canvas& c, const Rect& at, i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
    block(c, at, x0, y0, x1, y0, pen);
    block(c, at, x0, y1, x1, y1, pen);
    block(c, at, x0, y0, x0, y1, pen);
    block(c, at, x1, y0, x1, y1, pen);
}

// The marks that tell what a button pops up, kMarkWidth by kMarkHeight.
void paint_mark(const Canvas& c, const Rect& box, u32 mark, u8 pen) {
    const i32 x = box.x0 + (width_of(box) - kMarkWidth) / 2;
    const i32 y = box.y0 + (height_of(box) - kMarkHeight) / 2;
    const Rect at{x, y, x + kMarkWidth - 1, y + kMarkHeight - 1};
    switch (mark) {
    case BAG_CHECKBOX:
        paint_tick(c, at, pen);
        break;
    case BAG_CANCELBOX:
        paint_cross(c, at, pen);
        break;
    case BAG_UPARROW:
        paint_arrow(c, box, chrome::Arrow::Up, pen);
        break;
    case BAG_DNARROW:
        paint_arrow(c, box, chrome::Arrow::Down, pen);
        break;
    case BAG_LFARROW:
        paint_arrow(c, box, chrome::Arrow::Left, pen);
        break;
    case BAG_RTARROW:
        paint_arrow(c, box, chrome::Arrow::Right, pen);
        break;
    case BAG_POPFILE:  // a sheet with lines on it
        outline(c, at, 3, 0, 10, 8, pen);
        for (const i32 line : {2, 4, 6}) {
            block(c, at, 5, line, 8, line, pen);
        }
        break;
    case BAG_POPDRAWER:  // a folder with its tab
        outline(c, at, 1, 2, 12, 8, pen);
        block(c, at, 1, 0, 5, 1, pen);
        break;
    case BAG_POPFONT:  // a large and a small letter
        block(c, at, 1, 0, 7, 1, pen);
        block(c, at, 3, 0, 5, 8, pen);
        block(c, at, 8, 4, 12, 4, pen);
        block(c, at, 10, 4, 10, 8, pen);
        break;
    case BAG_POPTIME:  // a clock at three
        outline(c, at, 2, 0, 11, 8, pen);
        block(c, at, 6, 2, 6, 4, pen);
        block(c, at, 6, 4, 9, 4, pen);
        break;
    case BAG_POPSCREEN:  // a monitor on its foot
        outline(c, at, 0, 0, 13, 6, pen);
        block(c, at, 4, 8, 9, 8, pen);
        block(c, at, 6, 7, 7, 7, pen);
        break;
    case BAG_POPDATE:  // a calendar's leaf
        outline(c, at, 1, 1, 12, 8, pen);
        block(c, at, 1, 1, 12, 3, pen);
        block(c, at, 3, 0, 4, 0, pen);
        block(c, at, 9, 0, 10, 0, pen);
        block(c, at, 7, 5, 10, 6, pen);
        break;
    case BAG_POPCOLOR:  // three swatches
        for (const i32 from : {0, 5, 10}) {
            block(c, at, from, 1, from + 3, 7, pen);
        }
        break;
    default:  // an arrow to a list
        paint_arrow(c, Rect{at.x0, at.y0, at.x1, at.y1 - 2}, chrome::Arrow::Down, pen);
        block(c, at, 2, 8, 11, 8, pen);
        break;
    }
}

}

bool Button::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "BUTTON_GetClass"}};
    records_.clear();
    covers_ = [](void* ctx, u32 object) {
        const Record* r = owner<Button>(ctx).records_.find(object);
        return r != nullptr && !r->transparent;
    };
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void Button::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Button>(ctx).get_class_body());
}

u32 Button::BUTTON_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "BUTTON_GetClass", get_class_vector, 0,
                                      {},           false,             0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 Button::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Button& self = owner<Button>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    switch (method) {
    case OM_NEW: {
        const u32 made = boopsi.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        if (self.records_.add(made) == nullptr) {
            boopsi.dispose_object(made);
            return 0;
        }
        self.set(made, b.r32(msg + 4));
        return made;
    }
    case OM_SET:
    case OM_UPDATE: {
        const u32 info = b.r32(msg + 8);
        const u32 count =
            boopsi.call_super(cl, object, msg) + self.set(object, b.r32(msg + 4));
        if (count != 0 && self.records_.find(object) != nullptr) {
            self.redraw(b, object, info);
        }
        return count;
    }
    case OM_GET: {
        const Record* r = self.records_.find(object);
        const u32 attr = b.r32(msg + 4);
        u32 value = 0;
        if (r == nullptr) {
            return boopsi.call_super(cl, object, msg);
        }
        switch (attr) {
        case GA_ReadOnly:
            value = r->common.read_only ? 1 : 0;
            break;
        case GA_Text:
            value = b.r32(object + gg_GadgetText);
            break;
        case GA_Image:
            value = b.r32(object + gg_GadgetRender);
            break;
        case BUTTON_PushButton:
            value = r->push ? 1 : 0;
            break;
        case BUTTON_Integer:
            value = static_cast<u32>(r->integer);
            break;
        case BUTTON_AnimImageNumber:
            value = r->image_at;
            break;
        default:
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE: {
        const Record* r = self.records_.find(object);
        const u32 font = r != nullptr ? r->common.font : 0;
        self.records_.remove(object);
        self.gone(object);
        if (font != 0) {
            self.graphics_->close_font(font);
        }
        return boopsi.call_super(cl, object, msg);
    }
    case GM_DOMAIN:
        self.domain(b, cl, object, msg);
        return b.ok() ? 1 : 0;
    case GM_RENDER:
        self.render(b, object, msg);
        return 0;
    case GM_HITTEST: {
        const Record* r = self.records_.find(object);
        return r != nullptr && !r->common.read_only ? GMR_GADGETHIT : 0;
    }
    case GM_GOACTIVE: {
        Record* r = self.records_.find(object);
        const u32 flags = b.r16(object + gg_Flags);
        if (r == nullptr || r->common.read_only || (flags & GFLG_DISABLED) != 0) {
            return GMR_NOREUSE;
        }
        r->was_selected = (flags & GFLG_SELECTED) != 0;
        r->keys = b.r32(msg + gpi_IEvent) == 0;
        if (r->keys) {
            self.redraw(b, object, b.r32(msg + gpi_GInfo));
        } else {
            self.select(b, object, b.r32(msg + gpi_GInfo), !r->push || !r->was_selected);
        }
        return GMR_MEACTIVE;
    }
    case GM_HANDLEINPUT:
        return self.input(b, object, msg);
    case GM_GOINACTIVE: {
        Record* r = self.records_.find(object);
        if (r != nullptr) {
            const bool keys = r->keys;
            r->keys = false;
            const bool selected = (b.r16(object + gg_Flags) & GFLG_SELECTED) != 0;
            if (selected != r->was_selected) {
                self.select(b, object, b.r32(msg + gpi_GInfo), r->was_selected);
            } else if (keys) {
                self.redraw(b, object, b.r32(msg + gpi_GInfo));
            }
        }
        return 0;
    }
    case GM_KEYTEST: {
        const Record* r = self.records_.find(object);
        const u8 typed = key_fold(b.r32(msg + gpkt_VanillaKey) & 0xFF);
        if (r == nullptr || typed == 0) {
            return 0;
        }
        return typed == r->common.key ||
                       typed == key_text(r->text, r->common.underscore).letter()
                   ? GMR_GADGETHIT
                   : 0;
    }
    case GM_KEYGOACTIVE: {
        Record* r = self.records_.find(object);
        const u32 flags = b.r16(object + gg_Flags);
        if (r == nullptr || r->common.read_only || (flags & GFLG_DISABLED) != 0) {
            return GMR_KEYACTIVE;
        }
        r->was_selected = (flags & GFLG_SELECTED) != 0;
        const bool on = !r->push || !r->was_selected;
        self.select(b, object, b.r32(msg + gpi_GInfo), on);
        b.w32(b.r32(msg + gpi_Termination), on ? 1 : 0);
        return GMR_KEYACTIVE | GMR_KEYVERIFY;
    }
    case GM_KEYGOINACTIVE: {
        Record* r = self.records_.find(object);
        if (r == nullptr || (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0) {
            return 0;
        }
        const u32 info = b.r32(msg + gpi_GInfo);
        if (b.r32(msg + gpki_Abort) != 0) {
            self.select(b, object, info, r->was_selected);
        } else {
            self.finish(b, object, msg);
        }
        return 0;
    }
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

void Button::select(Bus& b, u32 object, u32 info, bool on) {
    const u32 flags = b.r16(object + gg_Flags);
    if (((flags & GFLG_SELECTED) != 0) == on) {
        return;
    }
    b.w16(object + gg_Flags, on ? flags | GFLG_SELECTED : flags & ~GFLG_SELECTED);
    redraw(b, object, info);
}

// Let go over the button: a push button stays as it is, and the targets
// hear of it. Returns the state it is in.
u32 Button::finish(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    if (r == nullptr) {
        return 0;
    }
    const u32 info = b.r32(msg + gpi_GInfo);
    const bool on = r->push && !r->was_selected;
    r->was_selected = on;
    select(b, object, info, on);
    if (records_.find(object) == nullptr) {
        return 0;
    }
    const u32 pairs[] = {GA_ID, b.r16(object + gg_GadgetID), GA_Selected, on ? 1u : 0u};
    if (b.ok()) {
        boopsi().notify_attrs(object, pairs, 2, info, 0);
    }
    return on ? 1 : 0;
}

u32 Button::input(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 kind = b.r8(event + ie_Class);
    const u32 code = b.r16(event + ie_Code);
    if (r == nullptr || !b.ok()) {
        return GMR_NOREUSE;
    }
    const auto done = [&] {
        const u32 state = finish(b, object, msg);
        b.w32(b.r32(msg + gpi_Termination), state);
        return GMR_NOREUSE | GMR_VERIFY;
    };
    const bool pressed = !r->push || !r->was_selected;
    if (kind == IECLASS_RAWKEY && r->keys) {
        switch (code) {
        case kRawSpace:
        case kRawReturn:
        case kRawEnter:
            select(b, object, info, pressed);
            return GMR_MEACTIVE;
        case kRawSpace | IECODE_UP_PREFIX:
        case kRawReturn | IECODE_UP_PREFIX:
        case kRawEnter | IECODE_UP_PREFIX:
            // The key that made the button active may still be held.
            return ((b.r16(object + gg_Flags) & GFLG_SELECTED) != 0) != r->was_selected
                       ? done()
                       : GMR_MEACTIVE;
        case kRawTab:
            return (b.r16(event + ie_Qualifier) & kShift) != 0 ? GMR_NOREUSE | GMR_PREVACTIVE
                                                               : GMR_NOREUSE | GMR_NEXTACTIVE;
        case kRawEscape:
            return GMR_NOREUSE;
        default:
            return GMR_MEACTIVE;
        }
    }
    if (kind != IECLASS_RAWMOUSE) {
        return GMR_MEACTIVE;
    }
    if (code == IECODE_RBUTTON || (r->keys && code == IECODE_LBUTTON)) {
        return GMR_REUSE;
    }
    if (r->keys) {
        return GMR_MEACTIVE;
    }
    const Rect box = gadget_box(b, object, info);
    const i32 x = word(b, msg + gpi_MouseX);
    const i32 y = word(b, msg + gpi_MouseY);
    const bool over = x >= 0 && y >= 0 && x < width_of(box) && y < height_of(box);
    if (code == (IECODE_LBUTTON | IECODE_UP_PREFIX)) {
        // GM_GOINACTIVE puts back the look of one let go beside it.
        return over ? done() : GMR_NOREUSE;
    }
    select(b, object, info, over ? pressed : r->was_selected);
    return GMR_MEACTIVE;
}

u32 Button::set(u32 object, u32 list) {
    Bus b(*machine_);
    u32 count = 0;
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        Chars text;
        if ((t.tag == GA_Text || t.tag == BUTTON_DomainString) && !read_text(b, t.data, text)) {
            break;
        }
        Record* r = records_.find(object);
        if (r == nullptr) {
            break;
        }
        switch (t.tag) {
        case GA_Text:
            r->text = std::move(text);
            r->has_integer = false;
            break;
        case BUTTON_DomainString:
            r->domain_text = std::move(text);
            break;
        case BUTTON_VarArgs:
            r->args = t.data;
            break;
        case BUTTON_Integer:
            r->integer = static_cast<i32>(t.data);
            r->has_integer = true;
            break;
        case BUTTON_BitMap:
            r->bitmap = t.data;
            break;
        case BUTTON_AutoButton:
            r->mark = t.data;
            break;
        case BUTTON_PushButton:
            r->push = t.data != 0;
            break;
        case BUTTON_Transparent:
            r->transparent = t.data != 0;
            break;
        case BUTTON_TextPadding:
            r->padded = t.data != 0;
            break;
        case BUTTON_BevelStyle:
            r->bevel = t.data;
            break;
        case BUTTON_Justification:
            r->justification = t.data;
            break;
        case BUTTON_TextPen:
            r->text_pen = pen_value(t.data);
            break;
        case BUTTON_BackgroundPen:
            r->ground_pen = pen_value(t.data);
            break;
        case BUTTON_FillTextPen:
            r->fill_text_pen = pen_value(t.data);
            break;
        case BUTTON_FillPen:
            r->fill_pen = pen_value(t.data);
            break;
        case BUTTON_AnimButton:
            r->anim = t.data != 0;
            break;
        case BUTTON_AnimImages:
            r->images = t.data;
            break;
        case BUTTON_SelAnimImages:
            r->selected_images = t.data;
            break;
        case BUTTON_MaxAnimImages:
            r->image_count = t.data;
            break;
        case BUTTON_AnimImageNumber:
            r->image_at = t.data;
            break;
        case BUTTON_AddAnimImageNumber:
            r->image_at = r->image_count != 0
                              ? static_cast<u32>((u64{r->image_at} + t.data) % r->image_count)
                              : 0;
            break;
        case BUTTON_SubAnimImageNumber:
            r->image_at =
                r->image_count != 0
                    ? static_cast<u32>((u64{r->image_at % r->image_count} + r->image_count -
                                        t.data % r->image_count) %
                                       r->image_count)
                    : 0;
            break;
        default:
            --count;
            if (r->common.set(t.tag, t.data, font)) {
                ++count;
            }
            break;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    return count;
}

// What the button says, formatted with BUTTON_VarArgs.
Chars Button::label(Bus& b, const Record& r) {
    Chars said;
    if (r.has_integer) {
        u8 digits[11];
        u32 at = sizeof digits;
        u32 left = r.integer < 0 ? 0u - static_cast<u32>(r.integer) : static_cast<u32>(r.integer);
        do {
            digits[--at] = static_cast<u8>('0' + left % 10);
            left /= 10;
        } while (left != 0);
        if (r.integer < 0) {
            digits[--at] = '-';
        }
        (void)said.copy(digits + at, sizeof digits - at);
        return said;
    }
    if (r.args == 0 || r.text.empty()) {
        return r.text;
    }
    const u32 bytes = r.text.size() + 1;
    const u32 format = exec_->alloc_mem(bytes, MEMF_PUBLIC);
    if (format == 0) {
        return r.text;
    }
    for (u32 i = 0; i < r.text.size(); ++i) {
        b.w8(format + i, r.text[i]);
    }
    b.w8(format + bytes - 1, 0);
    NothrowArray<u8> out;
    u32 args = r.args;
    struct Take {
        NothrowArray<u8>& out;
        bool put(u32 c) {
            return out.push_back(static_cast<u8>(c)) && out.size() < kMostText;
        }
    } take{out};
    exec_->format_text(b, format, args, FormatSink(take));
    exec_->free_mem(format, bytes);
    (void)said.copy(out.begin(), out.size());
    return said;
}

u32 Button::image_of(Bus& b, u32 object, const Record& r, bool selected) {
    if (r.anim && r.images != 0 && r.image_at < r.image_count) {
        const u32 list = selected && r.selected_images != 0 ? r.selected_images : r.images;
        return b.r32(list + r.image_at * 4);
    }
    if ((b.r16(object + gg_Flags) & GFLG_GADGIMAGE) == 0) {
        return 0;
    }
    const u32 other = selected ? b.r32(object + gg_SelectRender) : 0;
    return other != 0 ? other : b.r32(object + gg_GadgetRender);
}

void Button::domain(Bus& b, u32 cl, u32 object, u32 msg) {
    Record r;
    u32 image = 0;
    if (object != cl) {
        if (const Record* found = records_.find(object); found != nullptr) {
            r = *found;
        }
        image = image_of(b, object, r, false);
    } else {
        // Asked of the class, for the attributes of a button to be made.
        for (Tags t(b, b.r32(msg + gpd_Attrs)); t.next();) {
            if (t.tag == GA_Text && !read_text(b, t.data, r.text)) {
                break;
            }
            image = t.tag == GA_Image ? t.data : image;
        }
    }
    const u32 info = b.r32(msg + gpi_GInfo);
    u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    if (draw_info == 0) {
        draw_info = tags::data(b, GA_DrawInfo, b.r32(msg + gpd_Attrs), 0);
    }
    const sombrero::Font font = font_of(b, *graphics_, r.common.font, draw_info);
    const auto measure = [&](const Chars& chars) {
        const KeyText shown = key_text(chars, r.common.underscore);
        return static_cast<i32>(graphics_->text_width(font.id, shown.chars.data(),
                                                      shown.chars.size()));
    };
    const Edges edges = frame_edges(bevel_frame(r.bevel));
    i32 width = std::max(measure(label(b, r)), measure(r.domain_text));
    i32 height = font.height;
    if (r.padded) {
        width += 2 * static_cast<i32>(graphics_->font_metrics(font.id).x_size);
    }
    if (image != 0) {
        width = std::max(width, word(b, image + ig_Width));
        height = std::max(height, word(b, image + ig_Height));
        // A button of an image alone is no wider than it needs to be.
        if (r.text.empty() && r.domain_text.empty() && !r.has_integer) {
            height = word(b, image + ig_Height);
        }
    }
    if (r.bitmap != 0) {
        width = std::max(width, static_cast<i32>(b.r16(r.bitmap + bm_BytesPerRow)) * 8);
        height = std::max(height, static_cast<i32>(b.r16(r.bitmap + bm_Rows)));
    }
    if (r.mark != 0) {
        width = std::max(width, kMarkWidth);
        height = std::max(height, kMarkHeight);
    }
    width += edges.left + edges.right + 2 * kPadX;
    height += edges.top + edges.bottom + 2 * kPadY;
    if (b.r32(msg + gpd_Which) == GDOMAIN_MAXIMUM) {
        width = sombrero::kNoLimit;
        height = sombrero::kNoLimit;
    }
    b.w32(msg + gpd_Domain, 0);
    b.w16(msg + gpd_Domain + 4, static_cast<u32>(std::min(width, sombrero::kNoLimit)));
    b.w16(msg + gpd_Domain + 6, static_cast<u32>(std::min(height, sombrero::kNoLimit)));
}

void Button::render(Bus& b, u32 object, u32 msg) {
    const Record* found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record r = *found;
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const u32 flags = b.r16(object + gg_Flags);
    const Rect box = gadget_box(b, object, info);
    const sombrero::State state{(flags & GFLG_SELECTED) != 0, (flags & GFLG_DISABLED) != 0, false};
    const u32 image = image_of(b, object, r, state.pressed);
    const Chars chars = label(b, r);
    const sombrero::Font font = font_of(b, *graphics_, r.common.font, draw_info);
    if (!b.ok() || box.x0 > box.x1 || box.y0 > box.y1) {
        return;
    }
    const Edges edges = frame_edges(bevel_frame(r.bevel));
    const Rect room = inside(box, edges);
    {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (!painter.ok()) {
            return;
        }
        const Canvas& canvas = painter.canvas();
        const i32 ground = state.pressed ? r.fill_pen : r.ground_pen;
        paint_frame(canvas, bevel_frame(r.bevel), box, state, !r.transparent,
                    ground >= 0 ? ground : sombrero::kSkinFill);
        if (r.bevel == BVS_NONE && !r.transparent) {
            paint_fill(canvas, box,
                       ground >= 0 ? static_cast<u8>(ground)
                                   : pen_of(canvas, state.pressed ? sombrero::Role::Selected
                                                                  : sombrero::Role::Ground));
        }
        const i32 own = state.pressed ? r.fill_text_pen : r.text_pen;
        const u8 pen = own >= 0 && !state.disabled ? static_cast<u8>(own)
                       : r.bevel == BVS_NONE && state.pressed
                           ? pen_of(canvas, sombrero::Role::SelectedText)
                           : text_pen(canvas, state);
        if (r.mark != 0) {
            paint_mark(canvas, room, r.mark, pen);
        } else if (image == 0 && r.bitmap == 0) {
            const KeyText shown = key_text(chars, r.common.underscore);
            const sombrero::Align align = r.justification == BCJ_LEFT    ? sombrero::Align::Start
                                          : r.justification == BCJ_RIGHT ? sombrero::Align::End
                                                                         : sombrero::Align::Centre;
            paint_text(canvas, font, inside(room, Edges{kPadX, 0, kPadX, 0}), shown.text(), align,
                       pen);
        }
        if (r.keys) {
            paint_frame(canvas, sombrero::Frame::Focus, inside(room, Edges{1, 1, 1, 1}), {}, false);
        }
    }
    const auto centred = [](i32 from, i32 to, i32 size) { return from + (to - from + 1 - size) / 2; };
    if (r.bitmap != 0 && r.mark == 0) {
        const i32 width = std::min(static_cast<i32>(b.r16(r.bitmap + bm_BytesPerRow)) * 8,
                                   width_of(room));
        const i32 height =
            std::min(static_cast<i32>(b.r16(r.bitmap + bm_Rows)), height_of(room));
        if (width > 0 && height > 0 && b.ok()) {
            graphics_->blt_bitmap_rastport(r.bitmap, 0, 0, rp, centred(room.x0, room.x1, width),
                                           centred(room.y0, room.y1, height), width, height, 0xC0);
        }
    } else if (image != 0 && r.mark == 0) {
        const u32 look = state.disabled ? IDS_DISABLED
                         : state.pressed ? IDS_SELECTED
                                         : IDS_NORMAL;
        const i32 x = centred(room.x0, room.x1, word(b, image + ig_Width));
        const i32 y = centred(room.y0, room.y1, word(b, image + ig_Height));
        intuition_->draw_image_state(rp, image, x - word(b, image + ig_LeftEdge),
                                     y - word(b, image + ig_TopEdge), look, draw_info);
    }
    if (state.disabled && records_.find(object) != nullptr) {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (painter.ok() && (!themed(painter.canvas()) || image != 0 || r.bitmap != 0)) {
            paint_ghost(painter.canvas(), room);
        }
    }
}

}
