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

#include "../../boopsi/boopsi.hpp"
#include "../../chrome/chrome_amiga.hpp"
#include "../../exec/exec.hpp"
#include "../../native.hpp"
#include "../../tags.hpp"
#include "../core/paint.hpp"

#include <initializer_list>
#include <vector>

// What the class libraries of ReAction's gadgets and images share. A class
// library is offered by exec under its name, at Hombre's version, and a
// newer copy on disk is preferred. Its first open makes its classes, which
// stay; the vector at LVO -30 hands out the first of them and the
// library's own functions follow.
//
// Objects are guest memory, which programs may write over, and any method
// sent to an object may run a program's code: its class's subclass, or a
// patch. So what a class keeps of its objects it keeps here, in Records, and
// it looks the record up again after every call that may have run such code.

namespace hombre {

class Graphics;
class Intuition;

namespace reaction {

// What the class libraries are given when the system is put together.
struct Host {
    m68k::Machine& machine;
    Exec& exec;
    Intuition& intuition;
    Graphics& graphics;
};

class ClassLibrary {
public:
    struct ClassDef {
        const char* name;   // its public name
        const char* super;  // that of its superclass
        u32 inst_bytes;
        Boopsi::NativeDispatcher dispatch;
    };

    // helper: gives the base, 0 before the library is made
    u32 base() const { return base_; }
    // helper: gives a class, 0 before the first open
    u32 class_ptr(u32 which = 0) const {
        return which < classes_.size() ? classes_[which] : 0;
    }

protected:
    // Registers the library with exec: its name and directory, the classes
    // and its functions from LVO -30 on, which must all stay valid. ctx is
    // what the dispatchers and the functions get; it must be a pointer to
    // this ClassLibrary, whose class owner<T> turns back.
    bool offer(const Host&, const char* leaf, const char* dir, const ClassDef* classes,
               u32 class_count, const NativeVector* functions, u32 function_count);

    template <typename T>
    static T& owner(void* ctx) {
        return *static_cast<T*>(static_cast<ClassLibrary*>(ctx));
    }

    // Whether a patch on the function answered in its place: for the gates,
    // which run their own body otherwise.
    bool patched(const FunctionDef&, std::initializer_list<u32> args, u32& result);

    Boopsi& boopsi() const;

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    Intuition* intuition_ = nullptr;
    Graphics* graphics_ = nullptr;

private:
    static u32 make_library(void* ctx);
    static void open(void* ctx, m68k::Machine& m);
    bool ensure_classes();
    bool make_classes();

    static constexpr u64 kMakeWaitUs = 5000000;
    static constexpr u64 kMakePollUs = 1000;

    const char* leaf_ = nullptr;
    const ClassDef* defs_ = nullptr;
    u32 def_count_ = 0;
    std::vector<NativeVector> vectors_;
    std::vector<FunctionSlot> slots_;
    std::vector<u32> classes_;
    u32 base_ = 0;
    // Whether a task is making the classes, and which.
    bool making_ = false;
    u32 maker_ = 0;
};

// What a class keeps of its objects, by their address. A record's place in
// memory stays good while others come and go, but the record is emptied when
// its object is disposed of: find it again after a call into a program.
template <typename T>
class Records {
public:
    T* find(u32 object) {
        Entry* entry = at(object);
        return entry != nullptr ? &entry->value : nullptr;
    }
    // A fresh record, in the place of one left from an object that was
    // freed without OM_DISPOSE. Null where there is no memory.
    T* add(u32 object) {
        Entry* entry = at(object);
        if (entry == nullptr) {
            entry = entries_.add();
        }
        if (entry == nullptr) {
            return nullptr;
        }
        *entry = Entry{object, T{}};
        return &entry->value;
    }
    void remove(u32 object) {
        entries_.remove_if([object](const Entry& e) { return e.object == object; });
    }
    template <typename Pred>
    u32 find_object(Pred pred) const {
        const Entry* entry = entries_.find_if([&](const Entry& e) { return pred(e.value); });
        return entry != nullptr ? entry->object : 0;
    }

private:
    struct Entry {
        u32 object = 0;
        T value{};
    };
    Entry* at(u32 object) {
        return object == 0 ? nullptr
                           : entries_.find_if([object](const Entry& e) {
                                 return e.object == object;
                             });
    }
    SlotList<Entry> entries_;
};

// The tags of a message's list, from the first to the last:
//     for (Tags t(b, list); t.next();) { switch (t.tag) ... t.data }
class Tags {
public:
    Tags(native::Bus& b, u32 list) : b_(b), at_(list) {}
    bool next() {
        const u32 item = tags::next(b_, at_, budget_);
        if (item == 0) {
            return false;
        }
        tag = b_.r32(item);
        data = b_.r32(item + 4);
        return b_.ok();
    }
    u32 tag = 0;
    u32 data = 0;

private:
    native::Bus& b_;
    u32 at_;
    u32 budget_ = tags::kMaxTagItems;
};

// A tag list in guest memory for as long as this lives.
class GuestTags {
public:
    GuestTags(m68k::Machine&, Exec&, std::initializer_list<std::pair<u32, u32>> items);
    ~GuestTags();
    GuestTags(const GuestTags&) = delete;
    GuestTags& operator=(const GuestTags&) = delete;
    // 0 when there was no memory.
    u32 list() const { return at_; }

private:
    Exec& exec_;
    u32 at_ = 0;
    u32 bytes_ = 0;
};

// The RastPort's pens, draw mode, position and area pattern, put back when
// a drawing is done.
class RpState {
public:
    explicit RpState(native::Bus& b, u32 rp);
    ~RpState();
    RpState(const RpState&) = delete;
    RpState& operator=(const RpState&) = delete;

private:
    native::Bus& b_;
    u32 rp_;
    u32 fg_;
    u32 bg_;
    u32 mode_;
    u32 x_;
    u32 y_;
    u32 pattern_;
};

// The canvas of the core on a RastPort, in the skin of its screen and the
// pens of the DrawInfo, 0 for the default ones. Not to be kept over a call
// into a program: ok tells whether there is a RastPort to draw on at all.
class Painter {
public:
    Painter(native::Bus& b, Intuition&, Graphics&, u32 rp, u32 draw_info);
    bool ok() const { return ok_; }
    const sombrero::Canvas& canvas() const { return canvas_; }

private:
    chrome::AmigaSurface state_;
    sombrero::Canvas canvas_{};
    bool ok_ = false;
    RpState saved_;
};

// A gadget's box in its window, the parts relative to the domain of the
// GadgetInfo resolved. 0 for no GadgetInfo.
Rect gadget_box(native::Bus& b, u32 gadget, u32 info);

// The font to draw in: the one given, else the DrawInfo's, else the built-in.
sombrero::Font font_of(native::Bus& b, Graphics&, u32 font, u32 draw_info);

// Appends the guest string to out, which gets no NUL. False when it cannot
// be read. A string that runs on for kMostText characters ends there.
inline constexpr u32 kMostText = 1u << 16;
bool read_text(native::Bus& b, u32 at, std::vector<u8>& out);

// Whether the object's class is cl or one made from it.
bool is_of_class(native::Bus& b, const Boopsi&, u32 object, u32 cl);

// A hook of a program's, with the object in A2 and the message in A1.
u32 call_hook(Boopsi&, u32 hook, u32 object, u32 message);

}

}
