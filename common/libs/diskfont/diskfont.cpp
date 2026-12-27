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

#include "diskfont_internal.hpp"

#include "../dos/dos_lvo.hpp"
#include "../exec/exec_lvo.hpp"
#include "../graphics/graphics_lvo.hpp"
#include "../raster_text.hpp"
#include "../version.hpp"

#include <algorithm>
#include <new>

// diskfont.library itself: its vectors, its settings, and how OpenDiskFont
// chooses a font.

namespace hombre {

using namespace diskfont_detail;
using native::set_result;

namespace {

constexpr char kName[] = "diskfont.library";
constexpr char kIdString[] = "diskfont.library 60.0\r\n";
constexpr char kVariable[] = "diskfont";

// GetDiskFontCtrl's tags
constexpr u32 kControl = 0x8B000000;
constexpr u32 kXDpi = kControl + 1;
constexpr u32 kYDpi = kControl + 2;
constexpr u32 kXDot = kControl + 3;
constexpr u32 kYDot = kControl + 4;
constexpr u32 kCache = kControl + 5;
constexpr u32 kSortMode = kControl + 6;
constexpr u32 kCacheFlush = kControl + 7;
constexpr u32 kCharset = kControl + 8;

// ObtainCharsetInfo's tags
constexpr u32 kSetNumber = kControl;
constexpr u32 kSetNextNumber = kControl + 1;
constexpr u32 kSetName = kControl + 2;
constexpr u32 kSetMimeName = kControl + 3;
constexpr u32 kSetTable = kControl + 4;

constexpr u32 kLatin1 = 4;       // its IANA number
constexpr u32 kFirstNumber = 3;  // where a walk of the numbers starts
constexpr char kLatin1Name[] = "ISO_8859-1:1987";
constexpr char kLatin1MimeName[] = "ISO-8859-1";
constexpr u32 kNameAt = 256 * 4;
constexpr u32 kMimeNameAt = kNameAt + sizeof kLatin1Name;
constexpr u32 kCharsetBytes = kMimeNameAt + sizeof kLatin1MimeName;

// struct Interrupt, and what a low memory handler answers
constexpr u32 is_Data = 14;
constexpr u32 is_Code = 18;
constexpr u32 Interrupt_SIZEOF = 22;
constexpr u32 kNtInterrupt = 2;
constexpr u32 kDidNothing = 0;
constexpr u32 kAllDone = 0xFFFFFFFF;

constexpr u32 kDrawnStyles = ndk::FSF_UNDERLINED | ndk::FSF_BOLD | ndk::FSF_ITALIC;

bool blank(char c) {
    return c == ' ' || c == '\t' || c == ',' || c == '=' || c == '\n' || c == '\r';
}

// The next word of the text, "" at its end.
Text next_word(const char*& at) {
    while (blank(*at)) {
        ++at;
    }
    Text word;
    while (*at != '\0' && !blank(*at)) {
        word.add(*at++);
    }
    return word;
}

bool number(const Text& word, u32& out) {
    u32 value = 0;
    for (const char* p = word.c_str(); *p != '\0'; ++p) {
        if (*p < '0' || *p > '9' || value > 0xFFFF) {
            return false;
        }
        value = value * 10 + static_cast<u32>(*p - '0');
    }
    out = value;
    return !word.empty() && value != 0 && value <= 0xFFFF;
}

bool is(const Text& word, const char* name) {
    return compare(word.c_str(), name) == 0;
}

}

struct DiskFontNatives {
    static DiskFont& of(void* ctx) { return *static_cast<DiskFont*>(ctx); }

    // Expunge, and the handler exec calls when memory runs short: the
    // library stays, the fonts nobody has open go. A handler is called with
    // exec's base in A6.
    static void expunge(void* ctx, Machine& m) {
        DiskFont& d = of(ctx);
        const bool handler = m.cpu.a[6] != d.base_;
        const u32 gone = d.free_unused();
        set_result(m, handler && gone != 0 ? kAllDone : kDidNothing);
    }

    // OpenDiskFont(textAttr A0)
    static void open_disk_font(void* ctx, Machine& m) {
        set_result(m, of(ctx).open_font(m.cpu.a[0]));
    }

    // AvailFonts(buffer A0, bufBytes D0, flags D1): how many bytes were
    // missing.
    static void avail_fonts(void* ctx, Machine& m) {
        set_result(m, of(ctx).avail_fonts(m.cpu.a[0], m.cpu.d[0], m.cpu.d[1]));
    }

    // NewFontContents(fontsLock A0, fontName A1)
    static void new_font_contents(void* ctx, Machine& m) {
        set_result(m, of(ctx).new_contents(m.cpu.a[0], m.cpu.a[1]));
    }

    // DisposeFontContents(fontContentsHeader A1)
    static void dispose_font_contents(void* ctx, Machine& m) {
        of(ctx).dispose_contents(m.cpu.a[1]);
    }

    // NewScaledDiskFont(sourceFont A0, destTextAttr A1)
    static void new_scaled_disk_font(void* ctx, Machine& m) {
        set_result(m, of(ctx).new_scaled(m.cpu.a[0], m.cpu.a[1]));
    }

    // GetDiskFontCtrl(tagid D0)
    static void get_disk_font_ctrl(void* ctx, Machine& m) {
        DiskFont& d = of(ctx);
        d.read_settings();
        set_result(m, d.control(m.cpu.d[0]));
    }

    // SetDiskFontCtrlA(taglist A0)
    static void set_disk_font_ctrl(void* ctx, Machine& m) {
        DiskFont& d = of(ctx);
        d.read_settings();
        Bus b(m);
        const std::vector<Tag> tags = read_tags(b, m.cpu.a[0]);
        if (b.ok()) {
            for (const Tag& t : tags) {
                d.set_control(t.tag, t.data);
            }
        }
    }

    // EOpenEngine(EEngine A0): TRUE when the engine library gave a glyph
    // engine.
    static void open_engine(void* ctx, Machine& m) {
        set_result(m, of(ctx).open_engine(m.cpu.a[0]) ? 1 : 0);
    }

    // ECloseEngine(EEngine A0)
    static void close_engine(void* ctx, Machine& m) { of(ctx).close_engine(m.cpu.a[0]); }

    // ESetInfoA, EObtainInfoA and EReleaseInfoA(EEngine A0, tagList A1): the
    // engine's own function, tags this library does not know included.
    static void set_info(void* ctx, Machine& m) { engine_info(ctx, m, 42); }
    static void obtain_info(void* ctx, Machine& m) { engine_info(ctx, m, 48); }
    static void release_info(void* ctx, Machine& m) { engine_info(ctx, m, 54); }

    static void engine_info(void* ctx, Machine& m, u32 lvo) {
        set_result(m, of(ctx).engine_call(m.cpu.a[0], lvo, m.cpu.a[1]));
    }

    // OpenOutlineFont(name A0, list A1, flags D0)
    static void open_outline_font(void* ctx, Machine& m) {
        set_result(m, of(ctx).open_outline(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0]));
    }

    // CloseOutlineFont(olf A0, list A1)
    static void close_outline_font(void* ctx, Machine& m) {
        of(ctx).close_outline(m.cpu.a[0], m.cpu.a[1]);
    }

    // WriteFontContents(fontsLock A0, fontName A1, fontContentsHeader A2):
    // TRUE when the file was written.
    static void write_font_contents(void* ctx, Machine& m) {
        set_result(m, of(ctx).write_contents(m.cpu.a[0], m.cpu.a[1], m.cpu.a[2]) ? 1 : 0);
    }

    // WriteDiskFontHeaderA(font A0, fileName A1, tagList A2): TRUE when the
    // file was written.
    static void write_disk_font_header(void* ctx, Machine& m) {
        Bus b(m);
        Text path;
        const u32 font = m.cpu.a[0];
        const bool named = read_text(b, m.cpu.a[1], path);
        set_result(m, named && of(ctx).write_font(font, path.c_str(), m.cpu.a[2]) ? 1 : 0);
    }

    // ObtainCharsetInfo(knownTag D0, knownValue D1, wantedTag D2)
    static void obtain_charset_info(void* ctx, Machine& m) {
        set_result(m, of(ctx).charset_info(m.cpu.d[0], m.cpu.d[1], m.cpu.d[2]));
    }
};

namespace {

struct Function {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr Function kFunctions[] = {
    {lib_lvo::Expunge, DiskFontNatives::expunge, "Expunge"},
    {diskfont_lvo::OpenDiskFont, DiskFontNatives::open_disk_font, "OpenDiskFont"},
    {diskfont_lvo::AvailFonts, DiskFontNatives::avail_fonts, "AvailFonts"},
    {diskfont_lvo::NewFontContents, DiskFontNatives::new_font_contents, "NewFontContents"},
    {diskfont_lvo::DisposeFontContents, DiskFontNatives::dispose_font_contents,
     "DisposeFontContents"},
    {diskfont_lvo::NewScaledDiskFont, DiskFontNatives::new_scaled_disk_font,
     "NewScaledDiskFont"},
    {diskfont_lvo::GetDiskFontCtrl, DiskFontNatives::get_disk_font_ctrl, "GetDiskFontCtrl"},
    {diskfont_lvo::SetDiskFontCtrlA, DiskFontNatives::set_disk_font_ctrl, "SetDiskFontCtrlA"},
    {diskfont_lvo::EOpenEngine, DiskFontNatives::open_engine, "EOpenEngine"},
    {diskfont_lvo::ECloseEngine, DiskFontNatives::close_engine, "ECloseEngine"},
    {diskfont_lvo::ESetInfoA, DiskFontNatives::set_info, "ESetInfoA"},
    {diskfont_lvo::EObtainInfoA, DiskFontNatives::obtain_info, "EObtainInfoA"},
    {diskfont_lvo::EReleaseInfoA, DiskFontNatives::release_info, "EReleaseInfoA"},
    {diskfont_lvo::OpenOutlineFont, DiskFontNatives::open_outline_font, "OpenOutlineFont"},
    {diskfont_lvo::CloseOutlineFont, DiskFontNatives::close_outline_font, "CloseOutlineFont"},
    {diskfont_lvo::WriteFontContents, DiskFontNatives::write_font_contents,
     "WriteFontContents"},
    {diskfont_lvo::WriteDiskFontHeaderA, DiskFontNatives::write_disk_font_header,
     "WriteDiskFontHeaderA"},
    {diskfont_lvo::ObtainCharsetInfo, DiskFontNatives::obtain_charset_info,
     "ObtainCharsetInfo"},
};

}

bool DiskFont::init(Machine& m, Exec& exec, Dos& dos, Graphics& graphics) {
    machine_ = &m;
    exec_ = &exec;
    dos_ = &dos;
    graphics_ = &graphics;
    base_ = 0;
    settings_ = Settings{};
    charset_ = 0;
    delete state_;
    state_ = new (std::nothrow) State;
    if (state_ == nullptr) {
        return false;
    }
    for (NativeVector& v : vectors_) {
        v = NativeVector{nullptr, nullptr};
    }
    for (const Function& f : kFunctions) {
        vectors_[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    GuestBlock id(exec);
    GuestBlock handler(exec);
    if (!id.allocate(sizeof kIdString) || !handler.allocate(Interrupt_SIZEOF)) {
        return false;
    }
    const u32 base = exec.make_native_library(kName, kHombreLibVersion, vectors_, kVectors, this);
    if (base == 0) {
        return false;
    }
    Bus b(m);
    write_text(b, id.address(), kIdString);
    b.w16(base + ndk::LIB_REVISION, kHombreLibRevision);
    b.w32(base + ndk::LIB_IDSTRING, id.address());
    b.w8(handler.address() + ndk::LN_TYPE, kNtInterrupt);
    b.w32(handler.address() + ndk::LN_NAME, b.r32(base + ndk::LN_NAME));
    b.w32(handler.address() + is_Data, base);
    b.w32(handler.address() + is_Code, base - lib_lvo::Expunge);
    if (!b.ok()) {
        return false;
    }
    base_ = base;
    id.keep();
    LibraryCall args;
    args.a[1] = handler.keep();
    call(exec.exec_base(), exec_lvo::AddMemHandler, args);
    return true;
}

bool DiskFont::ended() const {
    return native::run_ended(*machine_);
}

u32 DiskFont::call(u32 base, u32 lvo, const LibraryCall& args) {
    u32 d0 = 0;
    return exec_->call_library(base, lvo, args, d0) ? d0 : 0;
}

// --- settings --------------------------------------------------------------

// ENV:diskfont is read again whenever its text has changed, so that it counts
// however late the start script fills ENV:, and SetDiskFontCtrlA's values stay
// until it does.
void DiskFont::read_settings() {
    char text[256];
    const u32 error = dos_->last_error(exec_->this_task());
    if (dos_->get_var(kVariable, text, sizeof text, ndk::GVF_GLOBAL_ONLY) < 0) {
        text[0] = '\0';
    }
    dos_->set_last_error(error);
    if (ended() || compare(text, state_->env.c_str()) == 0) {
        return;
    }
    state_->env = Text(text);
    apply_settings(text);
}

void DiskFont::apply_settings(const char* text) {
    struct Number {
        const char* name;
        u32 tag;
    };
    constexpr Number kNumbers[] = {
        {"XDPI", kXDpi}, {"YDPI", kYDpi}, {"XDOTP", kXDot}, {"YDOTP", kYDot},
    };
    for (Text word = next_word(text); !word.empty(); word = next_word(text)) {
        for (const Number& n : kNumbers) {
            u32 value = 0;
            if (is(word, n.name) && number(next_word(text), value)) {
                set_control(n.tag, value);
            }
        }
        if (is(word, "CACHE")) {
            const Text value = next_word(text);
            settings_.cache = is(value, "YES") || is(value, "ON") || is(value, "TRUE") ||
                              is(value, "1");
        } else if (is(word, "ASCENDING") || is(word, "ASC")) {
            settings_.sort = 1;
        } else if (is(word, "DESCENDING") || is(word, "DES") || is(word, "DESC")) {
            settings_.sort = -1;
        }
    }
}

void DiskFont::set_control(u32 tag, u32 data) {
    const bool usable = data != 0 && data <= 0xFFFF;
    if (tag == kXDpi && usable) {
        settings_.x_dpi = data;
    } else if (tag == kYDpi && usable) {
        settings_.y_dpi = data;
    } else if (tag == kXDot && usable) {
        settings_.x_dot = data;
    } else if (tag == kYDot && usable) {
        settings_.y_dot = data;
    } else if (tag == kCache) {
        settings_.cache = data != 0;
    } else if (tag == kSortMode) {
        const i32 mode = static_cast<i32>(data);
        settings_.sort = mode > 0 ? 1 : mode < 0 ? -1 : 0;
    }
    if ((tag == kCacheFlush && data != 0) || (tag == kCache && data == 0)) {
        state_->cache.clear();
    }
}

u32 DiskFont::control(u32 tag) const {
    switch (tag) {
    case kXDpi: return settings_.x_dpi;
    case kYDpi: return settings_.y_dpi;
    case kXDot: return settings_.x_dot;
    case kYDot: return settings_.y_dot;
    case kCache: return settings_.cache ? 1 : 0;
    case kSortMode: return static_cast<u32>(settings_.sort);
    case kCharset: return kLatin1;
    default: return 0;
    }
}

u32 DiskFont::charset_info(u32 known_tag, u32 known, u32 wanted) {
    Bus b(*machine_);
    if (known_tag == kSetNumber && wanted == kSetNextNumber) {
        return known >= kFirstNumber && known < kLatin1 ? kLatin1 : 0;
    }
    bool latin1 = known_tag == kSetNumber && known == kLatin1;
    if (known_tag == kSetName || known_tag == kSetMimeName) {
        Text name;
        latin1 = read_text(b, known, name) &&
                 compare(name.c_str(), known_tag == kSetName ? kLatin1Name : kLatin1MimeName) == 0;
    }
    if (!latin1) {
        return 0;
    }
    if (charset_ == 0) {
        const InternalCall own(*exec_);
        GuestBlock block(*exec_);
        if (!block.allocate(kCharsetBytes)) {
            return 0;
        }
        for (u32 c = 0; c < 256; ++c) {
            b.w32(block.address() + c * 4, c);
        }
        write_text(b, block.address() + kNameAt, kLatin1Name);
        write_text(b, block.address() + kMimeNameAt, kLatin1MimeName);
        charset_ = block.keep();
    }
    switch (wanted) {
    case kSetNumber: return kLatin1;
    case kSetName: return charset_ + kNameAt;
    case kSetMimeName: return charset_ + kMimeNameAt;
    case kSetTable: return charset_;
    default: return 0;
    }
}

// --- OpenDiskFont ----------------------------------------------------------

bool DiskFont::read_request(u32 attr, Request& out) {
    Bus b(*machine_);
    if (attr == 0) {
        return false;
    }
    const u32 name = b.r32(attr + ndk::ta_Name);
    out.y_size = b.r16(attr + ndk::ta_YSize);
    out.style = b.r8(attr + ndk::ta_Style);
    out.flags = b.r8(attr + ndk::ta_Flags);
    Text given;
    if (!read_text(b, name, given) || out.y_size == 0) {
        return false;
    }
    if (!out.attrs.allocate(kRequestBytes)) {
        out.no_memory = true;
        return false;
    }
    u32 list = 0;
    if ((out.style & ndk::FSF_TAGGED) != 0) {
        list = b.r32(attr + tta_Tags);
        out.dpi = device_dpi(read_tags(b, list));
    }
    u32 file = 0;
    for (u32 i = 0; i < given.size(); ++i) {
        const char c = given.c_str()[i];
        file = c == ':' || c == '/' ? i + 1 : file;
    }
    out.name = Text(given.c_str() + file);
    given.cut(file);
    out.dir = given;
    const u32 at = out.attrs.address();
    b.w32(at + ndk::ta_Name, name + file);
    b.w16(at + ndk::ta_YSize, out.y_size);
    b.w8(at + ndk::ta_Style, out.style);
    b.w8(at + ndk::ta_Flags, out.flags);
    b.w32(at + tta_Tags, list);
    return b.ok() && !out.name.empty();
}

u32 DiskFont::weigh(const Request& request, u32 y_size, u32 style, u32 flags) {
    Bus b(*machine_);
    const u32 at = request.attrs.address() + kWeighedAttr;
    b.w32(at + ndk::ta_Name, b.r32(request.attrs.address() + ndk::ta_Name));
    b.w16(at + ndk::ta_YSize, y_size);
    b.w8(at + ndk::ta_Style, style & ~ndk::FSF_TAGGED);
    b.w8(at + ndk::ta_Flags, flags);
    LibraryCall args;
    args.a[0] = request.attrs.address();
    args.a[1] = at;
    return call(graphics_->graphics_base(), graphics_lvo::WeighTAMatch, args) & 0xFFFF;
}

// A request that names no shape of dots takes a designed font of any, but one
// made for others only when its dots are square, or when it was made for such
// a request.
bool DiskFont::dots_suit(u32 font, u32 wanted_dpi) const {
    Bus b(*machine_);
    const u32 has = device_dpi(read_tags(b, graphics_->font_tags(font)));
    if (wanted_dpi != 0 || (b.r8(font + ndk::tf_Flags) & ndk::FPF_DESIGNED) != 0) {
        return same_aspect(wanted_dpi, has);
    }
    return same_aspect(kSquareDpi, has) ||
           std::any_of(state_->loaded.begin(), state_->loaded.end(),
                       [font](const Loaded& l) { return l.font == font && l.any_dots; });
}

// The font in memory that answers the request best, opened: one that fits its
// height and the shape of its dots before one that does not, which must be a
// designed font to be scaled from. 0 for none.
u32 DiskFont::font_in_memory(const Request& request, bool& fits, u32& weight) {
    Bus b(*machine_);
    // The fonts of the name, held: a patch on WeighTAMatch may run others,
    // who take fonts off the list when memory is short.
    std::vector<u32> fonts;
    ListLoop loop;
    u32 font = b.r32(graphics_->graphics_base() + gb_TextFonts + ndk::LH_HEAD);
    while (font != 0 && b.ok() && !loop.met(font)) {
        const u32 next = b.r32(font + ndk::LN_SUCC);
        if (next == 0) {
            break;
        }
        Text name;
        if (read_text(b, b.r32(font + ndk::LN_NAME), name) &&
            compare(name.c_str(), request.name.c_str()) == 0) {
            graphics_->hold_font(font);
            fonts.push_back(font);
        }
        font = next;
    }
    u32 best = 0;
    fits = false;
    weight = 0;
    for (const u32 candidate : fonts) {
        const u32 flags = b.r8(candidate + ndk::tf_Flags);
        const bool designed = (flags & ndk::FPF_DESIGNED) != 0;
        if ((flags & ndk::FPF_REMOVED) != 0 || (request.designed() && !designed)) {
            continue;
        }
        const u32 y_size = b.r16(candidate + ndk::tf_YSize);
        const bool fitting = y_size == request.y_size && dots_suit(candidate, request.dpi);
        if (!designed && !fitting) {
            continue;
        }
        const u32 rated = weigh(request, y_size, b.r8(candidate + ndk::tf_Style), flags);
        if (rated != 0 && (best == 0 || (fitting && !fits) || (fitting == fits && rated > weight))) {
            best = candidate;
            fits = fitting;
            weight = rated;
        }
    }
    best = b.ok() && !ended() ? best : 0;
    for (const u32 candidate : fonts) {
        if (candidate != best) {
            graphics_->let_go_font(candidate);
        }
    }
    return best;
}

// When a font that is there does not open, memory may be short: the fonts
// nobody has open go and it is tried once more.
u32 DiskFont::open_font(u32 attr) {
    const InternalCall own(*exec_);
    read_settings();
    for (bool again = false;; again = true) {
        Request request(*exec_);
        bool absent = false;
        const bool asked = read_request(attr, request);
        const u32 font = asked ? find_font(request, absent) : 0;
        if (font != 0 || absent || again || (!asked && !request.no_memory) || ended() ||
            free_unused() == 0) {
            return font;
        }
    }
}

u32 DiskFont::find_font(const Request& request, bool& absent) {
    bool fits = false;
    u32 weight = 0;
    // Let go when the program ends in one of the calls below.
    HeldFont font(*graphics_, font_in_memory(request, fits, weight));
    if (ended()) {
        return 0;
    }
    if (font.font() != 0 && fits && weight == kExactMatch) {
        return font.keep();
    }

    std::vector<Text> dirs;
    if (request.dir.empty()) {
        dirs = font_directories();
    } else {
        dirs.push_back(full_directory(request.dir));
    }
    std::vector<Family> families;
    absent = !dirs.empty();
    for (const Text& dir : dirs) {
        const Text outline =
            joined(dir.c_str(), with_suffix(request.name, kOutlineSuffix).c_str());
        const bool has_outline =
            dos_->examine(outline.c_str()).kind == Dos::TargetKind::File;
        Family family;
        if (read_family(dir.c_str(), request.name.c_str(), has_outline, family)) {
            families.push_back(family);
        }
        absent = absent && dos_->examine(joined(dir.c_str(), request.name.c_str()).c_str())
                                   .kind != Dos::TargetKind::File;
    }

    // The bitmap fonts on disk, each weighed once, the best first; only those
    // better than the font in memory.
    struct Choice {
        const Family* family;
        const Size* size;
        bool fits;
        u32 weight;

        bool better_than(bool other_fits, u32 other_weight) const {
            return fits != other_fits ? fits : weight > other_weight;
        }
    };
    std::vector<Choice> choices;
    const u32 kept_weight = font.font() != 0 ? weight : 0;
    for (const Family& family : families) {
        for (const Size& size : family.sizes) {
            if (size.outline || ended()) {
                continue;
            }
            const bool fitting = size.y_size == request.y_size &&
                                 same_aspect(request.dpi, device_dpi(size.tags));
            const Choice choice{&family, &size, fitting,
                                weigh(request, size.y_size, size.style, size.flags)};
            if (choice.better_than(fits, kept_weight)) {
                choices.push_back(choice);
            }
        }
    }
    std::stable_sort(choices.begin(), choices.end(), [](const Choice& x, const Choice& y) {
        return x.better_than(y.fits, y.weight);
    });

    // Whether the engines were asked for the height, and for more styles.
    bool tried_height = false;
    bool tried_styles = false;
    for (usize next = 0; !ended(); ++next) {
        const Choice* best = next < choices.size() ? &choices[next] : nullptr;
        const bool best_fits = best != nullptr ? best->fits : fits;
        const u32 best_style = best != nullptr ? best->size->style
                               : font.font() != 0
                                   ? Bus(*machine_).r8(font.font() + ndk::tf_Style)
                                   : 0;
        const u32 missing = best_fits ? request.style & kDrawnStyles & ~best_style : 0;
        bool& tried = best_fits ? tried_styles : tried_height;
        if ((!best_fits || missing != 0) && !request.designed() && !tried) {
            tried = true;
            for (const Family& family : families) {
                const u32 made = family.outline ? draw_outline(family, request, missing) : 0;
                if (made != 0) {
                    font.replace(made);
                    return ended() ? 0 : font.keep();
                }
            }
        }
        if (best == nullptr) {
            break;
        }
        const Text path = joined(best->family->dir.c_str(), best->size->file.c_str());
        const u32 loaded = load_font(path.c_str(), request.name.c_str());
        if (loaded == 0) {
            continue;
        }
        font.replace(loaded);
        Bus b(*machine_);
        fits = b.r16(loaded + ndk::tf_YSize) == request.y_size &&
               same_aspect(request.dpi, device_dpi(read_tags(b, graphics_->font_tags(loaded))));
        break;
    }
    if (ended()) {
        return 0;
    }
    if (font.font() == 0 || fits || request.designed()) {
        return font.keep();
    }

    Bus b(*machine_);
    const u32 from_dpi = device_dpi(read_tags(b, graphics_->font_tags(font.font())));
    Built built;
    const auto scaled_to_fit = [&] {
        return scale(font.font(), request.y_size, from_dpi, request.dpi, request.name.c_str(),
                     built);
    };
    if (!scaled_to_fit() && (request.y_size > raster::kMaxFontRows || free_unused() == 0 ||
                             !scaled_to_fit())) {
        return ended() ? 0 : font.keep();
    }
    std::vector<Tag> tags;
    if (request.dpi != 0 || from_dpi != 0) {
        tags.push_back(Tag{kDeviceDpi, request.dpi != 0 ? request.dpi : from_dpi});
    }
    const u32 scaled =
        adopt(built.seglist, built.header, built.font, request.name.c_str(), "", tags,
              request.dpi == 0);
    if (scaled != 0) {
        font.replace(scaled);
    }
    return ended() ? 0 : font.keep();
}

u32 DiskFont::free_unused() {
    const InternalCall own(*exec_);
    Bus b(*machine_);
    const u32 gfx = graphics_->graphics_base();
    std::vector<Loaded> unused;
    for (u32 i = 0; i < state_->loaded.size();) {
        if (b.r16(state_->loaded[i].font + ndk::tf_Accessors) == 0 && b.ok()) {
            unused.push_back(state_->loaded[i]);
            state_->loaded.erase(state_->loaded.begin() + i);
        } else {
            ++i;
        }
    }
    u32 gone = 0;
    for (const Loaded& l : unused) {
        LibraryCall remove;
        remove.a[1] = l.font;
        call(gfx, graphics_lvo::RemFont, remove);
        // Opened meanwhile, or not taken off the list: it stays.
        if ((b.r8(l.font + ndk::tf_Flags) & ndk::FPF_REMOVED) == 0 ||
            b.r16(l.font + ndk::tf_Accessors) != 0) {
            state_->loaded.push_back(l);
            continue;
        }
        LibraryCall strip;
        strip.a[0] = l.font;
        call(gfx, graphics_lvo::StripFont, strip);
        dos_->unload_seg(l.seglist);
        if (l.name != 0) {
            exec_->free_mem(l.name, l.name_bytes);
        }
        ++gone;
    }
    return gone;
}

}
