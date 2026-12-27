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

#include "class_library.hpp"

#include "../../graphics/graphics.hpp"
#include "../../intuition/intuition.hpp"
#include "../../version.hpp"
#include "layout.hpp"
#include "reaction_ndk.hpp"

namespace hombre::reaction {

using native::Bus;
using native::LogLine;

namespace {

constexpr u32 kStandardVectors = 4;
constexpr u32 kDriFont = 8;  // struct DrawInfo's dri_Font

}

bool ClassLibrary::offer(const Host& host, const char* leaf, const char* dir,
                         const ClassDef* classes, u32 class_count,
                         const NativeVector* functions, u32 function_count) {
    machine_ = &host.machine;
    exec_ = &host.exec;
    intuition_ = &host.intuition;
    graphics_ = &host.graphics;
    bevel_ = host.bevel;
    layout_ = host.layout;
    tabs_ = host.tabs;
    if (layout_ != nullptr) {
        layout_->join(*this);
    }
    leaf_ = leaf;
    defs_ = classes;
    def_count_ = class_count;
    classes_.clear();
    base_ = 0;
    making_ = false;
    maker_ = 0;
    vectors_ = {{open, "Open"}, {nullptr, "Close"}, {nullptr, "Expunge"}, {nullptr, "Reserved"}};
    vectors_.insert(vectors_.end(), functions, functions + function_count);
    slots_.assign(vectors_.size(), FunctionSlot{});
    return exec_->add_library_provider(
        LibraryProvider{leaf, kHombreLibVersion, make_library, this, dir});
}

Boopsi& ClassLibrary::boopsi() const { return intuition_->boopsi(); }

bool ClassLibrary::shown(u32 gadget) const { return layout_ == nullptr || layout_->shown(gadget); }

bool ClassLibrary::paints_whole(u32 object) {
    Bus b(*machine_);
    for (const u32 cl : classes_) {
        if (is_of_class(b, boopsi(), object, cl)) {
            return covers_ == nullptr || covers_(this, object);
        }
    }
    return false;
}

void ClassLibrary::gone(u32 object) {
    if (layout_ != nullptr) {
        layout_->forget(object);
    }
}

void ClassLibrary::redraw(Bus& b, u32 gadget, u32 info) {
    const u32 rp = info != 0 ? b.r32(info + ndk::gi_RastPort) : 0;
    if (!b.ok() || rp == 0 || !shown(gadget)) {
        return;
    }
    const u32 msg[] = {ndk::GM_RENDER, info, rp, ndk::GREDRAW_REDRAW};
    boopsi().send(boopsi().class_of(gadget), gadget, msg, 4);
}

u32 ClassLibrary::attr_of(u32 object, u32 attr, u32 otherwise) {
    const u32 storage = exec_->alloc_mem(4, ndk::MEMF_PUBLIC);
    if (storage == 0) {
        return otherwise;
    }
    Bus b(*machine_);
    b.w32(storage, otherwise);
    const u32 value = boopsi().get_attr(attr, object, storage) != 0 ? b.r32(storage) : otherwise;
    exec_->free_mem(storage, 4);
    return b.ok() ? value : otherwise;
}

bool ClassLibrary::ghosts_itself(u32 image) {
    return image != 0 && boopsi().is_object(image) && attr_of(image, IA_SupportsDisable) != 0;
}

u32 ClassLibrary::open_font_for(const Tags& t) {
    return (t.tag == ndk::GA_TextAttr || t.tag == IA_Font) && t.data != 0
               ? graphics_->open_font(t.data)
               : 0;
}

u32 ClassLibrary::make_library(void* ctx) {
    ClassLibrary& self = *static_cast<ClassLibrary*>(ctx);
    Exec& exec = *self.exec_;
    self.base_ = exec.make_native_library(self.leaf_, kHombreLibVersion, self.vectors_.data(),
                                          static_cast<u32>(self.vectors_.size()), ctx,
                                          ndk::LIB_SIZE, self.slots_.data());
    if (self.base_ == 0) {
        return 0;
    }
    std::vector<u8> id;
    const auto append = [&id](const char* text) {
        for (; *text != '\0'; ++text) {
            id.push_back(static_cast<u8>(*text));
        }
    };
    append(self.leaf_);
    static_assert(kHombreLibVersion == 60 && kHombreLibRevision == 0);
    append(" 60.0 (Hombre)");
    id.push_back(0);
    const u32 string = exec.alloc_mem(static_cast<u32>(id.size()), ndk::MEMF_PUBLIC);
    if (string != 0) {
        Bus b(*self.machine_);
        for (u32 i = 0; i < id.size(); ++i) {
            b.w8(string + i, id[i]);
        }
        b.w16(self.base_ + ndk::LIB_REVISION, kHombreLibRevision);
        b.w32(self.base_ + ndk::LIB_IDSTRING, string);
    }
    return self.base_;
}

bool ClassLibrary::make_classes() {
    std::vector<u32> made;
    for (u32 i = 0; i < def_count_; ++i) {
        const ClassDef& def = defs_[i];
        const u32 super = boopsi().find_class_named(def.super);
        const u32 cl = super != 0 ? boopsi().make_native_class(def.name, super, def.inst_bytes,
                                                               def.dispatch, this)
                                  : 0;
        if (cl == 0) {
            LogLine().text(leaf_).text(": cannot make ").text(def.name).send();
            return false;
        }
        Bus b(*machine_);
        b.w32(cl + ndk::cl_UserData, base_);
        if (!b.ok()) {
            return false;
        }
        made.push_back(cl);
    }
    classes_ = made;
    return true;
}

bool ClassLibrary::ensure_classes() {
    // Making a class may let other tasks run; one that opens the library
    // then waits for the classes. With several processors it blocks, as the
    // maker may be another's to run.
    const u32 me = exec_->this_task();
    if (making_ && maker_ == me) {
        return false;
    }
    const u64 start = exec_->now_us();
    while (making_ && classes_.empty()) {
        if ((exec_->multiprocessor() || !exec_->yield_in_native()) &&
            (exec_->now_us() - start > kMakeWaitUs || !exec_->sleep_turn(kMakePollUs))) {
            return false;
        }
    }
    if (!classes_.empty()) {
        return true;
    }
    making_ = true;
    maker_ = me;
    const bool made = make_classes();
    making_ = false;
    return made && !native::run_ended(*machine_);
}

void ClassLibrary::open(void* ctx, m68k::Machine& m) {
    ClassLibrary& self = *static_cast<ClassLibrary*>(ctx);
    const u32 base = m.cpu.a[6];
    native::set_result(m, 0);
    if (!self.ensure_classes()) {
        return;
    }
    Bus b(m);
    b.w16(base + ndk::LIB_OPENCNT, b.r16(base + ndk::LIB_OPENCNT) + 1);
    b.w8(base + ndk::LIB_FLAGS, b.r8(base + ndk::LIB_FLAGS) & ~ndk::LIBF_DELEXP);
    if (b.ok()) {
        native::set_result(m, base);
    }
}

bool ClassLibrary::patched(const FunctionDef& f, std::initializer_list<u32> args, u32& result) {
    const u32 slot = f.lvo / ndk::LIB_VECTSIZE - 1;
    if (exec_ == nullptr || slot >= slots_.size() || !exec_->patched(slots_[slot])) {
        return false;
    }
    LibraryCall call;
    u32 i = 0;
    for (const u32 value : args) {
        const u32 reg = static_cast<u32>(f.regs[i++]);
        if (reg < 8) {
            call.d[reg] = value;
        } else {
            call.a[reg - 8] = value;
        }
    }
    const CallResult c = exec_->call_patched(slots_[slot], f, base_, call);
    result = c.d0;
    return c.state != CallState::Refused;
}

GuestTags::GuestTags(m68k::Machine& m, Exec& exec,
                     std::initializer_list<std::pair<u32, u32>> items)
    : exec_(exec) {
    bytes_ = (static_cast<u32>(items.size()) + 1) * tags::kItemBytes;
    at_ = exec.alloc_mem(bytes_, ndk::MEMF_PUBLIC);
    if (at_ == 0) {
        return;
    }
    Bus b(m);
    u32 at = at_;
    for (const auto& [tag, data] : items) {
        b.w32(at, tag);
        b.w32(at + 4, data);
        at += tags::kItemBytes;
    }
    b.w32(at, tags::kTagDone);
    b.w32(at + 4, 0);
}

GuestTags::~GuestTags() {
    if (at_ != 0) {
        exec_.free_mem(at_, bytes_);
    }
}

RpState::RpState(Bus& b, u32 rp)
    : b_(b),
      rp_(rp),
      fg_(rp != 0 ? b.r8(rp + ndk::rp_FgPen) : 0),
      bg_(rp != 0 ? b.r8(rp + ndk::rp_BgPen) : 0),
      mode_(rp != 0 ? b.r8(rp + ndk::rp_DrawMode) : 0),
      x_(rp != 0 ? b.r16(rp + ndk::rp_cp_x) : 0),
      y_(rp != 0 ? b.r16(rp + ndk::rp_cp_y) : 0),
      pattern_(rp != 0 ? b.r32(rp + ndk::rp_AreaPtrn) : 0) {
    if (rp != 0) {
        b.w32(rp + ndk::rp_AreaPtrn, 0);
    }
}

RpState::~RpState() {
    if (rp_ == 0) {
        return;
    }
    b_.w8(rp_ + ndk::rp_FgPen, fg_);
    b_.w8(rp_ + ndk::rp_BgPen, bg_);
    b_.w8(rp_ + ndk::rp_DrawMode, mode_);
    b_.w16(rp_ + ndk::rp_cp_x, x_);
    b_.w16(rp_ + ndk::rp_cp_y, y_);
    b_.w32(rp_ + ndk::rp_AreaPtrn, pattern_);
}

Painter::Painter(Bus& b, Intuition& intuition, Graphics& graphics, u32 rp, u32 draw_info)
    : state_{graphics, rp}, saved_(b, rp) {
    if (rp == 0) {
        return;
    }
    const u32 depth = chrome::rastport_depth(b, rp);
    u16 pens[sysimage::kPenCount]{};
    sysimage::read_pens(b, draw_info, pens);
    if (!b.ok() || depth == 0) {
        return;
    }
    chrome::Skin skin = intuition.gadget_skin(rp);
    if (skin == chrome::Skin::Hombre && !intuition.gadget_chrome_owned(rp)) {
        skin = chrome::Skin::Classic;
    }
    canvas_ = sombrero::make_canvas(chrome::amiga_surface(state_, depth), skin, pens);
    ok_ = true;
}

Rect gadget_box(Bus& b, u32 gadget, u32 info) {
    const i32 domain_width = info != 0 ? word(b, info + ndk::gi_Domain + 4) : 0;
    const i32 domain_height = info != 0 ? word(b, info + ndk::gi_Domain + 6) : 0;
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    i32 x = word(b, gadget + ndk::gg_LeftEdge);
    i32 y = word(b, gadget + ndk::gg_TopEdge);
    i32 width = word(b, gadget + ndk::gg_Width);
    i32 height = word(b, gadget + ndk::gg_Height);
    x += (flags & ndk::GFLG_RELRIGHT) != 0 ? domain_width - 1 : 0;
    y += (flags & ndk::GFLG_RELBOTTOM) != 0 ? domain_height - 1 : 0;
    width += (flags & ndk::GFLG_RELWIDTH) != 0 ? domain_width : 0;
    height += (flags & ndk::GFLG_RELHEIGHT) != 0 ? domain_height : 0;
    return Rect{x, y, x + width - 1, y + height - 1};
}

sombrero::Font font_of(Bus& b, Graphics& graphics, u32 font, u32 draw_info) {
    if (font == 0 && draw_info != 0) {
        font = b.r32(draw_info + kDriFont);
    }
    const Graphics::FontMetrics m = graphics.font_metrics(b.ok() ? font : 0);
    return sombrero::Font{font, m.y_size > 0 ? m.y_size : 8, m.baseline};
}

bool read_text(Bus& b, u32 at, Chars& out) {
    u32 length = 0;
    while (at != 0 && length < kMostText && b.r8(at + length) != 0 && b.ok()) {
        ++length;
    }
    u8* to = nullptr;
    if (!b.ok() || !out.start(length, to)) {
        return false;
    }
    for (u32 i = 0; i < length; ++i) {
        to[i] = static_cast<u8>(b.r8(at + i));
    }
    return b.ok();
}

bool is_of_class(Bus& b, const Boopsi& boopsi, u32 object, u32 cl) {
    ListLoop loop;
    for (u32 at = object != 0 ? boopsi.class_of(object) : 0; at != 0 && !loop.met(at);
         at = b.r32(at + ndk::cl_Super)) {
        if (at == cl) {
            return true;
        }
        if (!b.ok()) {
            break;
        }
    }
    return false;
}

bool GadgetCommon::set(u32 tag, u32 data, u32& new_font) {
    switch (tag) {
    case ndk::GA_TextAttr:
        text_attr = data;
        std::swap(font, new_font);
        return true;
    case GA_ReadOnly:
        read_only = data != 0;
        return true;
    case GA_Underscore:
        underscore = static_cast<u8>(data);
        return true;
    case GA_ActivateKey: {
        key = key_fold(data & 0xFF);
        return true;
    }
    default:
        return false;
    }
}

bool GadgetCommon::set(Bus& b, const Tags& t, u32& new_font) {
    const bool string = t.tag == GA_ActivateKey && t.data > 0xFF;
    return set(t.tag, string ? b.r8(t.data) : t.data, new_font);
}

KeyText key_text(const Chars& chars, u8 underscore) {
    KeyText out{chars, -1};
    u32 mark = 0;
    while (mark + 1 < chars.size() && chars[mark] != underscore) {
        ++mark;
    }
    Chars fresh;
    u8* to = nullptr;
    if (underscore != 0 && mark + 1 < chars.size() && fresh.start(chars.size() - 1, to)) {
        (void)sombrero::strip_key(chars.data(), chars.size(), underscore, to, out.key);
        out.chars = std::move(fresh);
    }
    return out;
}

u32 call_hook(Boopsi& boopsi, u32 hook, u32 object, u32 message) {
    return hook != 0 ? boopsi.coerce_method(hook, object, message) : 0;
}

}
