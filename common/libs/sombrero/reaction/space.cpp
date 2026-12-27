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

#include "space.hpp"

#include "../../graphics/graphics.hpp"
#include "../../input_device/input_device.hpp"
#include "../../intuition/intuition.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Edges;

namespace {

// The IBox SPACE_AreaBox and SPACE_RenderBox point at, in the instance data.
constexpr u32 kAreaBytes = 8;

}

bool Space::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", kAreaBytes, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "SPACE_GetClass"}};
    records_.clear();
    covers_ = [](void* ctx, u32 object) {
        const Record* r = owner<Space>(ctx).records_.find(object);
        return r != nullptr && !r->transparent;
    };
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void Space::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Space>(ctx).get_class_body());
}

u32 Space::SPACE_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "SPACE_GetClass", get_class_vector, 0,
                                      {},           false,            0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 Space::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Space& self = owner<Space>(ctx);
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
        u32 count = boopsi.call_super(cl, object, msg);
        if (self.records_.find(object) == nullptr) {
            return count;
        }
        count += self.set(object, b.r32(msg + 4));
        if (method == OM_UPDATE && count != 0 && self.records_.find(object) != nullptr) {
            self.redraw(b, object, info);
        }
        return count;
    }
    case OM_GET: {
        u32 value = 0;
        if (!self.get(b, cl, object, b.r32(msg + 4), value)) {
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
    case GM_DOMAIN: {
        const Record* r = object != cl ? self.records_.find(object) : nullptr;
        const Record plain{};
        const Record& use = r != nullptr ? *r : plain;
        const Edges edges = frame_edges(bevel_frame(use.bevel));
        const bool most = b.r32(msg + gpd_Which) == GDOMAIN_MAXIMUM;
        b.w32(msg + gpd_Domain, 0);
        b.w16(msg + gpd_Domain + 4,
              static_cast<u32>(most ? sombrero::kNoLimit
                                    : use.least_width + edges.left + edges.right));
        b.w16(msg + gpd_Domain + 6,
              static_cast<u32>(most ? sombrero::kNoLimit
                                    : use.least_height + edges.top + edges.bottom));
        return b.ok() ? 1 : 0;
    }
    case GM_RENDER:
        self.render(b, object, msg);
        return 0;
    case GM_HITTEST: {
        const Record* r = self.records_.find(object);
        const bool heard =
            (b.r16(object + gg_Activation) & (GACT_RELVERIFY | GACT_IMMEDIATE)) != 0;
        if (r == nullptr || r->common.read_only) {
            return 0;
        }
        return heard || self.attr_of(object, ICA_TARGET) != 0 ? GMR_GADGETHIT : 0;
    }
    case GM_GOACTIVE:
        boopsi.call_super(cl, object, msg);
        if (b.r32(msg + gpi_IEvent) == 0 || self.records_.find(object) == nullptr) {
            return GMR_NOREUSE;
        }
        self.notify(b, object, msg, true);
        return GMR_MEACTIVE;
    case GM_HANDLEINPUT: {
        const u32 event = b.r32(msg + gpi_IEvent);
        const u32 kind = b.r8(event + ie_Class);
        const u32 code = b.r16(event + ie_Code);
        if (!b.ok()) {
            return GMR_NOREUSE;
        }
        if (kind != IECLASS_RAWMOUSE) {
            return GMR_MEACTIVE;
        }
        if (code == IECODE_RBUTTON) {
            return GMR_REUSE;
        }
        const bool released = code == (IECODE_LBUTTON | IECODE_UP_PREFIX);
        self.notify(b, object, msg, !released);
        if (!released) {
            return GMR_MEACTIVE;
        }
        b.w32(b.r32(msg + gpi_Termination), 0);
        return GMR_NOREUSE | GMR_VERIFY;
    }
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 Space::set(u32 object, u32 list) {
    Bus b(*machine_);
    u32 count = 0;
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        Record* r = records_.find(object);
        if (r == nullptr) {
            break;
        }
        switch (t.tag) {
        case SPACE_MinWidth:
            r->least_width = static_cast<i32>(t.data & 0x7FFF);
            break;
        case SPACE_MinHeight:
            r->least_height = static_cast<i32>(t.data & 0x7FFF);
            break;
        case SPACE_Transparent:
            r->transparent = t.data != 0;
            break;
        case SPACE_RenderHook:
            r->hook = t.data;
            break;
        case SPACE_BevelStyle:
            r->bevel = t.data;
            break;
        default:
            r->common.set(t.tag, t.data, font);
            --count;
            break;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    return count;
}

bool Space::get(Bus& b, u32 cl, u32 object, u32 attr, u32& value) {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return false;
    }
    switch (attr) {
    case SPACE_AreaBox:
    case SPACE_RenderBox: {
        const Rect box = inside(gadget_box(b, object, 0), bevel_frame(r->bevel));
        const u32 area = object + b.r16(cl + cl_InstOffset);
        b.w16(area, static_cast<u32>(box.x0));
        b.w16(area + 2, static_cast<u32>(box.y0));
        b.w16(area + 4, static_cast<u32>(std::max(0, width_of(box))));
        b.w16(area + 6, static_cast<u32>(std::max(0, height_of(box))));
        value = area;
        return true;
    }
    case GA_ReadOnly:
        value = r->common.read_only ? 1 : 0;
        return true;
    case SPACE_MinWidth:
        value = static_cast<u32>(r->least_width);
        return true;
    case SPACE_MinHeight:
        value = static_cast<u32>(r->least_height);
        return true;
    case SPACE_Transparent:
        value = r->transparent ? 1 : 0;
        return true;
    case SPACE_RenderHook:
        value = r->hook;
        return true;
    case SPACE_BevelStyle:
        value = r->bevel;
        return true;
    default:
        return false;
    }
}

void Space::render(Bus& b, u32 object, u32 msg) {
    const Record* found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record r = *found;
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const Rect box = gadget_box(b, object, info);
    const bool disabled = (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0;
    if (!b.ok() || box.x0 > box.x1 || box.y0 > box.y1) {
        return;
    }
    {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (painter.ok()) {
            const sombrero::Canvas& canvas = painter.canvas();
            const Rect area = inside(box, bevel_frame(r.bevel));
            paint_frame(canvas, bevel_frame(r.bevel), box, {}, false);
            if (!r.transparent) {
                paint_fill(canvas, area, pen_of(canvas, sombrero::Role::Ground));
            }
        }
    }
    if (r.hook != 0) {
        call_hook(boopsi(), r.hook, object, msg);
    }
    if (disabled && records_.find(object) != nullptr) {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (painter.ok()) {
            paint_ghost(painter.canvas(), box);
        }
    }
}

void Space::notify(Bus& b, u32 object, u32 msg, bool interim) {
    const u32 pairs[] = {SPACE_MouseX, static_cast<u32>(word(b, msg + gpi_MouseX)), SPACE_MouseY,
                         static_cast<u32>(word(b, msg + gpi_MouseY))};
    if (b.ok()) {
        boopsi().notify_attrs(object, pairs, 2, b.r32(msg + gpi_GInfo),
                              interim ? OPUF_INTERIM : 0);
    }
}

}
