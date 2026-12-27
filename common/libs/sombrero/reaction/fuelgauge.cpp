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

#include "fuelgauge.hpp"

#include "../../graphics/graphics.hpp"
#include "../../intuition/intuition.hpp"
#include "../core/entry.hpp"
#include "../core/gauge.hpp"
#include "reaction_ndk.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Edges;
using sombrero::Frame;

namespace {

constexpr i32 kPadY = 2;
constexpr i32 kLeastLength = 40;  // along the way it fills

i32 short_of(u32 data) { return static_cast<__INT16_TYPE__>(data); }

}

bool FuelGauge::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "FUELGAUGE_GetClass"}};
    records_.clear();
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void FuelGauge::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<FuelGauge>(ctx).get_class_body());
}

u32 FuelGauge::FUELGAUGE_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "FUELGAUGE_GetClass", get_class_vector, 0,
                                      {},           false,                0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 FuelGauge::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    FuelGauge& self = owner<FuelGauge>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    if (method == OM_NEW) {
        const u32 made = boopsi.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        if (self.records_.add(made) == nullptr) {
            boopsi.dispose_object(made);
            return 0;
        }
        self.set(b, made, b.r32(msg + 4));
        return made;
    }
    if (method == GM_DOMAIN) {
        self.domain(b, cl, object, msg);
        return b.ok() ? 1 : 0;
    }
    const Record* const r = self.records_.find(object);
    if (r == nullptr) {
        return boopsi.call_super(cl, object, msg);
    }
    switch (method) {
    case OM_SET:
    case OM_UPDATE: {
        const u32 info = b.r32(msg + 8);
        u32 count = boopsi.call_super(cl, object, msg);
        if (self.records_.find(object) == nullptr) {
            return count;
        }
        count += self.set(b, object, b.r32(msg + 4));
        if (count != 0 && self.records_.find(object) != nullptr) {
            self.redraw(b, object, info);
        }
        return count;
    }
    case OM_GET: {
        u32 value = 0;
        if (!self.get(b, object, b.r32(msg + 4), value)) {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE: {
        const u32 font = r->common.font;
        self.records_.remove(object);
        self.gone(object);
        if (font != 0) {
            self.graphics_->close_font(font);
        }
        return boopsi.call_super(cl, object, msg);
    }
    case GM_RENDER:
        self.render(b, object, msg);
        return 0;
    case GM_GOACTIVE:
    case GM_HANDLEINPUT:
        return GMR_NOREUSE;
    case GM_HITTEST:
    case GM_GOINACTIVE:
    case GM_KEYTEST:
    case GM_KEYGOACTIVE:
    case GM_KEYGOINACTIVE:
        return 0;
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 FuelGauge::set(Bus& b, u32 object, u32 list) {
    u32 count = 0;
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        Chars text;
        if (t.tag == GA_Text && !read_text(b, t.data, text)) {
            break;
        }
        Record* r = records_.find(object);
        if (r == nullptr) {
            break;
        }
        switch (t.tag) {
        case GA_Text:
            r->text = std::move(text);
            break;
        case FUELGAUGE_VarArgs:
            r->args = t.data;
            break;
        case FUELGAUGE_Min:
            r->least = static_cast<i32>(t.data);
            break;
        case FUELGAUGE_Max:
            r->most = static_cast<i32>(t.data);
            break;
        case FUELGAUGE_Level:
            r->level = static_cast<i32>(t.data);
            break;
        case FUELGAUGE_Orientation:
            r->upright = (t.data & 0xFFFF) == FGORIENT_VERT;
            break;
        case FUELGAUGE_Percent:
            r->percent = t.data != 0;
            break;
        case FUELGAUGE_Ticks:
            r->ticks = static_cast<u32>(std::max(0, short_of(t.data)));
            break;
        case FUELGAUGE_ShortTicks:
            r->half_ticks = t.data != 0;
            break;
        case FUELGAUGE_TickSize:
            r->tick_size = std::max(0, short_of(t.data));
            break;
        case FUELGAUGE_TickPen:
            r->tick_pen = pen_value(t.data);
            break;
        case FUELGAUGE_PercentPen:
            r->text_pen = pen_value(t.data);
            break;
        case FUELGAUGE_FillPen:
            r->fill_pen = pen_value(t.data);
            break;
        case FUELGAUGE_EmptyPen:
            r->empty_pen = pen_value(t.data);
            break;
        case FUELGAUGE_Justification:
            r->centred = t.data == FGJ_CENTER;
            break;
        default:
            if (!r->common.set(b, t, font)) {
                --count;
            }
            break;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    return count;
}

bool FuelGauge::get(Bus& b, u32 object, u32 attr, u32& value) {
    const Record* const found = records_.find(object);
    if (found == nullptr) {
        return false;
    }
    const Record& r = *found;
    switch (attr) {
    case GA_Text:
        value = b.r32(object + gg_GadgetText);
        return true;
    case GA_TextAttr:
        value = r.common.text_attr;
        return true;
    case FUELGAUGE_Min:
        value = static_cast<u32>(r.least);
        return true;
    case FUELGAUGE_Max:
        value = static_cast<u32>(r.most);
        return true;
    case FUELGAUGE_Level:
        value = static_cast<u32>(r.level);
        return true;
    case FUELGAUGE_Percent:
        value = r.percent ? 1 : 0;
        return true;
    case FUELGAUGE_Orientation:
        value = r.upright ? FGORIENT_VERT : 0;
        return true;
    case FUELGAUGE_Ticks:
        value = r.ticks;
        return true;
    case FUELGAUGE_ShortTicks:
        value = r.half_ticks ? 1 : 0;
        return true;
    case FUELGAUGE_TickSize:
        value = static_cast<u32>(r.tick_size);
        return true;
    default:
        return false;
    }
}

void FuelGauge::domain(Bus& b, u32 cl, u32 object, u32 msg) {
    const Record* r = object != cl ? records_.find(object) : nullptr;
    const u32 list = b.r32(msg + gpd_Attrs);
    const bool upright =
        r != nullptr ? r->upright : tags::data(b, FUELGAUGE_Orientation, list, 0) == FGORIENT_VERT;
    const sombrero::Font font =
        font_of(b, *graphics_, r != nullptr ? r->common.font : 0, domain_draw_info(b, msg));
    const Edges edges = frame_edges(Frame::Display);
    static constexpr u8 kWidest[] = {'1', '0', '0', '%'};
    const i32 text = static_cast<i32>(graphics_->text_width(font.id, kWidest, sizeof kWidest));
    const i32 across = text + 4;
    const i32 height = font.height + 2 * kPadY;
    put_domain(b, msg, (upright ? across : std::max(across, kLeastLength)) + edges.left + edges.right,
               (upright ? std::max(height, kLeastLength) : height) + edges.top + edges.bottom);
}

void FuelGauge::render(Bus& b, u32 object, u32 msg) {
    const Record* const found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record r = *found;
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const Rect box = gadget_box(b, object, info);
    const bool disabled = (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0;
    const sombrero::Font font = font_of(b, *graphics_, r.common.font, draw_info);
    sombrero::Gauge gauge;
    gauge.least = r.least;
    gauge.most = r.most;
    gauge.level = r.level;
    gauge.upright = r.upright;
    gauge.ticks = r.tick_size != 0 ? r.ticks : 0;
    gauge.half_ticks = r.half_ticks;
    gauge.tick_size = r.tick_size;
    gauge.tick_pen = r.tick_pen;
    gauge.text_pen = r.text_pen;
    gauge.fill_pen = r.fill_pen;
    gauge.empty_pen = r.empty_pen;
    sombrero::Digits digits = sombrero::digits_of(static_cast<i32>(gauge.percent()));
    digits.chars[digits.length++] = '%';
    // The text may be laid out with the program's own arguments.
    const Chars said = r.percent ? Chars{} : formatted(b, *exec_, r.text, r.args);
    if (!b.ok() || box.x0 > box.x1 || box.y0 > box.y1) {
        return;
    }
    Painter painter(b, *intuition_, *graphics_, rp, draw_info);
    if (!painter.ok()) {
        return;
    }
    gauge.paint(painter.canvas(), font, box,
                r.percent ? sombrero::Text{digits.chars, digits.length, -1}
                          : sombrero::Text{said.data(), said.size(), -1},
                r.percent || r.centred ? sombrero::Align::Centre : sombrero::Align::Start);
    if (disabled) {
        paint_ghost(painter.canvas(), inside(box, Frame::Display));
    }
}

}
