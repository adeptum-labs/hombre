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

#include "clicktab.hpp"

#include "../../boopsi/boopsi.hpp"
#include "../../chrome/chrome.hpp"
#include "../../chrome/chrome_amiga.hpp"
#include "../../chrome/chrome_skins.hpp"
#include "../../chrome/sysimage.hpp"
#include "../../graphics/graphics.hpp"
#include "../../input_device/input_device.hpp"
#include "../../intuition/intuition.hpp"

#include "layout.hpp"

#include <algorithm>
#include <iterator>

namespace hombre {

using namespace ndk;
using native::Bus;
using reaction::word;

namespace lvo = clicktab_lvo;

namespace {

constexpr u32 kTagUser = 0x80000000;

// The clicktab node attributes.
constexpr u32 kTnaDummy = kTagUser + 0x010000;
constexpr u32 kTnaUserData = kTnaDummy + 1;
constexpr u32 kTnaImage = kTnaDummy + 5;
constexpr u32 kTnaSelImage = kTnaDummy + 6;
constexpr u32 kTnaText = kTnaDummy + 7;
constexpr u32 kTnaNumber = kTnaDummy + 8;
constexpr u32 kTnaTextPen = kTnaDummy + 9;
constexpr u32 kTnaDisabled = kTnaDummy + 10;

// The clicktab attributes.
constexpr u32 kClickTabDummy = kTagUser + 0x5000000 + 0x27000;
constexpr u32 kClickTabLabels = kClickTabDummy + 1;
constexpr u32 kClickTabCurrent = kClickTabDummy + 2;
constexpr u32 kClickTabCurrentNode = kClickTabDummy + 3;
constexpr u32 kClickTabPageGroup = kClickTabDummy + 5;
constexpr u32 kClickTabPageGroupBorder = kClickTabDummy + 11;

// PAGE_Current of a page object: PAGE_Dummy of layout.gadget, three on.
constexpr u32 kPageDummy = kTagUser + 0x5000000 + 0x7000 + 0x200;
constexpr u32 kPageCurrent = kPageDummy + 3;

constexpr u32 kGmDomain = 7;
constexpr u32 kGDomainMaximum = 2;
constexpr i32 kDomainMost = 0x7FFF;
constexpr u32 kGmKeyTest = 8;
constexpr u32 kGmKeyGoActive = 9;
constexpr u32 kGmKeyGoInactive = 10;
constexpr u32 kGmrKeyActive = 1u << 4;
constexpr u32 kGmrKeyVerify = 1u << 5;

// The instance data of the class, after gadgetclass's ExtGadget.
constexpr u32 kDataOffset = ExtGadget_SIZEOF;
constexpr u32 kCtLabels = 0;
constexpr u32 kCtCurrentNode = 4;
constexpr u32 kCtCurrent = 8;
constexpr u32 kCtPageGroup = 12;
constexpr u32 kCtPageBorder = 16;
constexpr u32 kCtTextAttr = 20;
constexpr u32 kCtGaText = 24;
constexpr u32 kCtFont = 28;
constexpr u32 kCtFontOwned = 32;
constexpr u32 kCtPressed = 36;
constexpr u32 kCtKeyTab = 40;
constexpr u32 kCtPageActive = 44;

// The private node, after struct Node.
constexpr u32 kCtnText = 16;
constexpr u32 kCtnImage = 20;
constexpr u32 kCtnSelImage = 24;
constexpr u32 kCtnUserData = 28;
constexpr u32 kCtnNumber = 32;
constexpr u32 kCtnDisabled = 34;
constexpr u32 kCtnTextPen = 36;
constexpr u32 kCtnMagic = 40;
constexpr u32 kNodeMagic = 0x43544E31;
constexpr u32 kImageWidth = 4;
constexpr u32 kImageHeight = 6;

constexpr i32 kTabStrip = 3;
constexpr i32 kTabDrop = 2;
constexpr i32 kTabPad = 8;
constexpr i32 kTabIndent = 4;
constexpr i32 kTabGap = 2;
constexpr i32 kMinTabWidth = 6;
// Between a page's border and the page.
constexpr i32 kPageEdge = 4;
constexpr u32 kMaxNodeWalk = ClickTab::kMaxTabs;

u32 mask_pen(u32 pen, u32 depth) {
    return depth >= 8 ? pen : pen & ((1u << depth) - 1);
}

void fill(const chrome::Surface& surface, i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
    if (x0 <= x1 && y0 <= y1) {
        surface.fill(surface.ctx, Rect{x0, y0, x1, y1}, pen);
    }
}

}

bool ClickTab::init(m68k::Machine& m, Exec& exec, Intuition& intuition, Graphics& graphics) {
    return init(reaction::Host{m, exec, intuition, graphics});
}

bool ClickTab::init(const reaction::Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", kInstBytes, dispatch}};
    static constexpr NativeVector kFunctions[] = {
        {get_class_vector, "CLICKTAB_GetClass"},
        {alloc_node_vector, "AllocClickTabNodeA"},
        {free_node_vector, "FreeClickTabNode"},
        {set_node_attrs_vector, "SetClickTabNodeAttrsA"},
        {get_node_attrs_vector, "GetClickTabNodeAttrsA"},
    };
    drawing_.clear();
    return offer(host, kLeaf, kDir, kClasses,
                 std::size(kClasses), kFunctions, std::size(kFunctions));
}

void ClickTab::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<ClickTab>(ctx).get_class_body());
}

void ClickTab::alloc_node_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<ClickTab>(ctx).alloc_node_body(m.cpu.a[0]));
}

void ClickTab::free_node_vector(void* ctx, m68k::Machine& m) {
    owner<ClickTab>(ctx).free_node_body(m.cpu.a[0]);
}

void ClickTab::set_node_attrs_vector(void* ctx, m68k::Machine& m) {
    owner<ClickTab>(ctx).set_node_attrs_body(m.cpu.a[0], m.cpu.a[1]);
}

void ClickTab::get_node_attrs_vector(void* ctx, m68k::Machine& m) {
    owner<ClickTab>(ctx).get_node_attrs_body(m.cpu.a[0], m.cpu.a[1]);
}

u32 ClickTab::CLICKTAB_GetClass() {
    static constexpr FunctionDef kDef{lvo::CLICKTAB_GetClass, "CLICKTAB_GetClass", get_class_vector, 0,
                                      {}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 ClickTab::get_class_body() const { return class_ptr(); }

u32 ClickTab::AllocClickTabNodeA(u32 tags) {
    static constexpr FunctionDef kDef{lvo::AllocClickTabNodeA, "AllocClickTabNodeA", alloc_node_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {tags}, result) ? result : alloc_node_body(tags);
}

u32 ClickTab::alloc_node_body(u32 tags) {
    if (exec_ == nullptr || machine_ == nullptr) {
        return 0;
    }
    const u32 node = exec_->alloc_mem(kNodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (node == 0) {
        return 0;
    }
    Bus b(*machine_);
    b.w32(node + kCtnMagic, kNodeMagic);
    b.w8(node + LN_TYPE, 0);
    set_node_attrs_body(node, tags);
    if (!b.ok()) {
        exec_->free_mem(node, kNodeBytes);
        return 0;
    }
    return node;
}

void ClickTab::FreeClickTabNode(u32 node) {
    static constexpr FunctionDef kDef{lvo::FreeClickTabNode, "FreeClickTabNode", free_node_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node}, result)) {
        free_node_body(node);
    }
}

void ClickTab::free_node_body(u32 node) {
    if (exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    if (!node_ok(b, node)) {
        return;
    }
    b.w32(node + kCtnMagic, 0);
    if (b.ok()) {
        exec_->free_mem(node, kNodeBytes);
    }
}

void ClickTab::SetClickTabNodeAttrsA(u32 node, u32 tags) {
    static constexpr FunctionDef kDef{lvo::SetClickTabNodeAttrsA, "SetClickTabNodeAttrsA", set_node_attrs_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, tags}, result)) {
        set_node_attrs_body(node, tags);
    }
}

void ClickTab::set_node_attrs_body(u32 node, u32 tags) {
    if (machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    if (!node_ok(b, node)) {
        return;
    }
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0 || !b.ok()) {
            return;
        }
        const u32 tag = b.r32(item);
        const u32 data = b.r32(item + 4);
        switch (tag) {
        case kTnaText:
            b.w32(node + kCtnText, data);
            break;
        case kTnaNumber:
            b.w16(node + kCtnNumber, data & 0xFFFF);
            break;
        case kTnaDisabled:
            b.w16(node + kCtnDisabled, data != 0 ? 1 : 0);
            break;
        case kTnaImage:
            b.w32(node + kCtnImage, data);
            break;
        case kTnaSelImage:
            b.w32(node + kCtnSelImage, data);
            break;
        case kTnaUserData:
            b.w32(node + kCtnUserData, data);
            break;
        case kTnaTextPen:
            b.w16(node + kCtnTextPen, data & 0xFF);
            break;
        default:
            break;
        }
    }
}

void ClickTab::GetClickTabNodeAttrsA(u32 node, u32 tags) {
    static constexpr FunctionDef kDef{lvo::GetClickTabNodeAttrsA, "GetClickTabNodeAttrsA", get_node_attrs_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, tags}, result)) {
        get_node_attrs_body(node, tags);
    }
}

void ClickTab::get_node_attrs_body(u32 node, u32 tags) {
    if (machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    if (!node_ok(b, node)) {
        return;
    }
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0 || !b.ok()) {
            return;
        }
        const u32 tag = b.r32(item);
        const u32 out = b.r32(item + 4);
        switch (tag) {
        case kTnaText:
            b.w32(out, b.r32(node + kCtnText));
            break;
        case kTnaNumber:
            b.w32(out, b.r16(node + kCtnNumber));
            break;
        case kTnaDisabled:
            b.w32(out, b.r16(node + kCtnDisabled) != 0 ? 1u : 0u);
            break;
        case kTnaImage:
            b.w32(out, b.r32(node + kCtnImage));
            break;
        case kTnaSelImage:
            b.w32(out, b.r32(node + kCtnSelImage));
            break;
        case kTnaUserData:
            b.w32(out, b.r32(node + kCtnUserData));
            break;
        case kTnaTextPen:
            b.w32(out, b.r16(node + kCtnTextPen));
            break;
        default:
            break;
        }
    }
}

bool ClickTab::node_ok(Bus& b, u32 node) const {
    return node != 0 && (node & 1) == 0 && b.r32(node + kCtnMagic) == kNodeMagic && b.ok();
}

u32 ClickTab::data_of(u32 object) const { return object + kDataOffset; }

namespace {

u32 node_at(native::Bus& b, u32 list, i32 index) {
    if (list == 0 || index < 0) {
        return 0;
    }
    u32 node = b.r32(list + LH_HEAD);
    for (u32 step = 0; step < kMaxNodeWalk && b.ok(); ++step) {
        if (node == 0 || node == list + LH_TAIL) {
            return 0;
        }
        if (index == 0) {
            return node;
        }
        --index;
        node = b.r32(node);
    }
    return 0;
}

i32 list_count(native::Bus& b, u32 list) {
    if (list == 0) {
        return 0;
    }
    i32 count = 0;
    u32 node = b.r32(list + LH_HEAD);
    for (u32 step = 0; step < kMaxNodeWalk && b.ok(); ++step) {
        if (node == 0 || node == list + LH_TAIL) {
            return count;
        }
        if (count < static_cast<i32>(ClickTab::kMaxTabs)) {
            ++count;
        }
        node = b.r32(node);
    }
    return count;
}

i32 array_count(native::Bus& b, u32 array) {
    if (array == 0) {
        return 0;
    }
    i32 count = 0;
    for (u32 i = 0; i < ClickTab::kMaxTabs && b.ok(); ++i) {
        if (b.r32(array + i * 4) == 0) {
            break;
        }
        ++count;
    }
    return count;
}

void read_label(native::Bus& b, u32 text, char* out, u32& length, i32& hot) {
    length = 0;
    hot = -1;
    if (text == 0) {
        out[0] = '\0';
        return;
    }
    char raw[ClickTab::kLabelChars]{};
    u32 raw_length = 0;
    for (; raw_length + 1 < sizeof raw && b.ok(); ++raw_length) {
        const u32 c = b.r8(text + raw_length);
        if (c == 0) {
            break;
        }
        raw[raw_length] = static_cast<char>(c);
    }
    for (u32 i = 0; i < raw_length; ++i) {
        if (raw[i] == '_' && i + 1 < raw_length && hot < 0) {
            hot = static_cast<i32>(length);
            continue;
        }
        out[length++] = raw[i];
    }
    out[length] = '\0';
}

void ghost_pattern(Graphics& graphics, u32 rp, i32 x0, i32 y0, i32 x1, i32 y1, u8 pen) {
    graphics.set_pens(rp, pen, 0, JAM1);
    for (i32 y = y0; y <= y1; ++y) {
        for (i32 x = x0 + ((y - y0) & 1); x <= x1; x += 2) {
            graphics.rect_fill(rp, x, y, x, y);
        }
    }
}

u32 find_node_index(native::Bus& b, u32 list, u32 wanted) {
    if (list == 0 || wanted == 0) {
        return 0xFFFFFFFFu;
    }
    u32 node = b.r32(list + LH_HEAD);
    for (i32 i = 0; i < static_cast<i32>(ClickTab::kMaxTabs) && b.ok(); ++i) {
        if (node == 0 || node == list + LH_TAIL) {
            break;
        }
        if (node == wanted) {
            return static_cast<u32>(i);
        }
        node = b.r32(node);
    }
    return 0xFFFFFFFFu;
}

}

void ClickTab::set_text_attr(Bus& b, u32 data, u32 attr) {
    const u32 old_attr = b.r32(data + kCtTextAttr);
    if (old_attr == attr) {
        return;
    }
    const u32 old_font = b.r32(data + kCtFont);
    const bool owned = b.r32(data + kCtFontOwned) != 0;
    const u32 font = attr != 0 ? graphics_->open_font(attr) : 0;
    b.w32(data + kCtTextAttr, attr);
    b.w32(data + kCtFont, font);
    b.w32(data + kCtFontOwned, attr != 0 && font != 0 ? 1u : 0u);
    if (owned && old_font != 0) {
        graphics_->close_font(old_font);
    }
}

void ClickTab::dispose_data(Bus& b, u32 object) {
    if (object == 0) {
        return;
    }
    const u32 data = data_of(object);
    const u32 font = b.r32(data + kCtFont);
    if (b.r32(data + kCtFontOwned) != 0 && font != 0) {
        graphics_->close_font(font);
    }
}

void ClickTab::set_labels(Bus& b, u32 data, u32 labels) {
    if (labels == 0xFFFFFFFFu) {
        labels = 0;
    }
    const u32 was = b.r32(data + kCtCurrentNode);
    b.w32(data + kCtLabels, labels);
    i32 index = static_cast<i32>(b.r32(data + kCtCurrent));
    u32 node = 0;
    if (labels == 0) {
        b.w32(data + kCtCurrentNode, 0);
        return;
    }
    if (was != 0) {
        const u32 found = find_node_index(b, labels, was);
        if (found != 0xFFFFFFFFu) {
            index = static_cast<i32>(found);
        }
    }
    const i32 count = list_count(b, labels);
    if (count == 0) {
        index = index < 0 ? -1 : 0;
    } else if (index < 0 || index >= count) {
        index = count - 1;
    }
    if (index >= 0) {
        node = node_at(b, labels, index);
    }
    b.w32(data + kCtCurrent, static_cast<u32>(index));
    b.w32(data + kCtCurrentNode, node);
}

void ClickTab::set_current(Bus& b, u32 data, i32 index) {
    const u32 labels = b.r32(data + kCtLabels);
    const u32 ga_text = b.r32(data + kCtGaText);
    const i32 count = labels != 0 ? list_count(b, labels)
                      : ga_text != 0 ? array_count(b, ga_text)
                                     : 0;
    if (index < 0) {
        b.w32(data + kCtCurrent, 0xFFFFFFFFu);
        b.w32(data + kCtCurrentNode, 0);
        return;
    }
    // Without labels the number waits for them; CLICKTAB_Labels fits it
    // to the list.
    if (count > 0 && index >= count) {
        index = count - 1;
    } else if (count == 0 && (labels != 0 || ga_text != 0)) {
        index = 0;
    }
    const u32 node = labels != 0 && index >= 0 ? node_at(b, labels, index) : 0;
    b.w32(data + kCtCurrent, static_cast<u32>(index));
    b.w32(data + kCtCurrentNode, node);
}

void ClickTab::tell_page(Bus& b, u32 data, u32 ginfo) {
    const u32 page = b.r32(data + kCtPageGroup);
    if (page == 0 || exec_ == nullptr) {
        return;
    }
    if (intuition_->boopsi().class_of(page) == 0) {
        return;
    }
    const u32 list = exec_->alloc_mem(3 * tags::kItemBytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (list == 0) {
        return;
    }
    const i32 current = static_cast<i32>(b.r32(data + kCtCurrent));
    b.w32(list, kPageCurrent);
    b.w32(list + 4, static_cast<u32>(current >= 0 ? current : 0));
    b.w32(list + 8, tags::kTagDone);
    if (b.ok()) {
        intuition_->boopsi().set_attrs(page, list, ginfo);
    }
    exec_->free_mem(list, 3 * tags::kItemBytes);
}

// OM_NOTIFY with CLICKTAB_Current; gadgetclass adds GA_ID and passes it
// on to ICA_TARGET.
void ClickTab::notify_current(Bus& b, u32 object, u32 ginfo, u32 flags) {
    const u32 pairs[] = {kClickTabCurrent, b.r32(data_of(object) + kCtCurrent)};
    if (b.ok()) {
        intuition_->boopsi().notify_attrs(object, pairs, 1, ginfo, flags);
    }
}

u32 ClickTab::set_object_attrs(Bus& b, u32 object, u32 attrs, u32 ginfo) {
    if (object == 0) {
        return 0;
    }
    const u32 data = data_of(object);
    u32 visual = 0;
    u32 budget = tags::kMaxTagItems;
    u32 at = attrs;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0 || !b.ok()) {
            return visual;
        }
        const u32 tag = b.r32(item);
        const u32 value = b.r32(item + 4);
        switch (tag) {
        case kClickTabLabels:
            set_labels(b, data, value);
            tell_page(b, data, ginfo);
            ++visual;
            break;
        case kClickTabCurrent:
            set_current(b, data, static_cast<i32>(value));
            tell_page(b, data, ginfo);
            ++visual;
            break;
        case kClickTabCurrentNode: {
            const u32 labels = b.r32(data + kCtLabels);
            const u32 found = find_node_index(b, labels, value);
            if (value == 0 || found == 0xFFFFFFFFu) {
                set_current(b, data, -1);
            } else {
                set_current(b, data, static_cast<i32>(found));
            }
            tell_page(b, data, ginfo);
            ++visual;
            break;
        }
        case kClickTabPageGroup:
            set_page(b, object, value == 0xFFFFFFFFu ? 0u : value);
            tell_page(b, data, ginfo);
            ++visual;
            break;
        case kClickTabPageGroupBorder:
            b.w32(data + kCtPageBorder, value != 0 ? 1u : 0u);
            ++visual;
            break;
        case GA_Text:
            b.w32(data + kCtGaText, value);
            ++visual;
            break;
        case GA_TextAttr:
            set_text_attr(b, data, value);
            ++visual;
            break;
        default:
            break;
        }
    }
}

u32 ClickTab::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    ClickTab& self = owner<ClickTab>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.intuition_->boopsi();
    const bool has_object = object != 0 && object != cl;
    const u32 data = has_object ? self.data_of(object) : 0;
    switch (method) {
    case OM_NEW: {
        const u32 made = boopsi.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        const u32 instance = self.data_of(made);
        for (u32 i = 0; i < kInstBytes; ++i) {
            b.w8(instance + i, 0);
        }
        b.w32(instance + kCtCurrent, 0);
        b.w32(instance + kCtPageBorder, 1);
        b.w32(instance + kCtPressed, 0xFFFFFFFFu);
        b.w32(instance + kCtKeyTab, 0xFFFFFFFFu);
        b.w16(made + gg_Activation, b.r16(made + gg_Activation) | GACT_RELVERIFY);
        self.set_object_attrs(b, made, b.r32(msg + 4), 0);
        if (!b.ok()) {
            // What gadgetclass made, and a font the tags opened, go again.
            const u32 dispose[] = {OM_DISPOSE};
            boopsi.send(cl, made, dispose, 1);
            return 0;
        }
        return made;
    }
    case OM_DISPOSE:
        // A page gadget goes with the tabs, as a group's children do.
        if (const u32 page = has_object ? self.own_page(b, object) : 0; page != 0) {
            b.w32(data + kCtPageGroup, 0);
            self.layout_->release(page, object, true);
        }
        self.dispose_data(b, object);
        self.gone(object);
        return boopsi.call_super(cl, object, msg);
    case OM_SET:
    case OM_UPDATE: {
        const u32 result = boopsi.call_super(cl, object, msg);
        if (!has_object) {
            return result;
        }
        const u32 info = b.r32(msg + 8);
        const u32 was = b.r32(data + kCtCurrent);
        const u32 changed = self.set_object_attrs(b, object, b.r32(msg + 4), info);
        // With a GadgetInfo the gadget is on show: it draws what changed
        // and tells its targets of a new current tab, an interim update as
        // interim.
        if (info != 0 && b.ok()) {
            if (result + changed != 0) {
                self.render(b, object, info);
            }
            if (b.r32(data + kCtCurrent) != was) {
                self.notify_current(b, object, info,
                                    method == OM_UPDATE ? b.r32(msg + 12) & OPUF_INTERIM : 0);
            }
        }
        return result + changed;
    }
    case OM_NOTIFY:
        return boopsi.call_super(cl, object, msg);
    case OM_GET: {
        const u32 attr = b.r32(msg + 4);
        const u32 storage = b.r32(msg + 8);
        u32 value = 0;
        bool ours = true;
        if (!has_object) {
            return boopsi.call_super(cl, object, msg);
        }
        switch (attr) {
        case kClickTabLabels:
            value = b.r32(data + kCtLabels);
            break;
        case kClickTabCurrent:
            value = b.r32(data + kCtCurrent);
            break;
        case kClickTabCurrentNode:
            value = b.r32(data + kCtCurrentNode);
            break;
        case kClickTabPageGroup:
            value = b.r32(data + kCtPageGroup);
            break;
        case kClickTabPageGroupBorder:
            value = b.r32(data + kCtPageBorder) != 0 ? 1u : 0u;
            break;
        case GA_Text:
            value = b.r32(data + kCtGaText);
            break;
        case GA_TextAttr:
            value = b.r32(data + kCtTextAttr);
            break;
        default:
            ours = false;
            break;
        }
        if (!ours) {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(storage, value);
        return b.ok() ? 1 : 0;
    }
    case kGmDomain: {
        const u32 info = b.r32(msg + 4);
        const u32 attrs = b.r32(msg + 24);
        const u32 labels = has_object ? b.r32(data + kCtLabels)
                                      : tags::data(b, kClickTabLabels, attrs, 0);
        u32 ga_text = has_object ? b.r32(data + kCtGaText) : tags::data(b, GA_Text, attrs, 0);
        u32 attr = has_object ? b.r32(data + kCtTextAttr)
                              : tags::data(b, GA_TextAttr, attrs, 0);
        u32 font = self.font_of(b, has_object ? object : 0, info);
        bool close_font = false;
        if (!has_object && attr != 0) {
            font = self.graphics_->open_font(attr);
            close_font = font != 0;
        }
        Layout out;
        self.layout_tabs(b, labels, ga_text, font, 0x7FFF, out);
        const u32 page = has_object ? b.r32(data + kCtPageGroup)
                                    : tags::data(b, kClickTabPageGroup, attrs, 0);
        i32 height = out.nominal_height + self.page_height(b, page);
        if (height < out.nominal_height) {
            height = out.nominal_height;
        }
        if (close_font) {
            self.graphics_->close_font(font);
        }
        // The tabs shrink to fit no less than they stretch, so the least
        // size is the nominal one; the most is as wide as a window may be,
        // and as high with a page under the tabs.
        i32 width = out.nominal_width;
        if (const u32 own = has_object ? self.own_page(b, object) : 0; own != 0) {
            u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
            if (draw_info == 0) {
                draw_info = tags::data(b, GA_DrawInfo, attrs, 0);
            }
            const sombrero::Extent e =
                self.layout_->extent(own, info, b.r32(msg + 8), draw_info);
            const bool wanted = b.r32(msg + 12) == 1;
            const i32 edge = b.r32(data + kCtPageBorder) != 0 ? 2 * kPageEdge : 0;
            width = std::max(width, (wanted ? e.width.wanted : e.width.least) + edge);
            height = out.nominal_height + (wanted ? e.height.wanted : e.height.least) + edge;
        }
        if (b.r32(msg + 12) == kGDomainMaximum) {
            width = kDomainMost;
            if (page != 0) {
                height = kDomainMost;
            }
        }
        b.w16(msg + 16, 0);
        b.w16(msg + 18, 0);
        b.w16(msg + 20, static_cast<u32>(width));
        b.w16(msg + 22, static_cast<u32>(height));
        return b.ok() ? 1 : 0;
    }
    case GM_LAYOUT:
        if (const u32 page = has_object ? self.own_page(b, object) : 0; page != 0) {
            const u32 info = b.r32(msg + 4);
            self.place_page(b, page, self.page_box(b, object, info), info, b.r32(msg + 8));
        }
        return 0;
    case reaction::GM_HANDLESCROLL:
    case GM_HELPTEST:
        return has_object ? self.to_page(b, object, msg, method) : 0;
    case GM_RENDER:
        if (has_object) {
            self.render(b, object, b.r32(msg + 4), b.r32(msg + 8));
        }
        return 0;
    case GM_HITTEST: {
        if (!has_object) {
            return 0;
        }
        const u32 flags = b.r16(object + gg_Flags);
        if ((flags & GFLG_DISABLED) != 0) {
            return 0;
        }
        const i32 x = word(b, msg + 8);
        const i32 y = word(b, msg + 10);
        Layout out;
        self.render_layout(b, object, b.r32(msg + 4), out);
        i32 tab = -1;
        b.w32(data + kCtPageActive, 0);
        if (self.hit_tab(out, x, y, tab)) {
            return GMR_GADGETHIT;
        }
        if (self.to_page(b, object, msg, method) != GMR_GADGETHIT) {
            return 0;
        }
        b.w32(data + kCtPageActive, 1);
        return GMR_GADGETHIT;
    }
    case GM_GOACTIVE: {
        if (!has_object) {
            return GMR_NOREUSE;
        }
        if (self.page_active(object)) {
            return self.to_page(b, object, msg, method);
        }
        const u32 info = b.r32(msg + 4);
        if (b.r32(msg + 8) == 0 || (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0) {
            return GMR_NOREUSE;
        }
        const i32 x = word(b, msg + 16);
        const i32 y = word(b, msg + 18);
        Layout out;
        self.render_layout(b, object, info, out);
        i32 tab = -1;
        const i32 current = static_cast<i32>(b.r32(data + kCtCurrent));
        if (self.hit_tab(out, x, y, tab) && tab != current) {
            b.w32(data + kCtPressed, static_cast<u32>(tab));
            self.render(b, object, info);
            return GMR_MEACTIVE;
        }
        b.w32(data + kCtPressed, 0xFFFFFFFFu);
        return tab >= 0 && tab == current ? GMR_MEACTIVE : GMR_NOREUSE;
    }
    case GM_HANDLEINPUT: {
        if (!has_object) {
            return GMR_NOREUSE;
        }
        if (self.page_active(object)) {
            return self.to_page(b, object, msg, method);
        }
        const u32 info = b.r32(msg + 4);
        const u32 event = b.r32(msg + 8);
        const u32 termination = b.r32(msg + 12);
        const u32 kind = b.r8(event + ie_Class);
        const u32 code = b.r16(event + ie_Code);
        const u32 qualifier = b.r16(event + ie_Qualifier);
        // Timer ticks and every other event but the mouse's change nothing.
        if (kind != IECLASS_RAWMOUSE) {
            return GMR_MEACTIVE;
        }
        if (code == IECODE_RBUTTON || code == (IECODE_RBUTTON | IECODE_UP_PREFIX)) {
            b.w32(data + kCtPressed, 0xFFFFFFFFu);
            self.render(b, object, info);
            return GMR_REUSE;
        }
        const i32 x = word(b, msg + 16);
        const i32 y = word(b, msg + 18);
        Layout out;
        self.render_layout(b, object, info, out);
        i32 tab = -1;
        const bool over = self.hit_tab(out, x, y, tab);
        if (code == (IECODE_LBUTTON | IECODE_UP_PREFIX)) {
            b.w32(data + kCtPressed, 0xFFFFFFFFu);
            // Let go over the tab that is current already, nothing changes.
            if (!over || tab == static_cast<i32>(b.r32(data + kCtCurrent))) {
                self.render(b, object, info);
                return GMR_NOREUSE;
            }
            self.set_current(b, data, tab);
            self.tell_page(b, data, info);
            self.render(b, object, info);
            self.notify_current(b, object, info, 0);
            if (termination != 0) {
                b.w32(termination, static_cast<u32>(tab));
            }
            return GMR_NOREUSE | GMR_VERIFY;
        }
        if (code == IECODE_LBUTTON ||
            (code == IECODE_NOBUTTON && (qualifier & IEQUALIFIER_LEFTBUTTON) != 0)) {
            const i32 current = static_cast<i32>(b.r32(data + kCtCurrent));
            const i32 pressed = over && tab != current ? tab : -1;
            if (pressed != static_cast<i32>(b.r32(data + kCtPressed))) {
                b.w32(data + kCtPressed, static_cast<u32>(pressed));
                self.render(b, object, info);
            }
            return GMR_MEACTIVE;
        }
        return GMR_MEACTIVE;
    }
    case GM_GOINACTIVE:
        if (has_object && self.page_active(object)) {
            self.to_page(b, object, msg, method);
            self.set_page_active(object, false);
        } else if (has_object) {
            b.w32(data + kCtPressed, 0xFFFFFFFFu);
            self.render(b, object, b.r32(msg + 4));
        }
        return 0;
    case kGmKeyTest: {
        if (!has_object) {
            return 0;
        }
        if ((b.r16(object + gg_Flags) & GFLG_DISABLED) != 0) {
            return 0;
        }
        const u32 key = b.r32(msg + 12) & 0xFF;
        Layout out;
        self.render_layout(b, object, b.r32(msg + 4), out);
        b.w32(data + kCtKeyTab, 0xFFFFFFFFu);
        for (u32 i = 0; i < out.count; ++i) {
            const TabEntry& tab = out.tabs[i];
            if (tab.disabled || tab.hot < 0 || static_cast<u32>(tab.hot) >= tab.length) {
                continue;
            }
            u32 c = static_cast<u8>(tab.text[tab.hot]);
            if (c >= 'A' && c <= 'Z') {
                c = c - 'A' + 'a';
            }
            const u32 wanted = key >= 'A' && key <= 'Z' ? key - 'A' + 'a' : key;
            if (c == wanted) {
                b.w32(data + kCtKeyTab, i);
                b.w32(data + kCtPageActive, 0);
                return GMR_GADGETHIT;
            }
        }
        if (const u32 page = self.own_page(b, object); page != 0) {
            const u32 hit = boopsi.coerce_method(boopsi.class_of(page), page, msg);
            self.set_page_active(object, hit == GMR_GADGETHIT);
            return hit;
        }
        return 0;
    }
    case kGmKeyGoActive: {
        if (!has_object) {
            return 0;
        }
        if (const u32 page = self.page_active(object) ? self.own_page(b, object) : 0;
            page != 0) {
            return boopsi.coerce_method(boopsi.class_of(page), page, msg);
        }
        Layout out;
        self.render_layout(b, object, b.r32(msg + 4), out);
        const u32 tab = b.r32(data + kCtKeyTab);
        if (tab >= out.count) {
            return 0;
        }
        self.set_current(b, data, static_cast<i32>(tab));
        b.w32(data + kCtPressed, 0xFFFFFFFFu);
        b.w32(data + kCtKeyTab, 0xFFFFFFFFu);
        self.tell_page(b, data, b.r32(msg + 4));
        self.render(b, object, b.r32(msg + 4));
        self.notify_current(b, object, b.r32(msg + 4), 0);
        const u32 termination = b.r32(msg + 12);
        if (termination != 0) {
            b.w32(termination, tab);
        }
        return kGmrKeyActive | kGmrKeyVerify;
    }
    case kGmKeyGoInactive:
        if (const u32 page =
                has_object && self.page_active(object) ? self.own_page(b, object) : 0;
            page != 0) {
            boopsi.coerce_method(boopsi.class_of(page), page, msg);
            self.set_page_active(object, false);
        } else if (has_object) {
            b.w32(data + kCtPressed, 0xFFFFFFFFu);
            self.render(b, object, b.r32(msg + 4));
        }
        return 0;
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 ClickTab::page_of(u32 object) const {
    if (object == 0 || class_ptr() == 0) {
        return 0;
    }
    Bus b(*machine_);
    if (!reaction::is_of_class(b, boopsi(), object, class_ptr())) {
        return 0;
    }
    return own_page(b, object);
}

bool ClickTab::page_active(u32 object) const {
    if (page_of(object) == 0) {
        return false;
    }
    Bus b(*machine_);
    return b.r32(data_of(object) + kCtPageActive) != 0 && own_page(b, object) != 0;
}

void ClickTab::set_page_active(u32 object, bool on) {
    if (page_of(object) != 0) {
        Bus b(*machine_);
        b.w32(data_of(object) + kCtPageActive, on ? 1 : 0);
    }
}

void ClickTab::set_page(Bus& b, u32 object, u32 page) {
    const u32 data = data_of(object);
    if (const u32 old = own_page(b, object); old != 0 && old != page) {
        layout_->release(old, object, false);
    }
    // A page gadget that the tabs are themselves in would go round.
    if (layout_ != nullptr && layout_->is_group(page) && !layout_->enter(page, object)) {
        page = 0;
    }
    b.w32(data + kCtPageGroup, page);
    b.w32(data + kCtPageActive, 0);
}

// The page is read from the object, which its program may write over: the
// layout classes know where the page really is.
u32 ClickTab::own_page(Bus& b, u32 object) const {
    const u32 page = b.r32(data_of(object) + kCtPageGroup);
    return b.ok() && page != 0 && layout_ != nullptr && layout_->is_group(page) &&
                   layout_->container(page) == object
               ? page
               : 0;
}

Rect ClickTab::page_box(Bus& b, u32 object, u32 info) const {
    Layout out;
    render_layout(b, object, info, out);
    const Rect box = reaction::gadget_box(b, object, info);
    const i32 edge =
        own_page(b, object) != 0 && b.r32(data_of(object) + kCtPageBorder) != 0 ? kPageEdge : 0;
    return Rect{box.x0 + out.page.x0 + edge, box.y0 + out.page.y0 + edge,
                box.x0 + out.page.x1 - edge, box.y0 + out.page.y1 - edge};
}

void ClickTab::place_page(Bus& b, u32 page, const Rect& box, u32 info, u32 initial) {
    if (box.x0 > box.x1 || box.y0 > box.y1 || !b.ok()) {
        return;
    }
    {
        const reaction::GuestTags place(*machine_, *exec_,
                                        {{GA_Left, static_cast<u32>(box.x0)},
                                         {GA_Top, static_cast<u32>(box.y0)},
                                         {GA_Width, static_cast<u32>(box.x1 - box.x0 + 1)},
                                         {GA_Height, static_cast<u32>(box.y1 - box.y0 + 1)}});
        if (place.list() == 0) {
            return;
        }
        boopsi().set_attrs(page, place.list(), info);
    }
    const u32 layout[] = {GM_LAYOUT, info, initial};
    boopsi().send(boopsi().class_of(page), page, layout, 3);
}

// The pointer's or the active gadget's message to the page, with the point
// in the page's box.
u32 ClickTab::to_page(Bus& b, u32 object, u32 msg, u32 method) {
    const u32 page = own_page(b, object);
    const bool input = method == GM_GOACTIVE || method == GM_HANDLEINPUT ||
                       method == reaction::GM_HANDLESCROLL;
    if (page == 0) {
        return method == reaction::GM_HANDLESCROLL ? GMR_REUSE : input ? GMR_NOREUSE : 0;
    }
    const u32 cl = boopsi().class_of(page);
    const u32 info = b.r32(msg + 4);
    if (method == GM_GOINACTIVE) {
        const u32 stop[] = {method, info, b.r32(msg + 8)};
        return boopsi().send(cl, page, stop, 3);
    }
    const Rect box = reaction::gadget_box(b, object, info);
    const Rect place = page_box(b, object, info);
    const u32 at = msg + (input ? 16 : 8);
    const i32 x = box.x0 + word(b, at) - place.x0;
    const i32 y = box.y0 + word(b, at + 2) - place.y0;
    const u32 point = static_cast<u32>(x) << 16 | (static_cast<u32>(y) & 0xFFFF);
    if (input) {
        const u32 longs[] = {method, info, b.r32(msg + 8), b.r32(msg + 12), point, 0};
        return boopsi().send(cl, page, longs, 6);
    }
    if (x < 0 || y < 0 || place.x0 + x > place.x1 || place.y0 + y > place.y1) {
        return 0;
    }
    const u32 longs[] = {method, info, point};
    return boopsi().send(cl, page, longs, 3);
}

i32 ClickTab::font_of(Bus& b, u32 object, u32 info) const {
    if (object != 0) {
        const u32 font = b.r32(data_of(object) + kCtFont);
        if (font != 0) {
            return static_cast<i32>(font);
        }
    }
    if (info != 0) {
        const u32 draw_info = b.r32(info + gi_DrInfo);
        if (draw_info != 0) {
            return static_cast<i32>(b.r32(draw_info + 8));
        }
    }
    return 0;
}

i32 ClickTab::page_height(Bus& b, u32 page) const {
    if (page == 0 || intuition_ == nullptr) {
        return 0;
    }
    Boopsi& boopsi = intuition_->boopsi();
    u32 cl = boopsi.class_of(page);
    bool gadget = false;
    for (u32 step = 0; step < 16 && cl != 0 && b.ok(); ++step) {
        if (cl == boopsi.gadget_class()) {
            gadget = true;
            break;
        }
        cl = b.r32(cl + cl_Super);
    }
    if (!gadget) {
        return 0;
    }
    const i32 height = word(b, page + gg_Height);
    return height > 0 ? height : 0;
}

void ClickTab::layout_tabs(Bus& b, u32 labels, u32 ga_text, u32 font, u32 width,
                           Layout& out) const {
    out = Layout{};
    const Graphics::FontMetrics metrics =
        graphics_ != nullptr ? graphics_->font_metrics(font) : Graphics::FontMetrics{8, 6, 8};
    out.font = font;
    out.font_height = metrics.y_size > 0 ? metrics.y_size : 8;
    out.font_baseline = metrics.baseline;
    out.ty0 = 0;
    out.ty1 = out.font_height + 4;
    out.s0 = out.ty1 + 1;
    out.nominal_height = out.font_height + 8;
    u32 count = 0;
    if (labels != 0) {
        u32 node = b.r32(labels + LH_HEAD);
        for (u32 step = 0; step < kMaxNodeWalk && count < kMaxTabs && b.ok(); ++step) {
            if (node == 0 || node == labels + LH_TAIL) {
                break;
            }
            const u32 next = b.r32(node);
            if (!out.tabs.push_back(TabEntry{})) {
                break;
            }
            TabEntry& tab = out.tabs.back();
            tab.node = node;
            if (node_ok(b, node)) {
                const u32 text = b.r32(node + kCtnText);
                read_label(b, text, tab.text, tab.length, tab.hot);
                tab.image = b.r32(node + kCtnImage);
                tab.sel_image = b.r32(node + kCtnSelImage);
                tab.number = word(b, node + kCtnNumber);
                tab.disabled = b.r16(node + kCtnDisabled) != 0;
                tab.text_pen = b.r16(node + kCtnTextPen);
            }
            if (tab.length != 0) {
                tab.label_width =
                    static_cast<i32>(graphics_->text_width(font,
                        reinterpret_cast<const u8*>(tab.text), tab.length));
            } else if (tab.image != 0) {
                const i32 image_width = word(b, tab.image + kImageWidth);
                tab.label_width = image_width > 0 ? image_width : 0;
            }
            ++count;
            node = next;
        }
    } else if (ga_text != 0) {
        for (u32 i = 0; i < kMaxTabs && b.ok(); ++i) {
            const u32 text = b.r32(ga_text + i * 4);
            if (text == 0) {
                break;
            }
            if (!out.tabs.push_back(TabEntry{})) {
                break;
            }
            TabEntry& tab = out.tabs.back();
            read_label(b, text, tab.text, tab.length, tab.hot);
            tab.number = static_cast<i32>(i);
            tab.label_width = static_cast<i32>(
                graphics_->text_width(font, reinterpret_cast<const u8*>(tab.text), tab.length));
            ++count;
        }
    }
    out.count = count;
    i32 sum = 0;
    for (u32 i = 0; i < count; ++i) {
        sum += out.tabs[i].label_width + 2 * kTabPad;
    }
    const i32 gaps = count > 0 ? static_cast<i32>(count - 1) * kTabGap : 0;
    const i32 available = static_cast<i32>(width) - 2 * kTabIndent - gaps;
    i32 x = kTabIndent;
    for (u32 i = 0; i < count; ++i) {
        i32 tab_width = out.tabs[i].label_width + 2 * kTabPad;
        if (sum > available) {
            tab_width = available > 0 && sum > 0 ? tab_width * available / sum : 0;
        }
        if (tab_width < 0) {
            tab_width = 0;
        }
        out.tabs[i].box = Rect{x, out.ty0, x + tab_width - 1, out.ty1};
        out.tabs[i].drawable = tab_width >= kMinTabWidth;
        x += tab_width + kTabGap;
    }
    out.nominal_width = 2 * kTabIndent + sum + gaps;
    if (count == 0) {
        out.nominal_width = 2 * kTabIndent;
    }
    // A label list that never ends gives up at kMaxTabs nodes, wider than
    // a domain can say.
    if (out.nominal_width > kDomainMost) {
        out.nominal_width = kDomainMost;
    }
}

bool ClickTab::hit_tab(const Layout& out, i32 x, i32 y, i32& tab) const {
    if (y < 0 || y > out.s0 + kTabStrip - 1) {
        return false;
    }
    for (u32 i = 0; i < out.count; ++i) {
        const TabEntry& entry = out.tabs[i];
        if (!entry.drawable || entry.disabled) {
            continue;
        }
        if (x >= entry.box.x0 && x <= entry.box.x1) {
            tab = static_cast<i32>(i);
            return true;
        }
    }
    return false;
}

void ClickTab::render_layout(Bus& b, u32 object, u32 info, Layout& out) const {
    if (object == 0) {
        return;
    }
    const u32 data = data_of(object);
    const u32 labels = b.r32(data + kCtLabels);
    const u32 ga_text = b.r32(data + kCtGaText);
    const Rect box = reaction::gadget_box(b, object, info);
    const i32 width = box.x1 - box.x0 + 1;
    const i32 height = box.y1 - box.y0 + 1;
    layout_tabs(b, labels, ga_text, static_cast<u32>(font_of(b, object, info)),
                static_cast<u32>(width > 0 ? width : 0), out);
    out.page = Rect{0, out.font_height + 8, width - 1, height > 0 ? height - 1 : -1};
    if (!b.ok()) {
        out.count = 0;
    }
}

bool ClickTab::drawing(u32 task, u32 object) const {
    for (const Drawing& d : drawing_) {
        if (d.task == task && d.object == object) {
            return true;
        }
    }
    return false;
}

void ClickTab::draw_page(Bus& b, u32 object, u32 info, i32 rp, const Layout& out,
                         i32 origin_x, i32 origin_y) {
    const u32 page = b.r32(data_of(object) + kCtPageGroup);
    if (page == 0 || exec_ == nullptr) {
        return;
    }
    // A page that is this gadget, or one drawing it now, would go round
    // until the stack ran out.
    if (page == object || drawing(exec_->this_task(), page)) {
        return;
    }
    Boopsi& boopsi = intuition_->boopsi();
    const u32 cl = boopsi.class_of(page);
    if (cl == 0) {
        return;
    }
    const bool own = own_page(b, object) != 0;
    const Rect all{origin_x + out.page.x0, origin_y + out.page.y0, origin_x + out.page.x1,
                   origin_y + out.page.y1};
    const Rect place = own ? page_box(b, object, info) : all;
    if (place.x0 > place.x1 || place.y0 > place.y1) {
        return;
    }
    place_page(b, page, place, info, 1);
    if (own) {
        // The room between the border and the page.
        reaction::Painter painter(b, *intuition_, *graphics_, static_cast<u32>(rp),
                                  info != 0 ? b.r32(info + gi_DrInfo) : 0);
        if (painter.ok()) {
            const sombrero::Canvas& c = painter.canvas();
            const u8 ground = pen_of(c, sombrero::Role::Ground);
            paint_fill(c, Rect{all.x0, all.y0, all.x1, place.y0 - 1}, ground);
            paint_fill(c, Rect{all.x0, place.y1 + 1, all.x1, all.y1}, ground);
            paint_fill(c, Rect{all.x0, place.y0, place.x0 - 1, place.y1}, ground);
            paint_fill(c, Rect{place.x1 + 1, place.y0, all.x1, place.y1}, ground);
        }
    }
    const u32 render[] = {GM_RENDER, info, static_cast<u32>(rp), GREDRAW_REDRAW};
    boopsi.send(cl, page, render, 4);
}

void ClickTab::render(Bus& b, u32 object, u32 info, u32 into) {
    if (object == 0 || graphics_ == nullptr || intuition_ == nullptr || exec_ == nullptr) {
        return;
    }
    const u32 task = exec_->this_task();
    if (drawing(task, object)) {
        return;
    }
    class Entered {
    public:
        Entered(NothrowArray<Drawing>& list, Drawing entry)
            : list_(list), entry_(entry), noted_(list.push_back(entry)) {}
        ~Entered() {
            for (u32 i = noted_ ? list_.size() : 0; i-- > 0;) {
                if (list_[i].task == entry_.task && list_[i].object == entry_.object) {
                    list_.erase(i);
                    return;
                }
            }
        }
        bool noted() const { return noted_; }
        Entered(const Entered&) = delete;
        Entered& operator=(const Entered&) = delete;

    private:
        NothrowArray<Drawing>& list_;
        Drawing entry_;
        bool noted_;
    };
    const Entered entered(drawing_, Drawing{task, object});
    if (!entered.noted()) {
        return;
    }
    // GM_RENDER names its RastPort; the gadget's own input draws in the
    // GadgetInfo's.
    const u32 rp = into != 0 ? into : info != 0 ? b.r32(info + gi_RastPort) : 0;
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    if (!b.ok() || rp == 0) {
        return;
    }
    const u32 depth = chrome::rastport_depth(b, rp);
    if (!b.ok()) {
        return;
    }
    const Rect box = reaction::gadget_box(b, object, info);
    const i32 width = box.x1 - box.x0 + 1;
    const i32 height = box.y1 - box.y0 + 1;
    if (width <= 0 || height <= 0) {
        return;
    }
    const u32 data = data_of(object);
    // Each render has its own layout: the page, an image or a patch may
    // render another tab gadget before this one is done.
    Layout out;
    layout_tabs(b, b.r32(data + kCtLabels), b.r32(data + kCtGaText),
                static_cast<u32>(font_of(b, object, info)), static_cast<u32>(width), out);
    if (!b.ok()) {
        return;
    }
    out.page = Rect{0, out.font_height + 8, width - 1, height - 1};
    const i32 current = static_cast<i32>(b.r32(data + kCtCurrent));
    const i32 pressed_value = static_cast<i32>(b.r32(data + kCtPressed));
    const u32 flags = b.r16(object + gg_Flags);
    const bool all_disabled = (flags & GFLG_DISABLED) != 0;
    u16 draw_pens[sysimage::kPenCount]{};
    sysimage::read_pens(b, draw_info, draw_pens);
    if (!b.ok()) {
        return;
    }
    const u8 sh = static_cast<u8>(mask_pen(draw_pens[sysimage::ShinePen], depth));
    const u8 sd = static_cast<u8>(mask_pen(draw_pens[sysimage::ShadowPen], depth));
    const u8 bg = static_cast<u8>(mask_pen(draw_pens[sysimage::BackgroundPen], depth));
    const u8 fl = static_cast<u8>(mask_pen(draw_pens[sysimage::FillPen], depth));
    const u8 ft = static_cast<u8>(mask_pen(draw_pens[sysimage::FillTextPen], depth));
    const u8 tx = static_cast<u8>(mask_pen(draw_pens[sysimage::TextPen], depth));
    const bool flat = sh == sd || sh == bg || sd == bg;
    const chrome::TabPens tab_pens{sh, sd, bg, fl, tx, flat};
    chrome::Skin skin = intuition_->gadget_skin(rp);
    if (skin == chrome::Skin::Hombre && !intuition_->gadget_chrome_owned(rp)) {
        skin = chrome::Skin::Classic;
    }
    const chrome::Look look{depth};
    const reaction::RpState saved(b, rp);
    chrome::AmigaSurface state{*graphics_, rp};
    const chrome::Surface surface = chrome::amiga_surface(state, depth);
    const u32 page = b.r32(data + kCtPageGroup);
    const i32 tab_bottom = box.y0 + out.s0 + kTabStrip - 1;
    fill(surface, box.x0, box.y0, box.x1,
         tab_bottom < box.y1 ? tab_bottom : box.y1, bg);
    chrome::paint_tab_strip(surface, look, skin, tab_pens, box.x0, box.x1,
                            box.y0 + out.s0);
    if (page != 0) {
        draw_page(b, object, info, static_cast<i32>(rp), out, box.x0, box.y0);
        if (b.r32(data + kCtPageBorder) != 0) {
            const i32 s0 = box.y0 + out.s0;
            if (skin == chrome::Skin::Classic) {
                const u8 psh = flat ? tx : sh;
                const u8 psd = flat ? tx : sd;
                fill(surface, box.x0, s0, box.x0, box.y1, psh);
                fill(surface, box.x1, s0, box.x1, box.y1, psd);
                fill(surface, box.x0 + 1, box.y1, box.x1, box.y1, psd);
            } else if (skin == chrome::Skin::Hombre) {
                chrome::paint_outline_box(surface, Rect{box.x0, s0, box.x1, box.y1},
                                          look(chrome::kFrameDark));
            } else if (skin == chrome::Skin::OS4) {
                chrome::paint_outline_box(surface, Rect{box.x0, s0, box.x1, box.y1},
                                          look(chrome::kFrameDark));
                fill(surface, box.x0 + 1, s0 + 1, box.x1 - 1, s0 + 1,
                     look(chrome::kActiveBar2));
                fill(surface, box.x0 + 1, s0 + 2, box.x1 - 1, s0 + 2,
                     look(chrome::kActiveBar5));
                fill(surface, box.x0 + 1, s0 + 3, box.x0 + 1, box.y1 - 1,
                     look(chrome::kFrameLight));
            } else {
                chrome::el_box(surface, look, Rect{box.x0, s0 + 2, box.x1, box.y1},
                               chrome::kTrack, false, chrome::ElFace{},
                               chrome::ElAa{false, 0}, chrome::kElAllCorners);
            }
        }
    }
    const bool pressed_ok = !all_disabled && pressed_value >= 0 &&
                            pressed_value < static_cast<i32>(out.count) &&
                            pressed_value != current && !out.tabs[pressed_value].disabled;
    const auto draw_one = [&](u32 index, bool current_pass) {
        const TabEntry& entry = out.tabs[index];
        if (!entry.drawable) {
            return;
        }
        const bool is_current = static_cast<i32>(index) == current;
        if (is_current != current_pass) {
            return;
        }
        const chrome::TabState tab_state =
            is_current ? chrome::TabState::Current
            : pressed_ok && static_cast<i32>(index) == pressed_value ? chrome::TabState::Pressed
                                                                    : chrome::TabState::Other;
        const i32 join = index + 1 < out.count ? out.tabs[index + 1].box.x0 : entry.box.x1;
        const chrome::Tab tab{Rect{box.x0 + entry.box.x0, box.y0 + entry.box.y0,
                                   box.x0 + entry.box.x1, box.y0 + entry.box.y1},
                              box.x0 + join, tab_state, index == 0, index + 1 == out.count};
        const bool disabled = all_disabled || entry.disabled;
        chrome::paint_tab(surface, look, skin, tab_pens, tab, chrome::ElAa{false, 0});
        u8 ink = tx;
        if (skin == chrome::Skin::Classic) {
            ink = tab_state == chrome::TabState::Pressed ? (flat ? bg : ft) : tx;
        } else if (skin == chrome::Skin::Hombre) {
            ink = disabled ? chrome::kMenuGhostPen
                  : tab_state == chrome::TabState::Other ? chrome::kFrameDark
                                                         : chrome::kFrameLight;
        } else if (skin == chrome::Skin::OS4) {
            ink = disabled ? chrome::kMenuGhostPen
                  : tab_state == chrome::TabState::Current ? chrome::kActiveBar7
                                                           : chrome::kFrameDark;
        } else {
            ink = disabled ? chrome::kMenuGhostPen : chrome::kFrameDark;
        }
        if (skin != chrome::Skin::Classic) {
            ink = look(static_cast<u8>(ink));
        }
        const i32 tab_width = entry.box.x1 - entry.box.x0 + 1;
        const i32 label_top = chrome::tab_label_top(skin, tab, out.font_height);
        if (entry.length == 0 && entry.image != 0) {
            const u32 image = is_current && entry.sel_image != 0 ? entry.sel_image : entry.image;
            const i32 image_width = word(b, image + kImageWidth);
            const i32 image_height = word(b, image + kImageHeight);
            const i32 left = box.x0 + entry.box.x0 + (tab_width - image_width) / 2;
            const i32 top = label_top + (out.font_height - image_height) / 2;
            intuition_->draw_image_state(rp, image, left, top,
                                         is_current ? IDS_SELECTED : IDS_NORMAL, draw_info);
        } else if (entry.length != 0) {
            const i32 room = tab_width - 4;
            const u8* chars = reinterpret_cast<const u8*>(entry.text);
            const u32 shown = surface.text_fit(surface.ctx, out.font, chars, entry.length, room);
            if (shown != 0) {
                const i32 span = surface.text_width(surface.ctx, out.font, chars, shown);
                const i32 left = box.x0 + entry.box.x0 + (tab_width - span) / 2;
                const i32 baseline = label_top + out.font_baseline;
                surface.text(surface.ctx, out.font, left, baseline, ink, chars, shown);
                if (shown == entry.length && entry.hot >= 0 &&
                    static_cast<u32>(entry.hot) < entry.length) {
                    const u32 u = static_cast<u32>(entry.hot);
                    const i32 start =
                        left + static_cast<i32>(surface.text_width(surface.ctx, out.font,
                                                                    chars, u));
                    const i32 end =
                        left + static_cast<i32>(surface.text_width(surface.ctx, out.font,
                                                                    chars, u + 1)) -
                        2;
                    fill(surface, start, baseline + 1, end, baseline + 1, ink);
                }
            }
        }
        if (skin == chrome::Skin::Classic && !all_disabled && entry.disabled) {
            const i32 top = box.y0 + (is_current ? out.ty0 : out.ty0 + kTabDrop);
            ghost_pattern(*graphics_, rp, box.x0 + entry.box.x0 + 1, top + 1,
                          box.x0 + entry.box.x1 - 1, box.y0 + out.ty1, sd);
        }
    };
    for (u32 i = 0; i < out.count; ++i) {
        draw_one(i, false);
    }
    for (u32 i = 0; i < out.count; ++i) {
        draw_one(i, true);
    }
    if (skin == chrome::Skin::Classic && all_disabled) {
        ghost_pattern(*graphics_, rp, box.x0, box.y0, box.x1,
                      tab_bottom < box.y1 ? tab_bottom : box.y1, sd);
    }
}

}  // namespace hombre
