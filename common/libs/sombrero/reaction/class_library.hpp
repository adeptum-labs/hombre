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
#include "../core/shared.hpp"

#include <initializer_list>
#include <utility>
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

class ClickTab;
class Graphics;
class Intuition;

namespace reaction {

class Bevel;
class Clip;
class Layout;
class Tags;

// What the class libraries are given when the system is put together. The
// classes a program has not opened are there all the same.
struct Host {
    m68k::Machine& machine;
    Exec& exec;
    Intuition& intuition;
    Graphics& graphics;
    Bevel* bevel = nullptr;
    Layout* layout = nullptr;
    ClickTab* tabs = nullptr;
    Clip* clip = nullptr;
};

inline constexpr u32 kGetClassLvo = 30;

using sombrero::height_of;
using sombrero::width_of;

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
    // Whether the object is of one of the library's classes, or of a class
    // of a program's made from it, and paints all of its box.
    // helper: for the group round it
    bool paints_whole(u32 object);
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
    // Whether the gadget is to be seen in its window: not when it is on a
    // page that is not the current one.
    bool shown(u32 gadget) const;
    // GM_RENDER to the gadget from its own class or one below, for a change
    // that comes with a GadgetInfo. It may run a program's code.
    void redraw(native::Bus& b, u32 gadget, u32 info);
    // An object of the class is disposed of: no group is to keep it. To be
    // called on OM_DISPOSE, after its record is gone.
    void gone(u32 object);
    // OM_GET through the object's class.
    u32 attr_of(u32 object, u32 attr, u32 otherwise = 0);
    // Whether the image is an object that has a look of its own when it is
    // disabled, and needs no dots over it.
    bool ghosts_itself(u32 image);
    // The font of a GA_TextAttr or IA_Font item, 0 for other tags.
    u32 open_font_for(const Tags&);

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    Intuition* intuition_ = nullptr;
    Graphics* graphics_ = nullptr;
    Bevel* bevel_ = nullptr;
    Layout* layout_ = nullptr;
    ClickTab* tabs_ = nullptr;
    // Tells of an object of the class whether it paints all of its box;
    // null when each does. A group clears the box of one that does not.
    bool (*covers_)(void* ctx, u32 object) = nullptr;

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
// its object is disposed of: find it again after a call into a program. As
// a program makes as many objects as it likes, they are found by a hash.
template <typename T>
class Records {
public:
    constexpr Records() = default;
    ~Records() { release(); }
    Records(const Records&) = delete;
    Records& operator=(const Records&) = delete;

    void clear() {
        release();
        buckets_ = {};
        spare_ = nullptr;
        count_ = 0;
    }
    T* find(u32 object) {
        if (object == 0 || buckets_.empty()) {
            return nullptr;
        }
        for (Entry* e = buckets_[bucket(object)]; e != nullptr; e = e->next) {
            if (e->object == object) {
                return &e->value;
            }
        }
        return nullptr;
    }
    const T* find(u32 object) const { return const_cast<Records*>(this)->find(object); }
    // A fresh record, in the place of one left from an object that was
    // freed without OM_DISPOSE. Null where there is no memory.
    T* add(u32 object) {
        if (T* left = find(object); left != nullptr) {
            *left = T{};
            return left;
        }
        // Without memory for more buckets the ones there are must do.
        if (count_ >= buckets_.size() && !grow() && buckets_.empty()) {
            return nullptr;
        }
        Entry* entry = spare_;
        if (entry != nullptr) {
            spare_ = entry->next;
        } else if (void* room = TableMemory::take(sizeof(Entry)); room != nullptr) {
            entry = ::new (room) Entry();
        } else {
            return nullptr;
        }
        Entry*& first = buckets_[bucket(object)];
        entry->object = object;
        entry->next = first;
        first = entry;
        ++count_;
        return &entry->value;
    }
    void remove(u32 object) {
        if (buckets_.empty()) {
            return;
        }
        for (Entry** at = &buckets_[bucket(object)]; *at != nullptr; at = &(*at)->next) {
            Entry* const entry = *at;
            if (entry->object == object) {
                *at = entry->next;
                --count_;
                entry->object = 0;
                entry->value = T{};
                entry->next = spare_;
                spare_ = entry;
                return;
            }
        }
    }

private:
    struct Entry {
        Entry* next = nullptr;
        u32 object = 0;
        T value{};
    };

    // Objects are longs in memory: their low bits say nothing.
    u32 bucket(u32 object) const {
        return (object >> 2) * 2654435761u >> 7 & (buckets_.size() - 1);
    }
    bool grow() {
        NothrowArray<Entry*> more;
        if (!more.resize(buckets_.empty() ? 64 : buckets_.size() * 2, nullptr)) {
            return false;
        }
        std::swap(buckets_, more);
        for (Entry* e : more) {
            while (e != nullptr) {
                Entry* const next = e->next;
                Entry*& first = buckets_[bucket(e->object)];
                e->next = first;
                first = e;
                e = next;
            }
        }
        return true;
    }
    static void give(Entry* e) {
        while (e != nullptr) {
            Entry* const next = e->next;
            e->~Entry();
            TableMemory::give(e);
            e = next;
        }
    }
    void release() {
        for (Entry* e : buckets_) {
            give(e);
        }
        give(spare_);
    }

    NothrowArray<Entry*> buckets_;  // a power of two of them
    Entry* spare_ = nullptr;
    u32 count_ = 0;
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

// A signed word of guest memory.
inline i32 word(native::Bus& b, u32 at) {
    return static_cast<i32>(static_cast<__INT16_TYPE__>(b.r16(at)));
}

// A pen attribute's value, -1 for the ~0 that stands for the usual pen in a
// long or a word.
constexpr i32 pen_value(u32 data) {
    return data == 0xFFFFFFFF || data == 0xFFFF ? -1 : static_cast<i32>(data & 0xFF);
}

// A gadget's box in its window, the parts relative to the domain of the
// GadgetInfo resolved. 0 for no GadgetInfo.
Rect gadget_box(native::Bus& b, u32 gadget, u32 info);

// The font to draw in: the one given, else the DrawInfo's, else the built-in.
sombrero::Font font_of(native::Bus& b, Graphics&, u32 font, u32 draw_info);

using sombrero::Chars;

// The guest string without its NUL. False when it cannot be read or there is
// no memory for it. A string that runs on for kMostText characters ends
// there.
inline constexpr u32 kMostText = 1u << 16;
bool read_text(native::Bus& b, u32 at, Chars& out);

// Whether the object's class is cl or one made from it.
bool is_of_class(native::Bus& b, const Boopsi&, u32 object, u32 cl);

// What the gadget classes have in common besides gadgetclass's attributes.
struct GadgetCommon {
    u32 text_attr = 0;
    u32 font = 0;  // opened for the TextAttr
    bool read_only = false;
    u8 underscore = '_';
    u8 key = 0;    // GA_ActivateKey

    // Takes the attribute if it is one of these. font is what open_font_for
    // gave for it; the font to close in turn comes back in it.
    bool set(u32 tag, u32 data, u32& font);
    // The same for the item, whose GA_ActivateKey names the key in a string.
    bool set(native::Bus& b, const Tags&, u32& font);
};

// The character typed, without its case.
constexpr u8 key_fold(u32 c) {
    return static_cast<u8>((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)
                               ? c + 0x20
                               : c);
}

// The characters of a label without the mark of its key, and where that is.
struct KeyText {
    Chars chars;
    i32 key = -1;
    sombrero::Text text() const { return {chars.data(), chars.size(), key}; }
    // The key's character as key_fold gives it, 0 without one.
    u8 letter() const { return key >= 0 ? key_fold(chars[static_cast<u32>(key)]) : u8{0}; }
};
// With no memory to take the mark out, the characters as they are.
KeyText key_text(const Chars& chars, u8 underscore);

// A hook of a program's, with the object in A2 and the message in A1.
u32 call_hook(Boopsi&, u32 hook, u32 object, u32 message);

}

}
