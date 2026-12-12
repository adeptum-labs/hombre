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

#include "intuition.hpp"

#include "../../hardware/video_timing.hpp"
#include "../../hid_mouse.hpp"
#include "../chrome.hpp"
#include "../chrome_amiga.hpp"
#include "../chrome_paint.hpp"
#include "../chrome_skins.hpp"
#include "../chrome_palette.hpp"
#include "../display_modes.hpp"
#include "../exec/exec.hpp"
#include "../graphics.hpp"
#include "../keymap_library/keymap_library.hpp"
#include "../lock_set.hpp"
#include "../raster.hpp"
#include "../screen_stack.hpp"
#include "../sysimage.hpp"
#include "../tags.hpp"
#include "../utility/utility.hpp"
#include "../version.hpp"

#include <algorithm>
#include <utility>

namespace hombre {

using m68k::Machine;
using native::Bus;
using i16 = __INT16_TYPE__;

namespace {

// Holds the display's reading of the planes for as long as it lives.
class HeldPlanes {
public:
    explicit HeldPlanes(PlaneHold hold) : hold_(hold) { set(true); }
    ~HeldPlanes() { set(false); }
    HeldPlanes(const HeldPlanes&) = delete;
    HeldPlanes& operator=(const HeldPlanes&) = delete;

private:
    void set(bool on) {
        if (hold_.hold != nullptr) {
            hold_.hold(hold_.ctx, on);
        }
    }
    PlaneHold hold_;
};

// The pixels of screens and windows, and what a window hides, come cleared
// from the top of their memory. Hombre's displays take far more chip
// memory than an Amiga's did, and from the top they leave its low part
// free, as a program written for a 512K machine expects when it writes
// to fixed addresses there.
constexpr u32 kDisplayMemory = ndk::MEMF_CLEAR | ndk::MEMF_REVERSE;

// The pixels of a screen go back where they came from: the video memory
// window, or exec.
void free_display_pixels(Exec& exec, Graphics& graphics, u32 address, u32 bytes) {
    if (!graphics.free_video_memory(address)) {
        exec.free_mem(address, bytes);
    }
}

// Two clicks this close together make a double click: 1.02 seconds, as
// the 3.1 Devs:system-configuration has it.
constexpr u64 kDoubleClickUs = 1020000;

// struct InputEvent (devices/inputevent.h) and the mouse codes a custom
// gadget gets.
constexpr u32 ie_Class = 4;
constexpr u32 ie_Code = 6;
constexpr u32 ie_Qualifier = 8;
constexpr u32 kEventBytes = 24;  // the InputEvent, then the termination long
constexpr u32 kTermination = 24;
constexpr u32 IECLASS_RAWKEY = 1;
constexpr u32 IECLASS_RAWMOUSE = 2;
constexpr u32 IECLASS_TIMER = 6;
constexpr u32 IECODE_LBUTTON = 0x68;
constexpr u32 IECODE_RBUTTON = 0x69;
constexpr u32 IECODE_UP_PREFIX = 0x80;
constexpr u32 IECODE_NOBUTTON = 0xFF;
constexpr u32 IEQUALIFIER_LEFTBUTTON = 0x4000;
constexpr u32 IEQUALIFIER_RBUTTON = 0x2000;
constexpr u16 IEQUALIFIER_LALT = 0x0010;
constexpr u16 IEQUALIFIER_RALT = 0x0020;
constexpr u16 IEQUALIFIER_LCOMMAND = 0x0040;
constexpr u16 IEQUALIFIER_RCOMMAND = 0x0080;
constexpr u16 IEQUALIFIER_REPEAT = 0x0200;

// A command key's letter in either case, among those of Latin-1.
constexpr u8 lower_case(u8 c) {
    const bool upper = (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7);
    return upper ? static_cast<u8>(c + 0x20) : c;
}

// The instance data of propgclass, laid out with the class.
constexpr u32 kPropClassBytes = 44;

// The instance data of strgclass, laid out with the class.
constexpr u32 kStrgClassBytes = 92;

// The instance data of frameiclass: its IA_FrameType and its flags.
constexpr u32 frame_Type = 0;
constexpr u32 frame_Flags = 2;
constexpr u32 kFrameClassBytes = 4;
constexpr u32 kFrameRecessed = 1;
constexpr u32 kFrameEdgesOnly = 2;

u32 pack_point(i32 x, i32 y) {
    return (static_cast<u32>(x) << 16) | (static_cast<u32>(y) & 0xFFFF);
}

}

namespace {

// The IntuitionBase past the Library node: ViewLord (a View, 18 bytes),
// ActiveWindow, ActiveScreen, FirstScreen, Flags, MouseY, MouseX, Seconds
// and Micros.
constexpr u32 kViewLordAt = 34;
constexpr u32 kActiveWindowAt = 52;
constexpr u32 kActiveScreenAt = 56;
constexpr u32 kFirstScreenAt = 60;
constexpr u32 kMouseYAt = 68;
constexpr u32 kMouseXAt = 70;
constexpr u32 kIntuitionBaseBytes = 80;

constexpr char kIntuitionName[] = "intuition.library";

// The slot of the vector at lvo, as make_native_library fills them.
constexpr u32 slot_of(u32 lvo) { return lvo / ndk::LIB_VECTSIZE - 1; }

// struct IFontPrefs, as IPrefs sends it: a TextAttr whose name pointer
// follows it, the 36 bytes of the name, then a UWORD, 0 for the system
// font and 1 for the screen font.
constexpr u32 kIFontNameBytes = 36;
constexpr u32 kIFontTypeOffset = ndk::TextAttr_SIZEOF + kIFontNameBytes;
constexpr u32 kIFontPrefsBytes = kIFontTypeOffset + 2;
constexpr u32 kIFontAttrBytes = ndk::TextAttr_SIZEOF + kIFontNameBytes;
// A screen's own TextAttr, with the name of its font after it.
constexpr u32 kScreenFontNameBytes = 64;
constexpr u32 kScreenFontAttrBytes = ndk::TextAttr_SIZEOF + kScreenFontNameBytes;

// struct Screen's sc_NextScreen, the pointer before sc_FirstWindow.
constexpr u32 kScNextScreen = 0;
constexpr u32 kWBENCHSCREEN = 1;
constexpr u32 kMaxTitleChars = 255;

// struct Image (intuition/intuition.h), as .info files and DrawImage lay it
// out.
namespace image {
constexpr u32 LeftEdge = 0;
constexpr u32 TopEdge = 2;
constexpr u32 Width = 4;
constexpr u32 Height = 6;
constexpr u32 Depth = 8;
constexpr u32 ImageData = 10;
constexpr u32 PlanePick = 14;
constexpr u32 PlaneOnOff = 15;
constexpr u32 NextImage = 16;
}

constexpr u32 kMaxImageChain = 64;

// Pens 0..3 have the colours the 3.1 Palette editor has without a prefs file;
// pens 4..7 have the colours eight-colour icons are drawn for.
constexpr u32 kBasePalette[8] = {
    0xAAAAAA, 0x000000, 0xFFFFFF, 0x6688BB, 0x7A7E86, 0xC9CDD4, 0xAA907C, 0xFFA997,
};
constexpr u32 kCubeLevels[6] = {0x00, 0x33, 0x66, 0x99, 0xCC, 0xFF};
// The pen whose colour the first of the top four pens takes.
constexpr u32 kTopPenSource = 4;
// The planes Intuition's own complement highlights turn over: the two of a
// four-colour image.
constexpr u32 kHighlightPlanes = 3;
// The colours the 3.1 Palette editor has for pens 4..7, which no icon is
// drawn for.
constexpr u32 kEditorUpperColours[chrome::kTopPens] = {0xEE4444, 0x55DD55, 0x0044DD, 0xEE9900};

// The colour pen takes from a Palette prefs record of rgb: rgb, except that
// one of pens 4..7 sent in the editor's own colour has the icons' colour.
constexpr u32 prefs_pen_rgb24(u32 pen, u32 rgb) {
    // Wraps past the four for a pen below 4.
    const u32 upper = pen - kTopPenSource;
    return upper < chrome::kTopPens && rgb == kEditorUpperColours[upper] ? kBasePalette[pen]
                                                                         : rgb;
}

// A colour as a ColorMap's high nibbles and struct Preferences hold it: four
// bits a gun.
constexpr u32 rgb4_of(u32 rgb) {
    return ((rgb >> 12) & 0xF00) | ((rgb >> 8) & 0x0F0) | ((rgb >> 4) & 0x00F);
}

// The colour pen has on a screen of depth planes unless a program changes it:
// the base palette, then the colour cube, and from where the screen's chrome
// pens start the colour of the chrome pen each holds.
u32 default_palette_rgb24(u32 pen, u32 depth) {
    const u32 chrome_pen = chrome::logical_pen(pen, depth);
    if (chrome_pen == 0) {
        if (pen < 8) {
            return kBasePalette[pen];
        }
        const u32 idx = pen - 8;
        const u32 r = idx / 36;
        const u32 g = (idx / 6) % 6;
        const u32 b = idx % 6;
        return (kCubeLevels[r] << 16) | (kCubeLevels[g] << 8) | kCubeLevels[b];
    }
    if (chrome_pen >= chrome::kTopPenBase) {
        return kBasePalette[kTopPenSource + chrome_pen - chrome::kTopPenBase];
    }
    u32 palette[chrome::kDerivedCount]{};
    chrome::theme_palette(chrome::theme(), nullptr, palette);
    return palette[chrome_pen - chrome::kDerivedBase];
}

// Gives the top four pens of a screen of 16 colours or more the colours of
// pens 4..7, the colours 4..7 of an eight-colour icon, except a pen own
// names, which keeps its own. Eight colours are pens 0..7 themselves.
void write_top_pens(Bus& b, u32 depth, u32 colors, u32 low_colors, const bool* own) {
    if (depth < 4 || depth > 8 || colors == 0) {
        return;
    }
    const u32 first = (1u << depth) - chrome::kTopPens;
    for (u32 i = 0; i < chrome::kTopPens; ++i) {
        const u32 top = first + i;
        const u32 pen = kTopPenSource + i;
        if (own != nullptr && own[top]) {
            continue;
        }
        b.w16(colors + top * 2, b.r16(colors + pen * 2));
        if (low_colors != 0) {
            b.w16(low_colors + top * 2, b.r16(low_colors + pen * 2));
        }
    }
}

// Writes the colours of a screen of depth planes: the default palette, with
// the pens prefs_set names, when there is one, taking their colours from prefs.
void write_default_palette(Bus& b, u32 depth, u32 colors, u32 low_colors, const bool* prefs_set,
                           const u32* prefs) {
    for (u32 i = 0; i < (1u << depth); ++i) {
        const u32 rgb =
            prefs_set != nullptr && prefs_set[i] ? prefs[i] : default_palette_rgb24(i, depth);
        const u32 r8 = (rgb >> 16) & 0xFF;
        const u32 g8 = (rgb >> 8) & 0xFF;
        const u32 b8 = rgb & 0xFF;
        b.w16(colors + i * 2, ((r8 >> 4) << 8) | ((g8 >> 4) << 4) | (b8 >> 4));
        b.w16(low_colors + i * 2, ((r8 & 0xF) << 8) | ((g8 & 0xF) << 4) | (b8 & 0xF));
    }
    write_top_pens(b, depth, colors, low_colors, prefs_set);
}

// STDSCREENWIDTH and STDSCREENHEIGHT: -1 as a tag value, which a 16-bit
// NewScreen field holds as 0xFFFF.
constexpr u32 kStandardSize = 0xFFFFFFFF;

bool wants_standard_size(u32 size) { return size == 0 || size == kStandardSize; }

u32 new_screen_size(u32 field) { return field == 0xFFFF ? kStandardSize : field; }

// The fields of a NewScreen as the SA_ tags can override them.
struct OpenArgs {
    u32 left = 0;
    u32 top = 0;
    u32 width = 0;
    u32 height = 0;
    u32 depth = 0;
    u32 display_id = Intuition::kInvalidModeId;
    u16 view_modes = 0;
    u32 overscan = 0;
    // The Rectangle SA_DClip points to and the longword SA_ErrorCode points to.
    u32 dclip = 0;
    u32 error_code = 0;
    u32 detail = 0;
    u32 block = 1;
    u32 title = 0;
    // NewScreen.Font or SA_Font, and SA_SysFont when it was given.
    u32 font = 0;
    bool sys_font_given = false;
    u32 sys_font = 0;
    bool quiet = false;  // SCREENQUIET or SA_Quiet
    bool draggable = true;  // SA_Draggable
};

// A NewScreen's view mode with the extended bit is half of a 32 bit mode ID,
// whose other bits mean something only with the half that is missing. Of such
// a value the flags every mode shares are all that count.
u16 old_view_modes(u16 view_modes) {
    constexpr u16 kShared = display_modes::kViewHires | display_modes::kViewLace |
                            display_modes::kViewHam | display_modes::kViewExtraHalfBrite;
    return (view_modes & display_modes::kViewExtendedMode) != 0
               ? static_cast<u16>(view_modes & kShared)
               : view_modes;
}

void read_new_screen(Bus& b, u32 ns, OpenArgs& a) {
    if (ns == 0) {
        return;
    }
    a.left = b.r16(ns + ndk::ns_LeftEdge);
    a.top = b.r16(ns + ndk::ns_TopEdge);
    a.width = new_screen_size(b.r16(ns + ndk::ns_Width));
    a.height = new_screen_size(b.r16(ns + ndk::ns_Height));
    a.depth = b.r16(ns + ndk::ns_Depth);
    a.detail = b.r8(ns + ndk::ns_DetailPen);
    a.block = b.r8(ns + ndk::ns_BlockPen);
    a.view_modes = old_view_modes(b.r16(ns + ndk::ns_ViewModes));
    a.quiet = (b.r16(ns + ndk::ns_Type) & ndk::SCREENQUIET) != 0;
    a.font = b.r32(ns + ndk::ns_Font);
    a.title = b.r32(ns + ndk::ns_DefaultTitle);
}

void apply_tag(OpenArgs& a, u32 tag, u32 data) {
    switch (tag) {
    case ndk::SA_Left:
        a.left = data;
        break;
    case ndk::SA_Top:
        a.top = data;
        break;
    case ndk::SA_Width:
        a.width = data;
        break;
    case ndk::SA_Height:
        a.height = data;
        break;
    case ndk::SA_Depth:
        a.depth = data;
        break;
    case ndk::SA_DisplayID:
        a.display_id = data;
        break;
    case ndk::SA_Overscan:
        a.overscan = data;
        break;
    case ndk::SA_DClip:
        a.dclip = data;
        break;
    case ndk::SA_ErrorCode:
        a.error_code = data;
        break;
    case ndk::SA_DetailPen:
        a.detail = data & 0xFF;
        break;
    case ndk::SA_BlockPen:
        a.block = data & 0xFF;
        break;
    case ndk::SA_Title:
        a.title = data;
        break;
    case ndk::SA_Font:
        a.font = data;
        break;
    case ndk::SA_SysFont:
        a.sys_font_given = true;
        a.sys_font = data;
        break;
    case ndk::SA_Quiet:
        a.quiet = data != 0;
        break;
    case ndk::SA_Draggable:
        a.draggable = data != 0;
        break;
    default:
        break;
    }
}

void read_tags(Bus& b, u32 tags, OpenArgs& a) {
    u32 item = tags;
    u32 budget = Intuition::kMaxTagItems;
    while (item != 0 && budget != 0) {
        const u32 tag = b.r32(item + ndk::ti_Tag);
        const u32 data = b.r32(item + ndk::ti_Data);
        if (!b.ok()) {
            return;
        }
        --budget;
        switch (tag) {
        case ndk::TAG_DONE:
            return;
        case ndk::TAG_IGNORE:
            item += ndk::ti_SIZEOF;
            break;
        case ndk::TAG_MORE:
            item = data;
            break;
        case ndk::TAG_SKIP:
            item += ndk::ti_SIZEOF * (data + 1);
            break;
        default:
            apply_tag(a, tag, data);
            item += ndk::ti_SIZEOF;
            break;
        }
    }
}

// A screen that names no mode bits and either leaves its size to the system
// or asks for 640x400 is the Workbench kind: it keeps the High Res Laced mode
// of the default monitor, as every screen did before modes were honoured.
bool wants_workbench_mode(const OpenArgs& a) {
    constexpr u16 kModeBits = display_modes::kViewHires | display_modes::kViewLace |
                              display_modes::kViewSuperHires | display_modes::kViewHam |
                              display_modes::kViewExtraHalfBrite;
    return a.display_id == Intuition::kInvalidModeId && (a.view_modes & kModeBits) == 0 &&
           (wants_standard_size(a.width) || a.width == 640) &&
           (wants_standard_size(a.height) || a.height == 400);
}

// The default monitor is the machine's own: a PAL monitor on a PAL machine,
// with its lines, and an NTSC one otherwise.
u32 on_this_machine(u32 mode_id) {
    return (mode_id & display_modes::kMonitorIdMask) == display_modes::kDefaultMonitorId &&
                   g_video_timing.standard() == VideoStandard::Pal
               ? mode_id | display_modes::kPalMonitorId
               : mode_id;
}

u32 requested_mode_id(const OpenArgs& a, bool workbench) {
    if (a.display_id != Intuition::kInvalidModeId) {
        return on_this_machine(a.display_id);
    }
    return on_this_machine(workbench ? display_modes::kHiresLace
                                     : display_modes::from_view_modes(a.view_modes));
}

// The ViewModes bits of the mode: its ID without the monitor part.
u16 view_modes_of(const display_modes::Mode& mode) {
    return static_cast<u16>(mode.id & ~display_modes::kMonitorIdMask);
}

// A mode of the default monitor and one of the machine's standard name the
// same screen.
u32 monitor_of(u32 mode_id) {
    const u32 monitor = on_this_machine(mode_id) & display_modes::kMonitorIdMask;
    return monitor == display_modes::kDefaultMonitorId ? display_modes::kNtscMonitorId : monitor;
}

bool same_display_mode(u32 a, u32 b) {
    constexpr u32 kModeKeyMask = ~display_modes::kMonitorIdMask;
    return monitor_of(a) == monitor_of(b) && (a & kModeKeyMask) == (b & kModeKeyMask);
}

// Whether a bitmap of that size is one a draw can work on.
bool fits_a_bitmap(u32 width, u32 height) {
    return width >= 1 && height >= 1 && width <= raster::kMaxBytesPerRow * 8 &&
           height <= raster::kMaxRows;
}

// Writes the size of a screen and what its ViewPort shows of it: as much as
// the mode's nominal size, in the mode's ViewModes.
void write_screen_size(Bus& b, u32 screen, u32 width, u32 height, const display_modes::Mode& mode) {
    const u32 vp = screen + ndk::sc_ViewPort;
    b.w16(screen + ndk::sc_Width, width);
    b.w16(screen + ndk::sc_Height, height);
    b.w16(vp + ndk::vp_DWidth, width < mode.width ? width : mode.width);
    b.w16(vp + ndk::vp_DHeight, height < mode.height ? height : mode.height);
    b.w16(vp + ndk::vp_Modes, view_modes_of(mode));
}

// Tells the display the nominal size and flags of the front screen's mode. A
// mode the table does not know, or no screen, is 640x400 without flags.
void set_front_mode(DisplayState& display, u32 mode_id) {
    const display_modes::Mode* mode = display_modes::find(mode_id);
    display.mode_width = mode != nullptr ? mode->width : 640;
    display.mode_height = mode != nullptr ? mode->height : 400;
    display.mode_flags = mode != nullptr ? mode->flags : 0;
    display.mode_deep = mode != nullptr && mode->deep;
    display.mode_fmt = mode != nullptr ? mode->pixfmt : PixFmt::Lut8;
}

// The standard size of a screen: the extent of the DClip rectangle if one
// was given and is not empty, otherwise the mode's nominal size.
u32 standard_extent(Bus& b, u32 dclip, u32 nominal, u32 min_offset, u32 max_offset) {
    if (dclip == 0) {
        return nominal;
    }
    const i32 extent = static_cast<i16>(b.r16(dclip + max_offset)) -
                       static_cast<i16>(b.r16(dclip + min_offset)) + 1;
    return extent > 0 ? static_cast<u32>(extent) : nominal;
}

// Copies the guest string at src into a fresh block, NUL included; 0 if
// there is no memory or the string cannot be read. bytes is the size of
// the block that was allocated.
u32 copy_title(Bus& b, Exec& exec, u32 src, u32& bytes) {
    bytes = 0;
    u32 length = 0;
    while (b.r8(src + length) != 0) {
        if (!b.ok() || ++length == kMaxTitleChars) {
            return 0;
        }
    }
    const u32 at = exec.alloc_mem(length + 1, ndk::MEMF_PUBLIC);
    if (at == 0) {
        return 0;
    }
    for (u32 i = 0; i <= length; ++i) {
        b.w8(at + i, b.r8(src + i));
    }
    if (!b.ok()) {
        exec.free_mem(at, length + 1);
        return 0;
    }
    bytes = length + 1;
    return at;
}

constexpr char kSystemRequestTitle[] = "System Request";

// Formats the guest format string at format, taking the arguments from the
// stream at data, into out: at most capacity - 1 characters, NUL included.
// A null format gives an empty string.
bool format_requester_text(Bus& b, u32 format, u32& data, char* out, u32 capacity) {
    out[0] = '\0';
    if (format == 0) {
        return true;
    }
    struct Sink {
        char* out;
        u32 capacity;
        u32 length = 0;

        bool put(u32 c) {
            if (length + 1 >= capacity) {
                return false;
            }
            out[length++] = static_cast<char>(c);
            return true;
        }
    } sink{out, capacity};
    native::raw_format(b, format, data, sink);
    out[sink.length] = '\0';
    return b.ok();
}

struct RequesterLine {
    const char* text;
    u32 length;
};

u32 split_requester_lines(const char* text, RequesterLine* lines, u32 max) {
    u32 count = 0;
    const char* at = text;
    for (;;) {
        const char* end = at;
        while (*end != '\0' && *end != '\n') {
            ++end;
        }
        if (count < max) {
            lines[count++] = RequesterLine{at, static_cast<u32>(end - at)};
        }
        if (*end == '\0') {
            return count;
        }
        at = end + 1;
    }
}

constexpr i32 smaller(i32 a, i32 b) { return a < b ? a : b; }

constexpr i32 larger(i32 a, i32 b) { return a > b ? a : b; }

// The characters of the text that fit in room pixels in font, from x on
// the baseline.
void draw_requester_text(Graphics& graphics, u32 rp, i32 x, i32 baseline, const char* text,
                         u32 length, i32 room, u8 pen, u32 font) {
    const u8* chars = reinterpret_cast<const u8*>(text);
    const u32 shown = graphics.text_fit(font, chars, length, room);
    if (shown == 0) {
        return;
    }
    graphics.set_pens(rp, pen, 0, ndk::JAM1);
    graphics.move(rp, x, baseline);
    graphics.plain_text_in(rp, font, chars, shown);
}

void refresh_full(DisplayState& display, Machine& m, u32 screen, u32 width, u32 height) {
    if (display.sink.refresh == nullptr) {
        return;
    }
    raster::wait_accel();
    const Rect full{0, 0, static_cast<i32>(width) - 1, static_cast<i32>(height) - 1};
    display.sink.refresh(display.sink.ctx, m, screen, full);
}

// The fields of a NewWindow as the WA_ tags can override them.
struct WindowArgs {
    i32 left = 0;
    i32 top = 0;
    u32 width = 0;
    u32 height = 0;
    u32 detail = 0;
    u32 block = 1;
    u32 idcmp = 0;
    u32 flags = 0;
    u32 title = 0;
    u32 screen = 0;
    u32 type = 0;
    u32 min_width = 0;
    u32 min_height = 0;
    u32 max_width = 0;
    u32 max_height = 0;
    u32 inner_width = 0;   // the size inside the borders, when given instead
    u32 inner_height = 0;
    u32 gadgets = 0;
    u32 super_bitmap = 0;  // the BitMap of a WFLG_SUPER_BITMAP window
    bool super_tag = false;  // WA_SuperBitMap gave one, whatever the flags say
    bool custom_screen = false;
    bool has_zoom = false;  // WA_Zoom gave the window a zoom gadget and its other box
    Intuition::WindowBox zoom_box{};
};

void read_new_window(Bus& b, u32 nw, WindowArgs& a) {
    if (nw == 0) {
        return;
    }
    a.left = static_cast<i16>(b.r16(nw + ndk::nw_LeftEdge));
    a.top = static_cast<i16>(b.r16(nw + ndk::nw_TopEdge));
    a.width = b.r16(nw + ndk::nw_Width);
    a.height = b.r16(nw + ndk::nw_Height);
    a.detail = b.r8(nw + ndk::nw_DetailPen);
    a.block = b.r8(nw + ndk::nw_BlockPen);
    a.idcmp = b.r32(nw + ndk::nw_IDCMPFlags);
    a.flags = b.r32(nw + ndk::nw_Flags);
    a.gadgets = b.r32(nw + ndk::nw_FirstGadget);
    a.title = b.r32(nw + ndk::nw_Title);
    a.screen = b.r32(nw + ndk::nw_Screen);
    a.super_bitmap = b.r32(nw + ndk::nw_BitMap);
    a.min_width = b.r16(nw + ndk::nw_MinWidth);
    a.min_height = b.r16(nw + ndk::nw_MinHeight);
    a.max_width = b.r16(nw + ndk::nw_MaxWidth);
    a.max_height = b.r16(nw + ndk::nw_MaxHeight);
    a.type = b.r16(nw + ndk::nw_Type);
}

void set_window_flag(u32& flags, u32 bit, u32 data) {
    if (data != 0) {
        flags |= bit;
    } else {
        flags &= ~bit;
    }
}

void apply_window_tag(Bus& b, WindowArgs& a, u32 tag, u32 data) {
    switch (tag) {
    case ndk::WA_Left:
        a.left = static_cast<i16>(data);
        break;
    case ndk::WA_Top:
        a.top = static_cast<i16>(data);
        break;
    case ndk::WA_Width:
        a.width = data;
        break;
    case ndk::WA_Height:
        a.height = data;
        break;
    case ndk::WA_InnerWidth:
        a.inner_width = data;
        break;
    case ndk::WA_InnerHeight:
        a.inner_height = data;
        break;
    case ndk::WA_DetailPen:
        a.detail = data & 0xFF;
        break;
    case ndk::WA_BlockPen:
        a.block = data & 0xFF;
        break;
    case ndk::WA_IDCMP:
        a.idcmp = data;
        break;
    case ndk::WA_Flags:
        a.flags = data;
        break;
    case ndk::WA_Gadgets:
        a.gadgets = data;
        break;
    case ndk::WA_Title:
        a.title = data;
        break;
    case ndk::WA_CustomScreen:
        a.screen = data;
        a.custom_screen = true;
        break;
    case ndk::WA_SuperBitMap:
        a.super_bitmap = data;
        a.super_tag = data != 0;
        break;
    case ndk::WA_GimmeZeroZero:
        set_window_flag(a.flags, ndk::WFLG_GIMMEZEROZERO, data);
        break;
    case ndk::WA_MinWidth:
        a.min_width = data;
        break;
    case ndk::WA_MinHeight:
        a.min_height = data;
        break;
    case ndk::WA_MaxWidth:
        a.max_width = data;
        break;
    case ndk::WA_MaxHeight:
        a.max_height = data;
        break;
    case ndk::WA_SizeGadget:
        set_window_flag(a.flags, ndk::WFLG_SIZEGADGET, data);
        break;
    case ndk::WA_DragBar:
        set_window_flag(a.flags, ndk::WFLG_DRAGBAR, data);
        break;
    case ndk::WA_DepthGadget:
        set_window_flag(a.flags, ndk::WFLG_DEPTHGADGET, data);
        break;
    case ndk::WA_CloseGadget:
        set_window_flag(a.flags, ndk::WFLG_CLOSEGADGET, data);
        break;
    case ndk::WA_Backdrop:
        set_window_flag(a.flags, ndk::WFLG_BACKDROP, data);
        break;
    case ndk::WA_ReportMouse:
        set_window_flag(a.flags, ndk::WFLG_REPORTMOUSE, data);
        break;
    case ndk::WA_Borderless:
        set_window_flag(a.flags, ndk::WFLG_BORDERLESS, data);
        break;
    case ndk::WA_Activate:
        set_window_flag(a.flags, ndk::WFLG_ACTIVATE, data);
        break;
    case ndk::WA_SizeBRight:
        set_window_flag(a.flags, ndk::WFLG_SIZEBRIGHT, data);
        break;
    case ndk::WA_SizeBBottom:
        set_window_flag(a.flags, ndk::WFLG_SIZEBBOTTOM, data);
        break;
    case ndk::WA_Zoom:
        a.has_zoom = data != 0;
        if (a.has_zoom) {
            a.zoom_box = Intuition::WindowBox{static_cast<i16>(b.r16(data)),
                                              static_cast<i16>(b.r16(data + 2)),
                                              static_cast<i32>(b.r16(data + 4)),
                                              static_cast<i32>(b.r16(data + 6))};
        }
        break;
    default:
        break;
    }
}

void read_window_tags(Bus& b, u32 tags, WindowArgs& a) {
    u32 item = tags;
    u32 budget = Intuition::kMaxTagItems;
    while (item != 0 && budget != 0) {
        const u32 tag = b.r32(item + ndk::ti_Tag);
        const u32 data = b.r32(item + ndk::ti_Data);
        if (!b.ok()) {
            return;
        }
        --budget;
        switch (tag) {
        case ndk::TAG_DONE:
            return;
        case ndk::TAG_IGNORE:
            item += ndk::ti_SIZEOF;
            break;
        case ndk::TAG_MORE:
            item = data;
            break;
        case ndk::TAG_SKIP:
            item += ndk::ti_SIZEOF * (data + 1);
            break;
        default:
            apply_window_tag(b, a, tag, data);
            item += ndk::ti_SIZEOF;
            break;
        }
    }
}

// The screen the window asks to open on, the front one unless it names its
// own.
u32 asked_screen(const WindowArgs& a, u32 front) {
    return (a.custom_screen || a.type == ndk::CUSTOMSCREEN) && a.screen != 0 ? a.screen
                                                                             : front;
}

void init_planar_bitmap(Bus& b, u32 bitmap, u32 bpr, u32 rows, u32 depth, u32 planes) {
    b.w16(bitmap + ndk::bm_BytesPerRow, bpr);
    b.w16(bitmap + ndk::bm_Rows, rows);
    b.w8(bitmap + ndk::bm_Flags, 0);
    b.w8(bitmap + ndk::bm_Depth, depth);
    const u32 plane_bytes = bpr * rows;
    for (u32 plane = 0; plane < 8; ++plane) {
        const u32 addr = plane < depth ? planes + plane * plane_bytes : 0;
        b.w32(bitmap + ndk::bm_Planes + plane * 4, addr);
    }
}

Rect unite_rect(Rect a, const Rect& b) {
    if (b.x1 < b.x0 || b.y1 < b.y0) {
        return a;
    }
    if (a.x1 < a.x0 || a.y1 < a.y0) {
        return b;
    }
    if (b.x0 < a.x0) {
        a.x0 = b.x0;
    }
    if (b.y0 < a.y0) {
        a.y0 = b.y0;
    }
    if (b.x1 > a.x1) {
        a.x1 = b.x1;
    }
    if (b.y1 > a.y1) {
        a.y1 = b.y1;
    }
    return a;
}

// One axis of a window kept on a screen that goes from old_room to room
// pixels along it: the window moves in and then shrinks to fit, never below
// its minimum, and a limit that reached the old edge reaches the new one.
struct AxisFit {
    i32 at;
    i32 size;
    i32 min;
    i32 lim;
};

AxisFit fit_axis(i32 at, i32 size, i32 min, i32 lim, i32 old_room, i32 room) {
    const i32 fitted = smaller(size, room);
    return AxisFit{larger(0, smaller(at, room - fitted)), fitted, smaller(min, room),
                   lim >= old_room ? room : smaller(lim, room)};
}

constexpr i32 kShadowSize = 4;

// An Elementary window narrower than its two top corners keeps them square,
// as the painter draws it.
bool has_rounded_corners(u32 screen_depth, u32 window_flags, i32 width) {
    const chrome::Skin skin = chrome::skin_for_depth(screen_depth);
    return chrome::has_rounded_corners(skin) &&
           (window_flags & (ndk::WFLG_BORDERLESS | ndk::WFLG_BACKDROP)) == 0 &&
           (skin != chrome::Skin::Elementary || width >= 11);
}

bool has_shadow(u32 screen_depth, u32 window_flags) {
    return chrome::has_shadow(chrome::skin_for_depth(screen_depth)) &&
           (window_flags & (ndk::WFLG_BORDERLESS | ndk::WFLG_BACKDROP)) == 0;
}

Rect window_damage_rect(u32 screen_depth, i32 left, i32 top, i32 width, i32 height,
                        u32 window_flags) {
    Rect r{left, top, left + width - 1, top + height - 1};
    if (has_shadow(screen_depth, window_flags)) {
        r.x1 += kShadowSize;
        r.y1 += kShadowSize;
    }
    return r;
}

Rect intersect_rect(const Rect& a, const Rect& b) {
    return Rect{
        a.x0 > b.x0 ? a.x0 : b.x0,
        a.y0 > b.y0 ? a.y0 : b.y0,
        a.x1 < b.x1 ? a.x1 : b.x1,
        a.y1 < b.y1 ? a.y1 : b.y1,
    };
}

constexpr bool empty_rect(const Rect& r) {
    return r.x1 < r.x0 || r.y1 < r.y0;
}

// The outline of a selection box is two rings of dashes, the outer one
// through the box's corners and the inner one against it, each dash this
// long. Where the outer ring is dark the inner one is light and the other
// way round, so every stretch of an edge shows both colours side by side.
constexpr i32 kDragBoxDash = 4;
constexpr u32 kDragBoxRings = 2;
constexpr u32 kDragBoxStrips = 4 * kDragBoxRings;

// The outline of a box as strips one pixel thick, four to a ring: its top
// and bottom rows, then its left and right columns between them, and the
// same of the box one pixel in. A box one pixel high has no bottom row of
// its own, one a pixel wide no right column, and one of two pixels either
// way no inner ring, so no pixel is in two strips; a strip a box lacks is
// empty, as all are for an empty box.
struct BoxOutline {
    Rect strip[kDragBoxStrips];
};

BoxOutline box_outline(Rect box) {
    BoxOutline outline{};
    for (u32 ring = 0; ring < kDragBoxRings; ++ring) {
        Rect* strip = outline.strip + ring * 4;
        strip[0] = strip[1] = strip[2] = strip[3] = Rect{0, 0, -1, -1};
        if (empty_rect(box)) {
            continue;
        }
        strip[0] = Rect{box.x0, box.y0, box.x1, box.y0};
        if (box.y1 > box.y0) {
            strip[1] = Rect{box.x0, box.y1, box.x1, box.y1};
        }
        if (box.y1 - box.y0 >= 2) {
            strip[2] = Rect{box.x0, box.y0 + 1, box.x0, box.y1 - 1};
            if (box.x1 > box.x0) {
                strip[3] = Rect{box.x1, box.y0 + 1, box.x1, box.y1 - 1};
            }
        }
        box = Rect{box.x0 + 1, box.y0 + 1, box.x1 - 1, box.y1 - 1};
    }
    return outline;
}

// For two strips that lie along one row or one column and share pixels:
// the pixels before and after the shared ones, which only one of the two
// has. False for any other two strips.
bool strip_ends(const Rect& a, const Rect& b, Rect& head, Rect& tail) {
    if (empty_rect(a) || empty_rect(b)) {
        return false;
    }
    if (a.y0 == a.y1 && b.y0 == b.y1 && a.y0 == b.y0 && a.x0 <= b.x1 && b.x0 <= a.x1) {
        head = Rect{smaller(a.x0, b.x0), a.y0, larger(a.x0, b.x0) - 1, a.y0};
        tail = Rect{smaller(a.x1, b.x1) + 1, a.y0, larger(a.x1, b.x1), a.y0};
        return true;
    }
    if (a.x0 == a.x1 && b.x0 == b.x1 && a.x0 == b.x0 && a.y0 <= b.y1 && b.y0 <= a.y1) {
        head = Rect{a.x0, smaller(a.y0, b.y0), a.x0, larger(a.y0, b.y0) - 1};
        tail = Rect{a.x0, smaller(a.y1, b.y1) + 1, a.x0, larger(a.y1, b.y1)};
        return true;
    }
    return false;
}

// The part of the rectangle with its top-left corner at x0, y0 that lies
// inside the view's clip and bitmap, as bitmap coordinates.
bool clip_image_rect(const raster::RastPortView& view, i64 x0, i64 y0, i32 width, i32 height,
                     Rect& out) {
    i64 left = x0 > view.clip.x0 ? x0 : view.clip.x0;
    i64 top = y0 > view.clip.y0 ? y0 : view.clip.y0;
    i64 right = x0 + width - 1;
    i64 bottom = y0 + height - 1;
    if (right > view.clip.x1) {
        right = view.clip.x1;
    }
    if (bottom > view.clip.y1) {
        bottom = view.clip.y1;
    }
    const i64 bitmap_width = static_cast<i64>(view.bitmap.bytes_per_row) << 3;
    const i64 bitmap_height = static_cast<i64>(view.bitmap.rows);
    if (left < 0) {
        left = 0;
    }
    if (top < 0) {
        top = 0;
    }
    if (right >= bitmap_width) {
        right = bitmap_width - 1;
    }
    if (bottom >= bitmap_height) {
        bottom = bitmap_height - 1;
    }
    if (left > right || top > bottom) {
        return false;
    }
    out = Rect{static_cast<i32>(left), static_cast<i32>(top), static_cast<i32>(right),
               static_cast<i32>(bottom)};
    return true;
}

// The Window fields a draw or a free needs.
struct WindowView {
    u32 window = 0;
    u32 screen = 0;
    u32 rp = 0;
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;
    u32 flags = 0;
    u32 title = 0;
    u32 border_left = 0;
    u32 border_top = 0;
    u32 border_right = 0;
    u32 border_bottom = 0;
    u32 first_gadget = 0;
    bool ok = false;
};

WindowView load_window(Bus& b, u32 window) {
    WindowView w;
    if (window == 0) {
        return w;
    }
    w.window = window;
    w.left = static_cast<i16>(b.r16(window + ndk::wd_LeftEdge));
    w.top = static_cast<i16>(b.r16(window + ndk::wd_TopEdge));
    w.width = b.r16(window + ndk::wd_Width);
    w.height = b.r16(window + ndk::wd_Height);
    w.flags = b.r32(window + ndk::wd_Flags);
    w.title = b.r32(window + ndk::wd_Title);
    w.screen = b.r32(window + ndk::wd_WScreen);
    // A GimmeZeroZero window's frame and gadgets are drawn through the
    // RastPort of its borders; any other's through its own.
    const u32 border_rp = b.r32(window + ndk::wd_BorderRPort);
    w.rp = border_rp != 0 ? border_rp : b.r32(window + ndk::wd_RPort);
    w.border_left = b.r8(window + ndk::wd_BorderLeft);
    w.border_top = b.r8(window + ndk::wd_BorderTop);
    w.border_right = b.r8(window + ndk::wd_BorderRight);
    w.border_bottom = b.r8(window + ndk::wd_BorderBottom);
    w.first_gadget = b.r32(window + ndk::wd_FirstGadget);
    w.ok = b.ok();
    return w;
}

constexpr bool in_rect(const Rect& r, i32 x, i32 y) {
    return x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
}

i32 clamp_i32(i32 v, i32 lo, i32 hi) {
    if (v < lo) {
        return lo;
    }
    return v > hi ? hi : v;
}

i32 prop_knob_span(i32 inner_span, u32 body) {
    i32 span = static_cast<i32>((static_cast<u64>(inner_span) * body) / ndk::MAXBODY);
    if (span < 4) {
        span = 4;
    }
    return span > inner_span ? inner_span : span;
}

u16 pot_from_offset(i32 offset, i32 travel) {
    if (travel <= 0) {
        return 0;
    }
    offset = clamp_i32(offset, 0, travel);
    const u64 num = static_cast<u64>(offset) * ndk::MAXPOT + static_cast<u64>(travel) / 2;
    const u64 val = num / static_cast<u64>(travel);
    return static_cast<u16>(val > ndk::MAXPOT ? ndk::MAXPOT : val);
}

struct PropGeometry {
    Rect box{};
    Rect inner{};
    Rect knob{};
    u32 pi = 0;
    u16 pflags = 0;
    u16 hpot = 0;
    u16 vpot = 0;
    u16 hbody = 0;
    u16 vbody = 0;
    i32 travel_x = 0;
    i32 travel_y = 0;
    bool ok = false;
};

Rect resolve_gadget_box(Bus& b, const WindowView& w, u32 gadget) {
    i32 x = static_cast<i16>(b.r16(gadget + ndk::gg_LeftEdge));
    i32 y = static_cast<i16>(b.r16(gadget + ndk::gg_TopEdge));
    i32 gw = static_cast<i16>(b.r16(gadget + ndk::gg_Width));
    i32 gh = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    if (!b.ok()) {
        return Rect{0, 0, -1, -1};
    }
    if ((flags & ndk::GFLG_RELRIGHT) != 0) {
        x += w.width - 1;
    }
    if ((flags & ndk::GFLG_RELBOTTOM) != 0) {
        y += w.height - 1;
    }
    if ((flags & ndk::GFLG_RELWIDTH) != 0) {
        gw += w.width;
    }
    if ((flags & ndk::GFLG_RELHEIGHT) != 0) {
        gh += w.height;
    }
    if (gw <= 0 || gh <= 0) {
        return Rect{0, 0, -1, -1};
    }
    return Rect{x, y, x + gw - 1, y + gh - 1};
}

PropGeometry load_prop_geometry(Bus& b, const WindowView& w, u32 gadget) {
    PropGeometry g;
    g.box = resolve_gadget_box(b, w, gadget);
    if (g.box.x1 < g.box.x0 || g.box.y1 < g.box.y0) {
        return g;
    }
    g.pi = b.r32(gadget + ndk::gg_SpecialInfo);
    if (g.pi == 0 || !b.ok()) {
        return g;
    }
    g.pflags = static_cast<u16>(b.r16(g.pi + ndk::pi_Flags));
    g.hpot = static_cast<u16>(b.r16(g.pi + ndk::pi_HorizPot));
    g.vpot = static_cast<u16>(b.r16(g.pi + ndk::pi_VertPot));
    g.hbody = static_cast<u16>(b.r16(g.pi + ndk::pi_HorizBody));
    g.vbody = static_cast<u16>(b.r16(g.pi + ndk::pi_VertBody));
    if (!b.ok()) {
        return g;
    }
    g.inner = Rect{g.box.x0 + 1, g.box.y0 + 1, g.box.x1 - 1, g.box.y1 - 1};
    const i32 inner_w = g.inner.x1 - g.inner.x0 + 1;
    const i32 inner_h = g.inner.y1 - g.inner.y0 + 1;
    if (inner_w <= 0 || inner_h <= 0) {
        g.knob = Rect{0, 0, -1, -1};
        g.ok = true;
        return g;
    }
    i32 knob_w = inner_w;
    i32 knob_x0 = g.inner.x0;
    if ((g.pflags & ndk::FREEHORIZ) != 0) {
        knob_w = prop_knob_span(inner_w, g.hbody);
        g.travel_x = inner_w - knob_w;
        knob_x0 = g.inner.x0 +
                  static_cast<i32>((static_cast<u64>(g.travel_x) * g.hpot) / ndk::MAXPOT);
    }
    i32 knob_h = inner_h;
    i32 knob_y0 = g.inner.y0;
    if ((g.pflags & ndk::FREEVERT) != 0) {
        knob_h = prop_knob_span(inner_h, g.vbody);
        g.travel_y = inner_h - knob_h;
        knob_y0 = g.inner.y0 +
                  static_cast<i32>((static_cast<u64>(g.travel_y) * g.vpot) / ndk::MAXPOT);
    }
    g.knob = Rect{knob_x0, knob_y0, knob_x0 + knob_w - 1, knob_y0 + knob_h - 1};
    g.ok = true;
    return g;
}

static_assert(chrome::kDrawInfoPens == sysimage::kPenCount);

// The pens the chrome of a screen is drawn in: those of its DrawInfo once
// one is made, else the ones IPrefs sent for its depth (prefs, null while
// they have not arrived), else the 3.1 defaults.
chrome::DrawInfoPens screen_pens(Bus& b, u32 draw_info, const u16* prefs) {
    chrome::DrawInfoPens pens;
    if (draw_info == 0 && prefs != nullptr) {
        std::copy(prefs, prefs + sysimage::kPenCount, pens.pen);
    } else {
        sysimage::read_pens(b, draw_info, pens.pen);
    }
    return pens;
}

chrome::WindowChrome to_chrome(const WindowView& w, bool active, chrome::BarButton pressed,
                               const chrome::Metrics& metrics,
                               const chrome::DrawInfoPens& pens) {
    return chrome::WindowChrome{
        w.width,
        w.height,
        w.flags,
        w.title,
        w.border_left,
        w.border_top,
        w.border_right,
        w.border_bottom,
        active,
        pressed,
        metrics,
        pens,
    };
}

// A clip region a program installed in its window's layer bounds what the
// program draws there, not the frame Intuition draws round it: a program
// may keep its drawing inside the borders with one, or install one only
// while it draws and call Intuition meanwhile. While the frame is drawn
// through the window's RastPort, under the layer's lock, the region is put
// aside; it comes back after, unless the window went or another region
// took its place meanwhile. open says whether the window is still open.
template <typename Open>
class FrameClip {
public:
    FrameClip(Bus& b, u32 rp, Open open) : b_(b), open_(open) {
        layer_ = rp != 0 ? b_.r32(rp + ndk::rp_Layer) : 0;
        region_ = layer_ != 0 ? b_.r32(layer_ + ndk::ly_ClipRegion) : 0;
        if (b_.ok() && region_ != 0) {
            b_.w32(layer_ + ndk::ly_ClipRegion, 0);
        } else {
            region_ = 0;
        }
    }

    ~FrameClip() {
        if (region_ != 0 && open_() && b_.r32(layer_ + ndk::ly_ClipRegion) == 0) {
            b_.w32(layer_ + ndk::ly_ClipRegion, region_);
        }
    }

    FrameClip(const FrameClip&) = delete;
    FrameClip& operator=(const FrameClip&) = delete;

private:
    Bus& b_;
    Open open_;
    u32 layer_ = 0;
    u32 region_ = 0;
};

void draw_prop_gadget(Graphics& graphics, Bus& b, const WindowView& w, u32 gadget,
                      const chrome::DrawInfoPens& pens) {
    const u32 rp = w.rp;
    if (rp == 0) {
        return;
    }
    const PropGeometry g = load_prop_geometry(b, w, gadget);
    if (!g.ok) {
        return;
    }
    const u16 gflags = static_cast<u16>(b.r16(gadget + ndk::gg_Flags));
    if (!b.ok()) {
        return;
    }
    chrome::draw_prop_gadget(graphics, b, rp,
                             chrome::PropChrome{g.box, g.knob, g.pflags, gflags, pens});
}

}

// struct DrawInfo (intuition/screens.h) and the 3.1 default pens:
// DETAILPEN, BLOCKPEN, TEXTPEN, SHINEPEN, SHADOWPEN, FILLPEN, FILLTEXTPEN,
// BACKGROUNDPEN, HIGHLIGHTTEXTPEN, BARDETAILPEN, BARBLOCKPEN, BARTRIMPEN.
constexpr u32 kDriVersion = 0;
constexpr u32 kDriNumPens = 2;
constexpr u32 kDriPens = 4;
constexpr u32 kDriFont = 8;
constexpr u32 kDriDepth = 12;
constexpr u32 kDriResolutionX = 14;
constexpr u32 kDriResolutionY = 16;
constexpr u32 kDriFlags = 18;
// Window.MenuStrip and the fields of Menu, MenuItem and IntuiText menu
// strips carry.
constexpr u32 kWdMenuStrip = 28;
constexpr u32 kMuNextMenu = 0;
constexpr u32 kMuLeftEdge = 4;
constexpr u32 kMuWidth = 8;
constexpr u32 kMuFlags = 12;
constexpr u16 kMenuEnabled = 0x0001;
constexpr u16 kItemEnabled = 0x0010;
constexpr u32 kMuMenuName = 14;
constexpr u32 kMuFirstItem = 18;
constexpr u32 kMiNextItem = 0;
constexpr u32 kMiLeftEdge = 4;
constexpr u32 kMiTopEdge = 6;
constexpr u32 kMiWidth = 8;
constexpr u32 kMiHeight = 10;
constexpr u32 kMiFlags = 12;
constexpr u32 kMiMutualExclude = 14;
constexpr u32 kMiItemFill = 18;
constexpr u32 kMiCommand = 26;
constexpr u32 kMiSubItem = 28;
constexpr u32 kMiNextSelect = 32;
constexpr u32 kItLeftEdge = 4;
constexpr u32 kItTopEdge = 6;
constexpr u32 kItTextFont = 8;
constexpr u32 kItText = 12;
constexpr u32 kItNextText = 16;
constexpr u32 kItMaxChars = 255;
constexpr u16 kMenuNull = 0xFFFF;
constexpr u32 kIdcmpMenuPick = 0x00000100;
constexpr u32 kDriNewLook = 1;
constexpr u32 kDriPenCount = chrome::kDrawInfoPens;
constexpr u16 kDefaultDriPens[kDriPenCount] = {0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1};
constexpr u32 kDriBackgroundPen = 7;  // BACKGROUNDPEN in that order
constexpr u32 kDrawInfoPensAt = 52;
constexpr u32 kDrawInfoBytes = kDrawInfoPensAt + (kDriPenCount + 1) * 2;

namespace {

// The characters of the IntuiText string at text, up to its NUL.
u32 itext_chars(Bus& b, u32 text) {
    u32 n = 0;
    while (text != 0 && n < kItMaxChars && b.r8(text + n) != 0 && b.ok()) {
        ++n;
    }
    return n;
}

u32 read_menu_titles(Bus& b, u32 strip, menu_layout::Title* titles, u32 max) {
    u32 count = 0;
    for (u32 at = strip; at != 0 && count < max && b.ok();) {
        menu_layout::Title& title = titles[count];
        title.left = static_cast<i16>(b.r16(at + kMuLeftEdge));
        title.width = static_cast<i16>(b.r16(at + kMuWidth));
        title.first = b.r32(at + kMuFirstItem);
        title.name = b.r32(at + kMuMenuName);
        title.flags = static_cast<u16>(b.r16(at + kMuFlags));
        at = b.r32(at + kMuNextMenu);
        ++count;
    }
    return b.ok() ? count : 0;
}

u32 read_menu_items(Bus& b, u32 first, menu_layout::Item* items, u32 max) {
    u32 count = 0;
    for (u32 at = first; at != 0 && count < max && b.ok();) {
        menu_layout::Item& item = items[count];
        item.left = static_cast<i16>(b.r16(at + kMiLeftEdge));
        item.top = static_cast<i16>(b.r16(at + kMiTopEdge));
        item.width = static_cast<i16>(b.r16(at + kMiWidth));
        item.height = static_cast<i16>(b.r16(at + kMiHeight));
        item.flags = static_cast<u16>(b.r16(at + kMiFlags));
        item.command = static_cast<u8>(b.r8(at + kMiCommand));
        item.sub = b.r32(at + kMiSubItem);
        item.addr = at;
        const u32 fill = b.r32(at + kMiItemFill);
        const bool text = fill != 0 && item.text();
        item.label = fill != 0 ? b.r32(fill + kItText) : 0;
        item.font = text ? b.r32(fill + kItTextFont) : 0;
        at = b.r32(at + kMiNextItem);
        ++count;
    }
    return b.ok() ? count : 0;
}

}

namespace {

// LockPubScreenList's List and its one PubScreenNode.
constexpr u32 kPubListBytes = 14;
constexpr u32 kPubNodeBytes = 30;
constexpr u32 psn_Screen = 14;
constexpr u32 psn_Flags = 18;
constexpr u32 psn_VisitorCount = 22;
constexpr u32 PSNF_PRIVATE = 1;

}

struct IntuitionNatives {
    static Intuition& of(void* ctx) { return *static_cast<Intuition*>(ctx); }

    static void close_screen(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).close_screen_body(m.cpu.a[0]) ? 1 : 0);
    }

    // AllocScreenBuffer(screen A0, bitmap A1, flags D0)
    static void alloc_screen_buffer(void* ctx, Machine& m) {
        native::set_result(m,
                           of(ctx).alloc_screen_buffer(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0]));
    }

    // FreeScreenBuffer(screen A0, buffer A1)
    static void free_screen_buffer(void* ctx, Machine& m) {
        of(ctx).free_screen_buffer(m.cpu.a[0], m.cpu.a[1]);
    }

    // ChangeScreenBuffer(screen A0, buffer A1)
    static void change_screen_buffer(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).change_screen_buffer(m.cpu.a[0], m.cpu.a[1]) ? 1 : 0);
    }

    static void open_screen(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).open_screen_body(m.cpu.a[0], 0));
    }

    static void screen_to_back(void* ctx, Machine& m) {
        of(ctx).ask_change(
            Intuition::Change{Intuition::Change::Kind::ScreenToBack, m.cpu.a[0]});
    }

    static void screen_to_front(void* ctx, Machine& m) {
        of(ctx).screen_to_front_body(m.cpu.a[0]);
    }

    // LockIBase(lock D0) and UnlockIBase(lock A0): IntuitionBase's lock,
    // which input handling and every change to the screen and window lists
    // wait for.
    static void lock_i_base(void* ctx, Machine& m) {
        Intuition& g = of(ctx);
        if (g.exec_->obtain_semaphore(g.ibase_lock_, false)) {
            g.sync_base();
            native::set_result(m, 0);
        }
    }

    static void unlock_i_base(void* ctx, Machine&) {
        of(ctx).exec_->release_semaphore(of(ctx).ibase_lock_);
    }

    // The one public screen is the default screen, under the name
    // "Workbench"; a null name asks for the default public screen.
    static bool is_default_pub_name(Bus& b, u32 name) {
        if (name == 0) {
            return true;
        }
        const char* want = "Workbench";
        for (u32 i = 0;; ++i) {
            const u32 c = b.r8(name + i);
            if (!b.ok()) {
                return false;
            }
            const char w = want[i];
            const u32 lc = (c >= 'A' && c <= 'Z') ? c + 32 : c;
            const u32 lw = (w >= 'A' && w <= 'Z') ? static_cast<u32>(w) + 32 : static_cast<u32>(w);
            if (lc != lw) {
                return false;
            }
            if (c == 0) {
                return true;
            }
        }
    }

    // LockPubScreen(name A0): the public screen, held open by a visit until
    // UnlockPubScreen; 0 for another name, a private screen or none. It
    // waits while a task holds the public screen list.
    static void lock_pub_screen(void* ctx, Machine& m) {
        Intuition& g = of(ctx);
        Bus b(m);
        const u32 name = m.cpu.a[0];
        LockSet list(*g.exec_);
        list.add(g.pub_list_lock_);
        if (!list.obtain()) {
            return;
        }
        const u32 screen = g.public_screen();
        const Intuition::ScreenRecord* rec = g.find_screen_record(screen);
        if (!is_default_pub_name(b, name) || rec == nullptr || rec->pub_private) {
            native::set_result(m, 0);
            return;
        }
        g.add_visit(screen);
        native::set_result(m, screen);
    }

    // UnlockPubScreen(name A0, screen A1): one visit fewer of the screen
    // named, or without a name the screen given.
    static void unlock_pub_screen(void* ctx, Machine& m) {
        Intuition& g = of(ctx);
        Bus b(m);
        const u32 name = m.cpu.a[0];
        u32 screen = m.cpu.a[1];
        LockSet list(*g.exec_);
        list.add(g.pub_list_lock_);
        if (!list.obtain()) {
            return;
        }
        if (name != 0) {
            screen = is_default_pub_name(b, name) ? g.public_screen() : 0;
        }
        g.drop_visit(screen);
    }

    // LockPubScreenList: a List of the public screens, which is the one
    // PubScreenNode named "Workbench" for the default screen, locked against
    // changes until UnlockPubScreenList. The list lives as long as
    // intuition; 0, with nothing locked, when there is no screen.
    static void lock_pub_screen_list(void* ctx, Machine& m) {
        Intuition& g = of(ctx);
        Bus b(m);
        constexpr char kName[] = "Workbench";
        LockSet list(*g.exec_);
        list.add(g.pub_list_lock_);
        if (!list.obtain()) {
            return;
        }
        const u32 screen = g.public_screen();
        if (screen == 0) {
            native::set_result(m, 0);
            return;
        }
        if (g.pub_screen_list_ == 0) {
            const u32 made = g.exec_->alloc_mem(kPubListBytes + kPubNodeBytes + sizeof kName,
                                                ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
            if (made == 0) {
                native::set_result(m, 0);
                return;
            }
            const u32 node = made + kPubListBytes;
            const u32 text = node + kPubNodeBytes;
            for (u32 i = 0; i < sizeof kName; ++i) {
                b.w8(text + i, static_cast<u8>(kName[i]));
            }
            // lh_Head, lh_Tail, lh_TailPred around the one node.
            b.w32(made + 0, node);
            b.w32(made + 4, 0);
            b.w32(made + 8, node);
            b.w32(node + 0, made + 4);
            b.w32(node + 4, made);
            b.w32(node + 10, text);
            g.pub_screen_list_ = made;
        }
        g.visits_changed(screen);
        if (b.ok()) {
            list.keep();
            native::set_result(m, g.pub_screen_list_);
        } else {
            native::set_result(m, 0);
        }
    }

    static void unlock_pub_screen_list(void* ctx, Machine&) {
        of(ctx).exec_->release_semaphore(of(ctx).pub_list_lock_);
    }

    static void get_screen_draw_info(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).screen_draw_info_body(m.cpu.a[0]));
    }

    static void free_screen_draw_info(void*, Machine&) {}

    static void set_menu_strip(void* ctx, Machine& m) {
        const u32 window = m.cpu.a[0];
        of(ctx).set_menu_strip_body(window, m.cpu.a[1]);
        native::set_result(m, window != 0 ? 1 : 0);
    }

    static void clear_menu_strip(void* ctx, Machine& m) {
        of(ctx).clear_menu_strip_body(m.cpu.a[0]);
    }

    // The MenuItem a menu number names: menu in bits 0-4, item in bits
    // 5-10 and subitem in bits 11-15, 31 for none; 0 for MENUNULL or a
    // number past the strip.
    static void item_address(void*, Machine& m) {
        Bus b(m);
        const u32 number = m.cpu.d[0] & 0xFFFF;
        if (number == 0xFFFF || m.cpu.a[0] == 0) {
            native::set_result(m, 0);
            return;
        }
        auto nth = [&](u32 first, u32 next_at, u32 index) {
            u32 at = first;
            for (u32 i = 0; at != 0 && i < index && b.ok(); ++i) {
                at = b.r32(at + next_at);
            }
            return at;
        };
        const u32 menu = nth(m.cpu.a[0], 0, number & 0x1F);
        const u32 item_number = (number >> 5) & 0x3F;
        if (menu == 0 || item_number == 0x3F) {
            native::set_result(m, 0);
            return;
        }
        u32 item = nth(b.r32(menu + kMuFirstItem), 0, item_number);
        const u32 sub_number = (number >> 11) & 0x1F;
        if (item != 0 && sub_number != 0x1F) {
            item = nth(b.r32(item + kMiSubItem), 0, sub_number);
        }
        native::set_result(m, b.ok() ? item : 0);
    }

    // BeginRefresh(window A0) and EndRefresh(window A0, complete D0).
    // Windows keep their own bitmaps, so there is no damage to repair; the
    // two hold the window's layers between them, as AmigaOS does.
    static void begin_refresh(void* ctx, Machine& m) { of(ctx).begin_refresh(m.cpu.a[0]); }

    static void end_refresh(void* ctx, Machine& m) { of(ctx).end_refresh(m.cpu.a[0]); }

    // Copies "Workbench" into the buffer at a0, which must hold
    // MAXPUBSCREENNAME + 1 bytes.
    static void get_default_pub_screen(void*, Machine& m) {
        Bus b(m);
        const u32 buffer = m.cpu.a[0];
        if (buffer == 0) {
            return;
        }
        const char* name = "Workbench";
        for (u32 i = 0;; ++i) {
            b.w8(buffer + i, static_cast<u8>(name[i]));
            if (name[i] == '\0' || !b.ok()) {
                break;
            }
        }
    }

    // SetDefaultPubScreen(name A0): "Workbench" is the one public screen,
    // so it stays the default; a name no public screen has changes
    // nothing either, as on an Amiga.
    static void set_default_pub_screen(void*, Machine&) {}

    static void get_screen_data(void* ctx, Machine& m) {
        Intuition& g = of(ctx);
        Bus b(m);
        const u32 buffer = m.cpu.a[0];
        const u32 size = m.cpu.d[0];
        const u32 type = m.cpu.d[1];
        u32 screen = m.cpu.a[1];
        if (screen == 0) {
            if (type != ndk::CUSTOMSCREEN && type != kWBENCHSCREEN) {
                native::set_result(m, 0);
                return;
            }
            screen = g.front_;
        }
        if (!g.has_screen(screen)) {
            native::set_result(m, 0);
            return;
        }
        const u32 bytes = size < ndk::Screen_SIZEOF ? size : ndk::Screen_SIZEOF;
        for (u32 i = 0; i < bytes; ++i) {
            b.w8(buffer + i, b.r8(screen + i));
        }
        if (b.ok()) {
            native::set_result(m, 1);
        }
    }

    static void open_screen_tag_list(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).open_screen_body(m.cpu.a[0], m.cpu.a[1]));
    }

    static void close_window(void* ctx, Machine& m) { of(ctx).close_window_body(m.cpu.a[0]); }

    // CloseWorkBench: the Workbench leaves the default screen so IPrefs can
    // reset it. Every window still open on it must be the Workbench's own or
    // one that stays through the reset.
    static void close_workbench(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        if (in.default_screen_ == 0) {
            native::set_result(m, 1);
            return;
        }
        for (const Intuition::WindowRecord& window : in.window_records_) {
            if (window.screen == in.default_screen_ &&
                (window.flags & ndk::WFLG_WBENCHWINDOW) == 0 && !window.survives_reset) {
                native::set_result(m, 0);
                return;
            }
        }
        if (in.visitors(in.default_screen_) != 0) {
            native::set_result(m, 0);
            return;
        }
        if (in.workbench_hooks_.close != nullptr &&
            !in.workbench_hooks_.close(in.workbench_hooks_.ctx)) {
            native::set_result(m, 0);
            return;
        }
        in.workbench_closed_ = true;
        in.workbench_closer_ = in.exec_->this_task();
        LogLine().text("intuition: Workbench closed").send();
        native::set_result(m, 1);
    }

    // OpenWorkBench: the default screen takes the mode, the palette and the
    // pens IPrefs sent, starts over, and the Workbench opens its windows
    // again.
    static void open_workbench(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        const u32 screen = in.default_screen_;
        if (screen == 0) {
            native::set_result(m, 0);
            return;
        }
        {
            LockSet locks(*in.exec_);
            if (!in.take_screen(locks, screen, LockWait::Block)) {
                native::set_result(m, 0);
                return;
            }
            Intuition::ScreenRecord* rec = in.find_screen_record(screen);
            if (rec != nullptr) {
                in.apply_screen_mode_prefs(*rec);
                in.apply_font_prefs(screen);
                in.apply_palette_prefs(*rec);
                in.apply_pen_prefs(screen);
                in.update_chrome_palette(screen);
                in.reset_screen(screen);
                in.publish_pens();
            }
        }
        // The Workbench opens its windows with none of the screen's locks
        // held: it reads the disk for them.
        in.open_workbench_windows();
        LogLine().text("intuition: Workbench opened").send();
        native::set_result(m, screen);
    }

    static void free_sys_request(void* ctx, Machine& m) {
        of(ctx).free_sys_request_body(m.cpu.a[0]);
    }

    // struct Remember (intuition/intuition.h): the next node, the size of
    // the block and the block AllocRemember got for it.
    static constexpr u32 rm_NextRemember = 0;
    static constexpr u32 rm_RememberSize = 4;
    static constexpr u32 rm_Memory = 8;
    static constexpr u32 kRememberBytes = 12;
    static constexpr u32 kMaxRemembered = 1u << 20;

    // AllocRemember(rememberKey A0, size D0, flags D1): AllocMem's block,
    // noted at the head of the key's list so FreeRemember can give it
    // back. 0 when either allocation fails.
    static void alloc_remember(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        Bus b(m);
        const u32 key = m.cpu.a[0];
        const u32 size = m.cpu.d[0];
        if (key == 0 || size == 0) {
            native::set_result(m, 0);
            return;
        }
        const u32 node = in.exec_->alloc_mem(kRememberBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (node == 0) {
            native::set_result(m, 0);
            return;
        }
        const u32 memory = in.exec_->alloc_mem(size, m.cpu.d[1]);
        if (memory == 0) {
            in.exec_->free_mem(node, kRememberBytes);
            native::set_result(m, 0);
            return;
        }
        b.w32(node + rm_NextRemember, b.r32(key));
        b.w32(node + rm_RememberSize, size);
        b.w32(node + rm_Memory, memory);
        b.w32(key, node);
        native::set_result(m, memory);
    }

    // FreeRemember(rememberKey A0, reallyForget D0): frees the key's
    // nodes, and the blocks they note as well when reallyForget is set,
    // and empties the key.
    static void free_remember(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        Bus b(m);
        const u32 key = m.cpu.a[0];
        if (key == 0) {
            return;
        }
        u32 node = b.r32(key);
        for (u32 i = 0; node != 0 && i < kMaxRemembered && b.ok(); ++i) {
            const u32 next = b.r32(node + rm_NextRemember);
            if (m.cpu.d[0] != 0) {
                const u32 memory = b.r32(node + rm_Memory);
                if (memory != 0) {
                    in.exec_->free_mem(memory, b.r32(node + rm_RememberSize));
                }
            }
            in.exec_->free_mem(node, kRememberBytes);
            node = next;
        }
        b.w32(key, 0);
    }

    static void easy_request_args(void* ctx, Machine& m) {
        native::set_result(m, static_cast<u32>(of(ctx).easy_request_body(
                                  m.cpu.a[0], m.cpu.a[1], m.cpu.a[2], m.cpu.a[3])));
    }

    static void build_easy_request_args(void* ctx, Machine& m) {
        native::set_result(
            m, of(ctx).build_easy_request_body(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0], m.cpu.a[3]));
    }

    static void auto_request(void* ctx, Machine& m) {
        native::set_result(
            m, of(ctx).auto_request_body(m.cpu.a[0], m.cpu.a[1], m.cpu.a[2], m.cpu.a[3],
                                         m.cpu.d[0], m.cpu.d[1],
                                         static_cast<i32>(m.cpu.d[2] & 0xFFFF),
                                         static_cast<i32>(m.cpu.d[3] & 0xFFFF))
                   ? 1
                   : 0);
    }

    static void sys_req_handler(void* ctx, Machine& m) {
        native::set_result(
            m, static_cast<u32>(of(ctx).sys_req_handler_body(m.cpu.a[0], m.cpu.a[1],
                                                             (m.cpu.d[0] & 0xFFFF) != 0)));
    }

    static void modify_idcmp(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).modify_idcmp_body(m.cpu.a[0], m.cpu.d[0]) ? 1 : 0);
    }

    static void open_window(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).open_window_body(m.cpu.a[0], 0, false));
    }

    static void open_window_tag_list(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).open_window_body(m.cpu.a[0], m.cpu.a[1], false));
    }

    static void set_window_titles(void* ctx, Machine& m) {
        of(ctx).set_window_titles_body(m.cpu.a[0], m.cpu.a[1], m.cpu.a[2], false);
    }

    static void refresh_window_frame(void* ctx, Machine& m) {
        of(ctx).refresh_window_frame_body(m.cpu.a[0]);
    }

    // MakeScreen(screen A0), RemakeDisplay() and RethinkDisplay(): the
    // screens are shown from what they hold, so these have the display
    // drawn again from it and give 0, the call's answer for success.
    static void make_screen(void* ctx, Machine& m) {
        if (m.cpu.a[0] != 0) {
            of(ctx).refresh_screen(m.cpu.a[0]);
        }
        native::set_result(m, 0);
    }

    static void rethink_display(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        if (in.front_screen() != 0) {
            in.refresh_screen(in.front_screen());
        }
        native::set_result(m, 0);
    }

    // ActivateWindow(window A0): the window becomes the active one.
    static void activate_window(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        if (in.window_open(m.cpu.a[0])) {
            in.activate_window(m.cpu.a[0]);
        }
    }

    // DisplayBeep(screen A0): there is no flash or sound to give, and the
    // call only asks for attention, so it does nothing.
    static void display_beep(void*, Machine&) {}

    static void window_to_back(void* ctx, Machine& m) {
        of(ctx).window_to_back_body(m.cpu.a[0]);
    }

    static void window_to_front(void* ctx, Machine& m) {
        of(ctx).window_to_front_body(m.cpu.a[0]);
    }

    static void window_limits(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).window_limits_body(
                                  m.cpu.a[0], static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                                  static_cast<i16>(m.cpu.d[1] & 0xFFFF), m.cpu.d[2] & 0xFFFF,
                                  m.cpu.d[3] & 0xFFFF)
                                  ? 1
                                  : 0);
    }

    // MoveWindow, SizeWindow and ChangeWindowBox take WORD values, signed.
    static i32 signed_word(const Machine& m, u32 reg) {
        return static_cast<i16>(m.cpu.d[reg] & 0xFFFF);
    }

    // MoveScreen(screen A0, dx D0, dy D1)
    static void move_screen(void* ctx, Machine& m) {
        of(ctx).move_screen_body(m.cpu.a[0], signed_word(m, 0), signed_word(m, 1));
    }

    // ScreenPosition(screen A0, flags D0, x1 D1, y1 D2, x2 D3, y2 D4): by
    // y1 rows, to row y1, or as little as keeps rows y1 to y2 of the screen
    // on the view. A screen opened with SA_Draggable FALSE moves only with
    // SPOS_FORCEDRAG.
    static void screen_position(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        const Intuition::ScreenRecord* rec = in.find_screen_record(m.cpu.a[0]);
        const u32 flags = m.cpu.d[0];
        if (rec == nullptr || (!rec->draggable && (flags & ndk::SPOS_FORCEDRAG) == 0)) {
            return;
        }
        // The guest's LONGs may be anything: the sums are made wide and
        // the top clamped before it is used.
        const i64 y1 = static_cast<i32>(m.cpu.d[2]);
        const i64 y2 = static_cast<i32>(m.cpu.d[4]);
        using Kind = Intuition::Change::Kind;
        Kind kind = Kind::ScreenMove;
        i64 top = y1;
        if ((flags & ndk::SPOS_ABSOLUTE) != 0) {
            top = y1;
        } else if ((flags & ndk::SPOS_MAKEVISIBLE) != 0) {
            const i64 view_height = in.view_of(*rec).height;
            top = std::max(std::min<i64>(rec->top, view_height - 1 - y2), -y1);
        } else {
            kind = Kind::ScreenMoveBy;
        }
        top = std::clamp<i64>(top, -0x8000'0000LL, 0x7FFF'FFFF);
        in.ask_change(Intuition::Change{kind, m.cpu.a[0], 0, static_cast<i32>(top)});
    }

    // ScreenDepth(screen A0, flags D0, reserved A1): to the back with
    // SDEPTH_TOBACK, else to the front. Screens have no families here, so
    // SDEPTH_INFAMILY changes nothing more.
    static void screen_depth(void* ctx, Machine& m) {
        const bool back = (m.cpu.d[0] & ndk::SDEPTH_TOBACK) != 0;
        of(ctx).ask_change(Intuition::Change{back ? Intuition::Change::Kind::ScreenToBack
                                                  : Intuition::Change::Kind::ScreenToFront,
                                             m.cpu.a[0]});
    }

    // WBenchToFront() and WBenchToBack(): the Workbench screen to the front
    // or the back; 0 when it is not open.
    static void wbench_to(Intuition& in, Machine& m, Intuition::Change::Kind kind) {
        const u32 screen = in.default_screen_;
        const bool open = screen != 0 && in.has_screen(screen);
        if (open) {
            in.ask_change(Intuition::Change{kind, screen});
        }
        native::set_result(m, open ? 1 : 0);
    }

    static void wbench_to_front(void* ctx, Machine& m) {
        wbench_to(of(ctx), m, Intuition::Change::Kind::ScreenToFront);
    }

    static void wbench_to_back(void* ctx, Machine& m) {
        wbench_to(of(ctx), m, Intuition::Change::Kind::ScreenToBack);
    }

    static void move_window(void* ctx, Machine& m) {
        of(ctx).move_window_body(m.cpu.a[0], signed_word(m, 0), signed_word(m, 1));
    }

    static void size_window(void* ctx, Machine& m) {
        of(ctx).size_window_body(m.cpu.a[0], signed_word(m, 0), signed_word(m, 1));
    }

    static void change_window_box(void* ctx, Machine& m) {
        of(ctx).change_window_box_body(m.cpu.a[0], signed_word(m, 0), signed_word(m, 1),
                                       signed_word(m, 2), signed_word(m, 3));
    }

    static void zip_window(void* ctx, Machine& m) { of(ctx).zip_window_body(m.cpu.a[0]); }

    static void add_gadget(void* ctx, Machine& m) {
        native::set_result(
            m, of(ctx).add_glist(m.cpu.a[0], m.cpu.a[1],
                                 static_cast<i16>(m.cpu.d[0] & 0xFFFF), 1));
    }

    // As on an Amiga, the gadgets after the prop gadget are drawn too.
    static void modify_prop(void* ctx, Machine& m) {
        of(ctx).new_modify_prop(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0] & 0xFFFF,
                                m.cpu.d[1] & 0xFFFF, m.cpu.d[2] & 0xFFFF, m.cpu.d[3] & 0xFFFF,
                                m.cpu.d[4] & 0xFFFF, -1);
    }

    static void off_gadget(void* ctx, Machine& m) {
        of(ctx).off_gadget_body(m.cpu.a[0], m.cpu.a[1]);
    }

    static void on_gadget(void* ctx, Machine& m) {
        of(ctx).on_gadget_body(m.cpu.a[0], m.cpu.a[1]);
    }

    // struct IntuiText: its pens, draw mode, place, font, text and the next
    // one of the chain. Text is in the topaz font, 8 pixels to a character.
    static constexpr u32 kItFrontPen = 0;
    static constexpr u32 kItBackPen = 1;
    static constexpr u32 kItDrawMode = 2;
    static constexpr u32 kItLeftEdge = 4;
    static constexpr u32 kItTopEdge = 6;
    static constexpr u32 kItChain = 64;

    // The characters of an IntuiText's string, at most kItMaxChars.
    static u32 read_itext(Bus& b, u32 it, u8* out) {
        const u32 text = it != 0 ? b.r32(it + kItText) : 0;
        const u32 chars = itext_chars(b, text);
        for (u32 i = 0; i < chars; ++i) {
            out[i] = static_cast<u8>(b.r8(text + i));
        }
        return b.ok() ? chars : 0;
    }

    // The font the IntuiText's ITextFont names when it is in memory, for
    // the caller to close; 0 when it names none.
    static u32 open_itext_font(Intuition& in, Bus& b, u32 it) {
        const u32 attr = it != 0 ? b.r32(it + kItTextFont) : 0;
        return attr != 0 && b.ok() ? in.graphics_->open_font(attr) : 0;
    }

    // IntuiTextLength: the width in pixels of the IntuiText at A0, in its
    // own font or else, having no RastPort to ask, in the default font.
    static void intui_text_length(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        Bus b(m);
        const u32 it = m.cpu.a[0];
        u8 buffer[kItMaxChars];
        const u32 chars = read_itext(b, it, buffer);
        const u32 own = open_itext_font(in, b, it);
        const u32 width = in.graphics_->text_width(
            own != 0 ? own : in.graphics_->default_font(), buffer, chars);
        in.graphics_->close_font(own);
        if (b.ok()) {
            native::set_result(m, width);
        }
    }

    // PrintIText(rp A0, itext A1, left D0, top D1): each IntuiText of the
    // chain at its place from left, top, the top of its text at that line,
    // in its own font or else in the RastPort's.
    static void print_itext(void* ctx, Machine& m) {
        Bus b(m);
        itext_chain(of(ctx), b, m.cpu.a[0], m.cpu.a[1], static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                    static_cast<i16>(m.cpu.d[1] & 0xFFFF));
    }

    static void itext_chain(Intuition& in, Bus& b, u32 rp, u32 it, i32 left, i32 top) {
        for (u32 step = 0; rp != 0 && it != 0 && step < kItChain; ++step) {
            u8 buffer[kItMaxChars];
            const u32 chars = read_itext(b, it, buffer);
            const i32 x = left + static_cast<i16>(b.r16(it + kItLeftEdge));
            const i32 y = top + static_cast<i16>(b.r16(it + kItTopEdge));
            const u32 front = b.r8(it + kItFrontPen);
            const u32 back = b.r8(it + kItBackPen);
            const u32 mode = b.r8(it + kItDrawMode);
            const u32 next = b.r32(it + kItNextText);
            if (!b.ok()) {
                return;
            }
            if (chars != 0) {
                const u32 own = open_itext_font(in, b, it);
                const u32 font = own != 0 ? own : b.r32(rp + ndk::rp_Font);
                in.graphics_->set_pens(rp, front, back, mode);
                in.graphics_->move(rp, x, y + in.graphics_->font_metrics(font).baseline);
                in.graphics_->plain_text_in(rp, font, buffer, chars);
                in.graphics_->close_font(own);
            }
            it = next;
        }
    }

    // Request(requester A0, window A1): the requester shows in the window,
    // whose own gadgets take no clicks until EndRequest or an end gadget.
    static void request(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).begin_request(m.cpu.a[0], m.cpu.a[1]) ? 1 : 0);
    }

    static void end_request(void* ctx, Machine& m) {
        of(ctx).end_request(m.cpu.a[0], m.cpu.a[1]);
    }

    // SetWindowPointerA: a pointer of a BitMap, a busy one included, is
    // not shown; the screen's stays.
    static void keep_pointer(void*, Machine&) {}

    // SetPointer(window A0, sprite A1, height D0, width D1, x offset D2,
    // y offset D3).
    static void set_pointer(void* ctx, Machine& m) {
        of(ctx).set_window_pointer(m.cpu.a[0], m.cpu.a[1], static_cast<i16>(m.cpu.d[0]),
                                   static_cast<i16>(m.cpu.d[1]), static_cast<i16>(m.cpu.d[2]),
                                   static_cast<i16>(m.cpu.d[3]));
    }

    // ClearPointer(window A0).
    static void clear_pointer(void* ctx, Machine& m) {
        of(ctx).clear_window_pointer(m.cpu.a[0]);
    }

    // ActivateGadget: a string gadget becomes the one being edited.
    static void activate_gadget(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).activate_string_body(m.cpu.a[0], m.cpu.a[1]) ? 1 : 0);
    }

    // ScrollWindowRaster(window A1, dx D0, dy D1, xmin D2, ymin D3, xmax D4,
    // ymax D5): the box of the window's raster scrolls; what it uncovers
    // takes pen 0 for the program to draw again.
    static void scroll_window_raster(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        const Intuition::WindowRecord* rec = in.find_window_record(m.cpu.a[1]);
        if (rec == nullptr) {
            return;
        }
        const auto word = [&](u32 r) { return static_cast<i32>(static_cast<i16>(r & 0xFFFF)); };
        in.graphics_->scroll(rec->rp, word(m.cpu.d[0]), word(m.cpu.d[1]), word(m.cpu.d[2]),
                             word(m.cpu.d[3]), word(m.cpu.d[4]), word(m.cpu.d[5]));
    }

    // DoubleClick(seconds D0, micros D1, seconds D2, micros D3): whether
    // the second click came within a second of the first, the Workbench's
    // double-click time.
    // DoubleClick: whether the two times lie no further apart than the
    // double-click time of the current Preferences.
    static void double_click(void* ctx, Machine& m) {
        const Intuition& in = of(ctx);
        constexpr u32 kDoubleClick = 20;  // struct timeval: seconds, micros
        u32 seconds = 0;
        u32 micros = 0;
        for (u32 i = 0; i < 4; ++i) {
            seconds = (seconds << 8) | in.prefs_[kDoubleClick + i];
            micros = (micros << 8) | in.prefs_[kDoubleClick + 4 + i];
        }
        const u64 limit =
            in.prefs_set_ ? static_cast<u64>(seconds) * 1000000 + micros : kDoubleClickUs;
        const u64 first = static_cast<u64>(m.cpu.d[0]) * 1000000 + m.cpu.d[1];
        const u64 second = static_cast<u64>(m.cpu.d[2]) * 1000000 + m.cpu.d[3];
        native::set_result(m, second >= first && second - first <= limit ? 1 : 0);
    }

    // CurrentTime(seconds A0, micros A1): the clock that stamps IntuiMessages.
    static void current_time(void* ctx, Machine& m) {
        const Intuition& in = of(ctx);
        const u64 us = in.clock_ != nullptr ? in.clock_() : 0;
        Bus b(m);
        b.w32(m.cpu.a[0], static_cast<u32>(us / 1000000));
        b.w32(m.cpu.a[1], static_cast<u32>(us % 1000000));
    }

    // OnMenu and OffMenu(window A0, menuNumber D0): the whole menu when the
    // number names no item, the item when it names no subitem.
    static void set_menu_enabled(Machine& m, bool on) {
        Bus b(m);
        const u32 window = m.cpu.a[0];
        const u32 number = m.cpu.d[0] & 0xFFFF;
        if (window == 0 || (number & 0x1F) == 0x1F) {
            return;
        }
        auto nth = [&](u32 first, u32 next_at, u32 index) {
            u32 at = first;
            for (u32 i = 0; at != 0 && i < index && b.ok(); ++i) {
                at = b.r32(at + next_at);
            }
            return at;
        };
        auto set = [&](u32 at, u16 bit) {
            const u32 flags = b.r16(at);
            b.w16(at, on ? flags | bit : flags & ~u32{bit});
        };
        const u32 menu = nth(b.r32(window + kWdMenuStrip), 0, number & 0x1F);
        const u32 item_number = (number >> 5) & 0x3F;
        if (menu == 0 || !b.ok()) {
            return;
        }
        if (item_number == 0x3F) {
            set(menu + kMuFlags, kMenuEnabled);
            return;
        }
        u32 item = nth(b.r32(menu + kMuFirstItem), 0, item_number);
        const u32 sub_number = (number >> 11) & 0x1F;
        if (item != 0 && sub_number != 0x1F) {
            item = nth(b.r32(item + kMiSubItem), 0, sub_number);
        }
        if (item != 0 && b.ok()) {
            set(item + kMiFlags, kItemEnabled);
        }
    }

    static void on_menu(void*, Machine& m) { set_menu_enabled(m, true); }

    static void off_menu(void*, Machine& m) { set_menu_enabled(m, false); }

    // ReportMouse(flag D0, window A0).
    static void report_mouse(void* ctx, Machine& m) {
        of(ctx).report_mouse_body(m.cpu.a[0], (m.cpu.d[0] & 0xFFFF) != 0);
    }

    // A colour field of struct Preferences.
    static void put_pref_colour(u8* prefs, u32 at, u32 rgb) {
        const u32 value = rgb4_of(rgb);
        prefs[at] = static_cast<u8>(value >> 8);
        prefs[at + 1] = static_cast<u8>(value);
    }

    // The colours of struct Preferences: color17..color19 of the pointer and
    // color0..color3 of the screen.
    static constexpr u32 kPrefsColor17 = 102;
    static constexpr u32 kPrefsColor0 = 110;
    static constexpr u32 kPrefsPointerColours = 3;
    static constexpr u32 kPrefsScreenColours = 4;

    // The default struct Preferences: topaz 8, the double-click time and the
    // default colours; the rest stays 0 until SetPrefs gives more.
    static void default_prefs(u8* prefs) {
        for (u32 i = 0; i < Intuition::kPrefsBytes; ++i) {
            prefs[i] = 0;
        }
        constexpr u32 kFontHeight = 0;
        constexpr u32 kDoubleClick = 20;  // struct timeval: seconds, micros
        prefs[kFontHeight] = 8;
        const u32 seconds = static_cast<u32>(kDoubleClickUs / 1000000);
        const u32 micros = static_cast<u32>(kDoubleClickUs % 1000000);
        for (u32 i = 0; i < 4; ++i) {
            prefs[kDoubleClick + i] = static_cast<u8>(seconds >> (24 - 8 * i));
            prefs[kDoubleClick + 4 + i] = static_cast<u8>(micros >> (24 - 8 * i));
        }
        for (u32 i = 0; i < kPrefsPointerColours; ++i) {
            put_pref_colour(prefs, kPrefsColor17 + i * 2, kDefaultPointerShape.rgb[1 + i]);
        }
        for (u32 pen = 0; pen < kPrefsScreenColours; ++pen) {
            put_pref_colour(prefs, kPrefsColor0 + pen * 2, kBasePalette[pen]);
        }
    }

    // The current Preferences, the default ones until something changes them.
    static u8* current_prefs(Intuition& in) {
        if (!in.prefs_set_) {
            default_prefs(in.prefs_);
            in.prefs_set_ = true;
        }
        return in.prefs_;
    }

    // The colours of the current Preferences follow those IPrefs sends.
    static void follow_palette_prefs(Intuition& in) {
        u8* prefs = current_prefs(in);
        for (u32 i = 0; i < kPrefsPointerColours; ++i) {
            put_pref_colour(prefs, kPrefsColor17 + i * 2, in.pointer_shapes_[0].rgb[1 + i]);
        }
        for (u32 pen = 0; pen < kPrefsScreenColours; ++pen) {
            if (in.palette_prefs_set_[pen]) {
                put_pref_colour(prefs, kPrefsColor0 + pen * 2, in.palette_prefs_[pen]);
            }
        }
    }

    static void copy_prefs_out(Machine& m, const u8* prefs) {
        Bus b(m);
        const u32 to = m.cpu.a[0];
        const u32 size = m.cpu.d[0] < Intuition::kPrefsBytes ? m.cpu.d[0] : Intuition::kPrefsBytes;
        for (u32 i = 0; to != 0 && i < size && b.ok(); ++i) {
            b.w8(to + i, prefs[i]);
        }
        native::set_result(m, to);
    }

    // GetDefPrefs(prefs A0, size D0): the defaults into prefs.
    static void get_def_prefs(void*, Machine& m) {
        u8 prefs[Intuition::kPrefsBytes];
        default_prefs(prefs);
        copy_prefs_out(m, prefs);
    }

    // GetPrefs(prefs A0, size D0): the preferences in use into prefs.
    static void get_prefs(void* ctx, Machine& m) {
        copy_prefs_out(m, current_prefs(of(ctx)));
    }

    // SetPrefs(prefs A0, size D0, inform D1): keeps prefs for GetPrefs.
    // Nothing on the screen follows them yet. TODO: apply them.
    static void set_prefs(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        Bus b(m);
        u8* prefs = current_prefs(in);
        const u32 from = m.cpu.a[0];
        const u32 size = m.cpu.d[0] < Intuition::kPrefsBytes ? m.cpu.d[0] : Intuition::kPrefsBytes;
        for (u32 i = 0; from != 0 && i < size && b.ok(); ++i) {
            prefs[i] = static_cast<u8>(b.r8(from + i));
        }
        native::set_result(m, from);
    }

    // SetIPrefs(prefs A0, size D0, type D1), private to IPrefs: type 1 is
    // the Workbench screen mode, type 2 the system and screen fonts, type 7 a
    // pointer image, type 8 the palette and the pointer colours and type 9
    // the two DrawInfo pen sets. Other types are preferences this does not use
    // yet. 0 back, except for type 7, which answers who owns the image's
    // BitMap.
    static void set_iprefs(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        const u32 prefs = m.cpu.a[0];
        const u32 size = m.cpu.d[0];
        u32 result = 0;
        if (m.cpu.d[1] == 1) {
            in.store_screen_mode_prefs(prefs, size);
        } else if (m.cpu.d[1] == 2) {
            in.store_font_prefs(prefs, size);
        } else if (m.cpu.d[1] == 7) {
            result = in.store_pointer_prefs(prefs, size);
        } else if (m.cpu.d[1] == 8) {
            in.store_palette_prefs(prefs, size);
            follow_palette_prefs(in);
            if (in.default_screen_ != 0) {
                auto* rec = in.find_screen_record(in.default_screen_);
                if (rec != nullptr) {
                    in.apply_palette_prefs(*rec);
                }
                in.update_chrome_palette(in.default_screen_);
                in.flush_palette();
                in.publish_pens();
            }
        } else if (m.cpu.d[1] == 9) {
            in.store_pen_prefs(prefs, size);
        }
        native::set_result(m, result);
    }

    // PubScreenStatus(screen A0, flags D0): makes the public screen private
    // or public again; bit 0 of D0 on success, clear for another screen and
    // for one that visitors or windows keep public.
    static void pub_screen_status(void* ctx, Machine& m) {
        Intuition& g = of(ctx);
        LockSet list(*g.exec_);
        list.add(g.pub_list_lock_);
        if (!list.obtain()) {
            return;
        }
        const u32 screen = m.cpu.a[0];
        const bool make_private = (m.cpu.d[0] & PSNF_PRIVATE) != 0;
        Intuition::ScreenRecord* rec =
            screen == g.public_screen() ? g.find_screen_record(screen) : nullptr;
        if (rec == nullptr || (make_private && !rec->pub_private &&
                               (g.visitors(screen) != 0 || g.has_windows(screen)))) {
            native::set_result(m, 0);
            return;
        }
        rec->pub_private = make_private;
        g.visits_changed(screen);
        native::set_result(m, 1);
    }

    // InitRequester: clears the struct Requester at A0.
    static void init_requester(void*, Machine& m) {
        Bus b(m);
        constexpr u32 kRequesterBytes = 112;
        for (u32 i = 0; m.cpu.a[0] != 0 && i < kRequesterBytes && b.ok(); ++i) {
            b.w8(m.cpu.a[0] + i, 0);
        }
    }

    // DrawBorder(rp A0, border A1, left D0, top D1): each Border of the
    // chain as lines through its points from left, top.
    static void draw_border(void* ctx, Machine& m) {
        Bus b(m);
        border_chain(of(ctx), b, m.cpu.a[0], m.cpu.a[1], static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                     static_cast<i16>(m.cpu.d[1] & 0xFFFF));
    }

    static void border_chain(Intuition& in, Bus& b, u32 rp, u32 border, i32 left, i32 top) {
        for (u32 step = 0; rp != 0 && border != 0 && step < kItChain; ++step) {
            const i32 x = left + static_cast<i16>(b.r16(border));
            const i32 y = top + static_cast<i16>(b.r16(border + 2));
            const u32 front = b.r8(border + 4);
            const u32 back = b.r8(border + 5);
            const u32 mode = b.r8(border + 6);
            const u32 count = b.r8(border + 7);
            const u32 points = b.r32(border + 8);
            const u32 next = b.r32(border + 12);
            if (!b.ok()) {
                return;
            }
            in.graphics_->set_pens(rp, front, back, mode);
            for (u32 i = 0; i < count && points != 0; ++i) {
                const i32 px = x + static_cast<i16>(b.r16(points + i * 4));
                const i32 py = y + static_cast<i16>(b.r16(points + i * 4 + 2));
                if (!b.ok()) {
                    return;
                }
                if (i == 0) {
                    in.graphics_->move(rp, px, py);
                    // A single point is drawn as one.
                    if (count == 1) {
                        in.graphics_->draw_line(rp, px, py);
                    }
                } else {
                    in.graphics_->draw_line(rp, px, py);
                }
            }
            border = next;
        }
    }

    // BOOPSI. A GadgetInfo goes with a method sent to a gadget of a window.
    static void new_object(void* ctx, Machine& m) {
        native::set_result(m,
                           of(ctx).boopsi_.new_object_body(m.cpu.a[0], m.cpu.a[1], m.cpu.a[2]));
    }

    static void dispose_object(void* ctx, Machine& m) {
        of(ctx).boopsi_.dispose_object_body(m.cpu.a[0]);
    }

    static void set_attrs(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).boopsi_.set_attrs_body(m.cpu.a[0], m.cpu.a[1], 0));
    }

    static void get_attr(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).boopsi_.get_attr_body(m.cpu.d[0], m.cpu.a[0], m.cpu.a[1]));
    }

    static void set_gadget_attrs(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        const u32 info = m.cpu.a[1] != 0 ? in.make_gadget_info(m.cpu.a[1]) : 0;
        const u32 result = in.boopsi_.set_attrs_body(m.cpu.a[0], m.cpu.a[3], info);
        in.free_gadget_info(info);
        native::set_result(m, result);
    }

    static void next_object(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).boopsi_.next_object_body(m.cpu.a[0]));
    }

    static void make_class(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).boopsi_.make_class_body(
                                  m.cpu.a[0], m.cpu.a[1], m.cpu.a[2], m.cpu.d[0], m.cpu.d[1]));
    }

    static void add_class(void* ctx, Machine& m) {
        of(ctx).boopsi_.add_class_body(m.cpu.a[0]);
    }

    static void remove_class(void* ctx, Machine& m) {
        of(ctx).boopsi_.remove_class_body(m.cpu.a[0]);
    }

    static void free_class(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).boopsi_.free_class_body(m.cpu.a[0]) ? 1 : 0);
    }

    // The GadgetInfo goes where the method has it: after the MethodID for
    // every method but ndk::OM_NEW, ndk::OM_SET, ndk::OM_NOTIFY and
    // ndk::OM_UPDATE, which take it after their tag list.
    static void do_gadget_method(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        Bus b(m);
        const u32 msg = m.cpu.a[3];
        const u32 method = b.r32(msg);
        if (!b.ok()) {
            return;
        }
        const u32 info = m.cpu.a[1] != 0 ? in.make_gadget_info(m.cpu.a[1]) : 0;
        if (method == ndk::OM_NEW || method == ndk::OM_SET || method == ndk::OM_NOTIFY ||
            method == ndk::OM_UPDATE) {
            b.w32(msg + 8, info);
        } else {
            b.w32(msg + 4, info);
        }
        const u32 result = b.ok() ? in.boopsi_.do_method(m.cpu.a[0], msg) : 0;
        in.free_gadget_info(info);
        native::set_result(m, result);
    }

    // ObtainGIRPort(ginfo A0): the RastPort a custom gadget draws through,
    // its window's own, with the layer locked until ReleaseGIRPort; 0 for
    // none, or when the window went while the caller waited.
    static void obtain_gi_rport(void* ctx, Machine& m) {
        Exec& exec = *of(ctx).exec_;
        Bus b(m);
        const u32 info = m.cpu.a[0];
        const u32 rp = info != 0 ? b.r32(info + ndk::gi_RastPort) : 0;
        const u32 layer = rp != 0 ? b.r32(rp + ndk::rp_Layer) : 0;
        if (!b.ok()) {
            return;
        }
        if (layer != 0 && exec.lockable(layer + ndk::ly_Lock) &&
            !exec.obtain_semaphore(layer + ndk::ly_Lock, false)) {
            native::set_result(m, 0);
            return;
        }
        native::set_result(m, rp);
    }

    // ReleaseGIRPort(rp A0).
    static void release_gi_rport(void* ctx, Machine& m) {
        Bus b(m);
        const u32 rp = m.cpu.a[0];
        const u32 layer = rp != 0 ? b.r32(rp + ndk::rp_Layer) : 0;
        if (b.ok() && layer != 0) {
            of(ctx).exec_->release_semaphore(layer + ndk::ly_Lock);
        }
    }

    // The pointer relative to the gadget's box, as two WORDs at A2.
    static void gadget_mouse(void* ctx, Machine& m) {
        Intuition& in = of(ctx);
        Bus b(m);
        const u32 gadget = m.cpu.a[0];
        const u32 window = m.cpu.a[1] != 0 ? b.r32(m.cpu.a[1] + ndk::gi_Window) : 0;
        const WindowView w = load_window(b, window);
        if (!w.ok) {
            return;
        }
        const Rect box = resolve_gadget_box(b, w, gadget);
        const Intuition::WindowRecord* wrec = in.find_window_record(window);
        const Intuition::ScreenPoint at =
            in.pointer_on(wrec != nullptr ? wrec->screen : in.input_screen_);
        b.w16(m.cpu.a[2], static_cast<u32>(at.x - w.left - box.x0));
        b.w16(m.cpu.a[2] + 2, static_cast<u32>(at.y - w.top - box.y0));
    }

    static void refresh_gadgets(void* ctx, Machine& m) {
        of(ctx).refresh_glist(m.cpu.a[0], m.cpu.a[1], -1);
    }

    static void remove_gadget(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).remove_glist(m.cpu.a[0], m.cpu.a[1], 1));
    }

    // The offsets are WORDs: only the low half of D0 and D1 counts.
    static void draw_image(void* ctx, Machine& m) {
        of(ctx).draw_image_body(m.cpu.a[0], m.cpu.a[1], static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                                static_cast<i16>(m.cpu.d[1] & 0xFFFF));
    }

    static void erase_image(void* ctx, Machine& m) {
        of(ctx).erase_image_body(m.cpu.a[0], m.cpu.a[1], static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                                 static_cast<i16>(m.cpu.d[1] & 0xFFFF));
    }

    static void draw_image_state(void* ctx, Machine& m) {
        of(ctx).draw_image_state_body(m.cpu.a[0], m.cpu.a[1],
                                      static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                                      static_cast<i16>(m.cpu.d[1] & 0xFFFF), m.cpu.d[2],
                                      m.cpu.a[2]);
    }

    static void refresh_glist(void* ctx, Machine& m) {
        of(ctx).refresh_glist_body(m.cpu.a[0], m.cpu.a[1],
                                   static_cast<i16>(m.cpu.d[0] & 0xFFFF));
    }

    static void add_glist(void* ctx, Machine& m) {
        native::set_result(
            m, of(ctx).add_glist_body(m.cpu.a[0], m.cpu.a[1],
                                      static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                                      static_cast<i16>(m.cpu.d[1] & 0xFFFF)));
    }

    static void remove_glist(void* ctx, Machine& m) {
        native::set_result(
            m, of(ctx).remove_glist_body(m.cpu.a[0], m.cpu.a[1],
                                         static_cast<i16>(m.cpu.d[0] & 0xFFFF)));
    }

    // QueryOverscan(displayID A0, rect A1, oScanType D0): the overscan
    // rectangle of the mode, 0,0,w-1,h-1 for every overscan type, as
    // GetDisplayInfoData gives it. FALSE for an unknown mode.
    static void query_overscan(void*, Machine& m) {
        const u32 rect = m.cpu.a[1];
        const display_modes::Mode* mode = display_modes::find(m.cpu.a[0]);
        if (mode == nullptr || rect == 0) {
            native::set_result(m, 0);
            return;
        }
        Bus b(m);
        b.w16(rect + 0, 0);
        b.w16(rect + 2, 0);
        b.w16(rect + 4, static_cast<u32>(mode->width) - 1);
        b.w16(rect + 6, static_cast<u32>(mode->height) - 1);
        native::set_result(m, b.ok() ? 1 : 0);
    }

    static void new_modify_prop(void* ctx, Machine& m) {
        of(ctx).new_modify_prop_body(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0] & 0xFFFF,
                                     m.cpu.d[1] & 0xFFFF, m.cpu.d[2] & 0xFFFF,
                                     m.cpu.d[3] & 0xFFFF, m.cpu.d[4] & 0xFFFF,
                                     static_cast<i16>(m.cpu.d[5] & 0xFFFF));
    }
};

// intuition's gated functions.
constexpr FunctionDef kCloseScreen{intuition_lvo::CloseScreen, "CloseScreen",
                                   IntuitionNatives::close_screen, 1, {Reg::A0}, false, 0,
                                   false};
constexpr FunctionDef kOpenScreenTagList{intuition_lvo::OpenScreenTagList, "OpenScreenTagList",
                                         IntuitionNatives::open_screen_tag_list, 2,
                                         {Reg::A0, Reg::A1}, false, 0, false};
constexpr FunctionDef kScreenToFront{intuition_lvo::ScreenToFront, "ScreenToFront",
                                     IntuitionNatives::screen_to_front, 1, {Reg::A0}, false, 0,
                                     false};
constexpr FunctionDef kMoveScreen{intuition_lvo::MoveScreen, "MoveScreen",
                                  IntuitionNatives::move_screen, 3,
                                  {Reg::A0, Reg::D0, Reg::D1}, false, 0, false};
constexpr FunctionDef kOpenWindowTagList{intuition_lvo::OpenWindowTagList, "OpenWindowTagList",
                                         IntuitionNatives::open_window_tag_list, 2,
                                         {Reg::A0, Reg::A1}, false, 0, false};
constexpr FunctionDef kCloseWindow{intuition_lvo::CloseWindow, "CloseWindow",
                                   IntuitionNatives::close_window, 1, {Reg::A0}, false, 0, false};
constexpr FunctionDef kBuildEasyRequestArgs{intuition_lvo::BuildEasyRequestArgs,
                                            "BuildEasyRequestArgs",
                                            IntuitionNatives::build_easy_request_args, 4,
                                            {Reg::A0, Reg::A1, Reg::D0, Reg::A3}, false, 0,
                                            false};
constexpr FunctionDef kSysReqHandler{intuition_lvo::SysReqHandler, "SysReqHandler",
                                     IntuitionNatives::sys_req_handler, 3,
                                     {Reg::A0, Reg::A1, Reg::D0}, false, 0, false};
constexpr FunctionDef kFreeSysRequest{intuition_lvo::FreeSysRequest, "FreeSysRequest",
                                      IntuitionNatives::free_sys_request, 1, {Reg::A0}, false,
                                      0, false};
constexpr FunctionDef kEasyRequestArgs{intuition_lvo::EasyRequestArgs, "EasyRequestArgs",
                                       IntuitionNatives::easy_request_args, 4,
                                       {Reg::A0, Reg::A1, Reg::A2, Reg::A3}, false, 0, false};
constexpr FunctionDef kAutoRequest{intuition_lvo::AutoRequest, "AutoRequest",
                                   IntuitionNatives::auto_request, 8,
                                   {Reg::A0, Reg::A1, Reg::A2, Reg::A3, Reg::D0, Reg::D1,
                                    Reg::D2, Reg::D3},
                                   false, 0, false};
constexpr FunctionDef kModifyIDCMP{intuition_lvo::ModifyIDCMP, "ModifyIDCMP",
                                   IntuitionNatives::modify_idcmp, 2, {Reg::A0, Reg::D0}, false,
                                   0, true};
constexpr FunctionDef kSetWindowTitles{intuition_lvo::SetWindowTitles, "SetWindowTitles",
                                       IntuitionNatives::set_window_titles, 3,
                                       {Reg::A0, Reg::A1, Reg::A2}, false, 0, true};
constexpr FunctionDef kRefreshWindowFrame{intuition_lvo::RefreshWindowFrame,
                                          "RefreshWindowFrame",
                                          IntuitionNatives::refresh_window_frame, 1, {Reg::A0},
                                          false, 0, false};
constexpr FunctionDef kWindowToFront{intuition_lvo::WindowToFront, "WindowToFront",
                                     IntuitionNatives::window_to_front, 1, {Reg::A0}, false, 0,
                                     false};
constexpr FunctionDef kWindowToBack{intuition_lvo::WindowToBack, "WindowToBack",
                                    IntuitionNatives::window_to_back, 1, {Reg::A0}, false, 0,
                                    false};
constexpr FunctionDef kWindowLimits{intuition_lvo::WindowLimits, "WindowLimits",
                                    IntuitionNatives::window_limits, 5,
                                    {Reg::A0, Reg::D0, Reg::D1, Reg::D2, Reg::D3}, false, 0,
                                    true};
constexpr FunctionDef kAddGList{intuition_lvo::AddGList, "AddGList",
                                IntuitionNatives::add_glist, 5,
                                {Reg::A0, Reg::A1, Reg::D0, Reg::D1, Reg::A2}, false, 0, false};
constexpr FunctionDef kRemoveGList{intuition_lvo::RemoveGList, "RemoveGList",
                                   IntuitionNatives::remove_glist, 3,
                                   {Reg::A0, Reg::A1, Reg::D0}, false, 0, false};
constexpr FunctionDef kRefreshGList{intuition_lvo::RefreshGList, "RefreshGList",
                                    IntuitionNatives::refresh_glist, 4,
                                    {Reg::A0, Reg::A1, Reg::A2, Reg::D0}, false, 0, false};
constexpr FunctionDef kNewModifyProp{intuition_lvo::NewModifyProp, "NewModifyProp",
                                     IntuitionNatives::new_modify_prop, 9,
                                     {Reg::A0, Reg::A1, Reg::A2, Reg::D0, Reg::D1, Reg::D2,
                                      Reg::D3, Reg::D4, Reg::D5},
                                     false, 0, false};
constexpr FunctionDef kOnGadget{intuition_lvo::OnGadget, "OnGadget",
                                IntuitionNatives::on_gadget, 3, {Reg::A0, Reg::A1, Reg::A2},
                                false, 0, true};
constexpr FunctionDef kOffGadget{intuition_lvo::OffGadget, "OffGadget",
                                 IntuitionNatives::off_gadget, 3, {Reg::A0, Reg::A1, Reg::A2},
                                 false, 0, true};
constexpr FunctionDef kActivateGadget{intuition_lvo::ActivateGadget, "ActivateGadget",
                                      IntuitionNatives::activate_gadget, 3,
                                      {Reg::A0, Reg::A1, Reg::A2}, false, 0, true};
constexpr FunctionDef kDrawImage{intuition_lvo::DrawImage, "DrawImage",
                                 IntuitionNatives::draw_image, 4,
                                 {Reg::A0, Reg::A1, Reg::D0, Reg::D1}, false, 0, false};
constexpr FunctionDef kDrawImageState{intuition_lvo::DrawImageState, "DrawImageState",
                                      IntuitionNatives::draw_image_state, 6,
                                      {Reg::A0, Reg::A1, Reg::D0, Reg::D1, Reg::D2, Reg::A2},
                                      false, 0, false};
constexpr FunctionDef kEraseImage{intuition_lvo::EraseImage, "EraseImage",
                                  IntuitionNatives::erase_image, 4,
                                  {Reg::A0, Reg::A1, Reg::D0, Reg::D1}, false, 0, false};
constexpr FunctionDef kReportMouse{intuition_lvo::ReportMouse, "ReportMouse",
                                   IntuitionNatives::report_mouse, 2, {Reg::D0, Reg::A0},
                                   false, 0, false};
constexpr FunctionDef kSetMenuStrip{intuition_lvo::SetMenuStrip, "SetMenuStrip",
                                    IntuitionNatives::set_menu_strip, 2, {Reg::A0, Reg::A1},
                                    false, 0, true};
constexpr FunctionDef kClearMenuStrip{intuition_lvo::ClearMenuStrip, "ClearMenuStrip",
                                      IntuitionNatives::clear_menu_strip, 1, {Reg::A0}, false,
                                      0, true};
constexpr FunctionDef kGetScreenDrawInfo{intuition_lvo::GetScreenDrawInfo, "GetScreenDrawInfo",
                                         IntuitionNatives::get_screen_draw_info, 1, {Reg::A0},
                                         false, 0, false};
constexpr FunctionDef kMoveWindow{intuition_lvo::MoveWindow, "MoveWindow",
                                  IntuitionNatives::move_window, 3, {Reg::A0, Reg::D0, Reg::D1},
                                  false, 0, false};
constexpr FunctionDef kSizeWindow{intuition_lvo::SizeWindow, "SizeWindow",
                                  IntuitionNatives::size_window, 3, {Reg::A0, Reg::D0, Reg::D1},
                                  false, 0, false};
constexpr FunctionDef kChangeWindowBox{intuition_lvo::ChangeWindowBox, "ChangeWindowBox",
                                       IntuitionNatives::change_window_box, 5,
                                       {Reg::A0, Reg::D0, Reg::D1, Reg::D2, Reg::D3}, false, 0,
                                       false};
constexpr FunctionDef kZipWindow{intuition_lvo::ZipWindow, "ZipWindow",
                                 IntuitionNatives::zip_window, 1, {Reg::A0}, false, 0, false};

// The BOOPSI gates, in the order of Boopsi::Gate.
constexpr FunctionDef kNewObjectA{intuition_lvo::NewObjectA, "NewObjectA",
                                  IntuitionNatives::new_object, 3,
                                  {Reg::A0, Reg::A1, Reg::A2}, false, 0, false};
constexpr FunctionDef kDisposeObject{intuition_lvo::DisposeObject, "DisposeObject",
                                     IntuitionNatives::dispose_object, 1, {Reg::A0}, false, 0,
                                     false};
constexpr FunctionDef kSetAttrsA{intuition_lvo::SetAttrsA, "SetAttrsA",
                                 IntuitionNatives::set_attrs, 2, {Reg::A0, Reg::A1}, false, 0,
                                 false};
constexpr FunctionDef kGetAttr{intuition_lvo::GetAttr, "GetAttr",
                               IntuitionNatives::get_attr, 3, {Reg::D0, Reg::A0, Reg::A1}, false,
                               0, false};
constexpr FunctionDef kNextObject{intuition_lvo::NextObject, "NextObject",
                                  IntuitionNatives::next_object, 1, {Reg::A0}, false, 0, true};
constexpr FunctionDef kMakeClass{intuition_lvo::MakeClass, "MakeClass",
                                 IntuitionNatives::make_class, 5,
                                 {Reg::A0, Reg::A1, Reg::A2, Reg::D0, Reg::D1}, false, 0,
                                 false};
constexpr FunctionDef kAddClass{intuition_lvo::AddClass, "AddClass",
                                IntuitionNatives::add_class, 1, {Reg::A0}, false, 0, true};
constexpr FunctionDef kRemoveClass{intuition_lvo::RemoveClass, "RemoveClass",
                                   IntuitionNatives::remove_class, 1, {Reg::A0}, false, 0, true};
constexpr FunctionDef kFreeClass{intuition_lvo::FreeClass, "FreeClass",
                                 IntuitionNatives::free_class, 1, {Reg::A0}, false, 0, false};

constexpr const FunctionDef* kBoopsiGates[] = {
    &kNewObjectA,  &kDisposeObject, &kSetAttrsA, &kGetAttr,   &kNextObject,
    &kMakeClass,   &kAddClass,      &kRemoveClass, &kFreeClass,
};

namespace {

struct IntuitionFunction {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr IntuitionFunction kIntuitionFunctions[] = {
    {intuition_lvo::IntuiTextLength, IntuitionNatives::intui_text_length, "IntuiTextLength"},
    {intuition_lvo::InitRequester, IntuitionNatives::init_requester, "InitRequester"},
    {intuition_lvo::DoubleClick, IntuitionNatives::double_click, "DoubleClick"},
    {intuition_lvo::CurrentTime, IntuitionNatives::current_time, "CurrentTime"},
    {intuition_lvo::OnMenu, IntuitionNatives::on_menu, "OnMenu"},
    {intuition_lvo::OffMenu, IntuitionNatives::off_menu, "OffMenu"},
    {intuition_lvo::ReportMouse, IntuitionNatives::report_mouse, "ReportMouse"},
    {intuition_lvo::GetDefPrefs, IntuitionNatives::get_def_prefs, "GetDefPrefs"},
    {intuition_lvo::GetPrefs, IntuitionNatives::get_prefs, "GetPrefs"},
    {intuition_lvo::SetPrefs, IntuitionNatives::set_prefs, "SetPrefs"},
    {intuition_lvo::SetIPrefs, IntuitionNatives::set_iprefs, "SetIPrefs"},
    {intuition_lvo::PubScreenStatus, IntuitionNatives::pub_screen_status, "PubScreenStatus"},
    {intuition_lvo::ScrollWindowRaster, IntuitionNatives::scroll_window_raster,
     "ScrollWindowRaster"},
    {intuition_lvo::ActivateGadget, IntuitionNatives::activate_gadget, "ActivateGadget"},
    {intuition_lvo::ClearPointer, IntuitionNatives::clear_pointer, "ClearPointer"},
    {intuition_lvo::SetPointer, IntuitionNatives::set_pointer, "SetPointer"},
    {intuition_lvo::SetWindowPointerA, IntuitionNatives::keep_pointer, "SetWindowPointerA"},
    {intuition_lvo::Request, IntuitionNatives::request, "Request"},
    {intuition_lvo::EndRequest, IntuitionNatives::end_request, "EndRequest"},
    {intuition_lvo::DrawBorder, IntuitionNatives::draw_border, "DrawBorder"},
    {intuition_lvo::PrintIText, IntuitionNatives::print_itext, "PrintIText"},
    {intuition_lvo::NewObjectA, IntuitionNatives::new_object, "NewObjectA"},
    {intuition_lvo::DisposeObject, IntuitionNatives::dispose_object, "DisposeObject"},
    {intuition_lvo::SetAttrsA, IntuitionNatives::set_attrs, "SetAttrsA"},
    {intuition_lvo::GetAttr, IntuitionNatives::get_attr, "GetAttr"},
    {intuition_lvo::SetGadgetAttrsA, IntuitionNatives::set_gadget_attrs, "SetGadgetAttrsA"},
    {intuition_lvo::NextObject, IntuitionNatives::next_object, "NextObject"},
    {intuition_lvo::MakeClass, IntuitionNatives::make_class, "MakeClass"},
    {intuition_lvo::AddClass, IntuitionNatives::add_class, "AddClass"},
    {intuition_lvo::RemoveClass, IntuitionNatives::remove_class, "RemoveClass"},
    {intuition_lvo::FreeClass, IntuitionNatives::free_class, "FreeClass"},
    {intuition_lvo::DoGadgetMethodA, IntuitionNatives::do_gadget_method, "DoGadgetMethodA"},
    {intuition_lvo::ObtainGIRPort, IntuitionNatives::obtain_gi_rport, "ObtainGIRPort"},
    {intuition_lvo::ReleaseGIRPort, IntuitionNatives::release_gi_rport, "ReleaseGIRPort"},
    {intuition_lvo::GadgetMouse, IntuitionNatives::gadget_mouse, "GadgetMouse"},
    {intuition_lvo::AddGadget, IntuitionNatives::add_gadget, "AddGadget"},
    {intuition_lvo::DrawImage, IntuitionNatives::draw_image, "DrawImage"},
    {intuition_lvo::EraseImage, IntuitionNatives::erase_image, "EraseImage"},
    {intuition_lvo::DrawImageState, IntuitionNatives::draw_image_state, "DrawImageState"},
    {intuition_lvo::CloseScreen, IntuitionNatives::close_screen, "CloseScreen"},
    {intuition_lvo::CloseWorkBench, IntuitionNatives::close_workbench, "CloseWorkBench"},
    {intuition_lvo::CloseWindow, IntuitionNatives::close_window, "CloseWindow"},
    {intuition_lvo::ModifyIDCMP, IntuitionNatives::modify_idcmp, "ModifyIDCMP"},
    {intuition_lvo::ModifyProp, IntuitionNatives::modify_prop, "ModifyProp"},
    {intuition_lvo::OffGadget, IntuitionNatives::off_gadget, "OffGadget"},
    {intuition_lvo::OnGadget, IntuitionNatives::on_gadget, "OnGadget"},
    {intuition_lvo::OpenScreen, IntuitionNatives::open_screen, "OpenScreen"},
    {intuition_lvo::AllocScreenBuffer, IntuitionNatives::alloc_screen_buffer,
     "AllocScreenBuffer"},
    {intuition_lvo::FreeScreenBuffer, IntuitionNatives::free_screen_buffer,
     "FreeScreenBuffer"},
    {intuition_lvo::ChangeScreenBuffer, IntuitionNatives::change_screen_buffer,
     "ChangeScreenBuffer"},
    {intuition_lvo::OpenWindow, IntuitionNatives::open_window, "OpenWindow"},
    {intuition_lvo::OpenWorkBench, IntuitionNatives::open_workbench, "OpenWorkBench"},
    {intuition_lvo::RefreshGadgets, IntuitionNatives::refresh_gadgets, "RefreshGadgets"},
    {intuition_lvo::RemoveGadget, IntuitionNatives::remove_gadget, "RemoveGadget"},
    {intuition_lvo::ScreenToBack, IntuitionNatives::screen_to_back, "ScreenToBack"},
    {intuition_lvo::DisplayBeep, IntuitionNatives::display_beep, "DisplayBeep"},
    {intuition_lvo::ActivateWindow, IntuitionNatives::activate_window, "ActivateWindow"},
    {intuition_lvo::MakeScreen, IntuitionNatives::make_screen, "MakeScreen"},
    {intuition_lvo::RemakeDisplay, IntuitionNatives::rethink_display, "RemakeDisplay"},
    {intuition_lvo::RethinkDisplay, IntuitionNatives::rethink_display, "RethinkDisplay"},
    {intuition_lvo::ScreenToFront, IntuitionNatives::screen_to_front, "ScreenToFront"},
    {intuition_lvo::MoveScreen, IntuitionNatives::move_screen, "MoveScreen"},
    {intuition_lvo::ScreenPosition, IntuitionNatives::screen_position, "ScreenPosition"},
    {intuition_lvo::ScreenDepth, IntuitionNatives::screen_depth, "ScreenDepth"},
    {intuition_lvo::WBenchToFront, IntuitionNatives::wbench_to_front, "WBenchToFront"},
    {intuition_lvo::WBenchToBack, IntuitionNatives::wbench_to_back, "WBenchToBack"},
    {intuition_lvo::SetWindowTitles, IntuitionNatives::set_window_titles, "SetWindowTitles"},
    {intuition_lvo::RefreshWindowFrame, IntuitionNatives::refresh_window_frame,
     "RefreshWindowFrame"},
    {intuition_lvo::WindowToBack, IntuitionNatives::window_to_back, "WindowToBack"},
    {intuition_lvo::WindowToFront, IntuitionNatives::window_to_front, "WindowToFront"},
    {intuition_lvo::WindowLimits, IntuitionNatives::window_limits, "WindowLimits"},
    {intuition_lvo::MoveWindow, IntuitionNatives::move_window, "MoveWindow"},
    {intuition_lvo::SizeWindow, IntuitionNatives::size_window, "SizeWindow"},
    {intuition_lvo::ChangeWindowBox, IntuitionNatives::change_window_box, "ChangeWindowBox"},
    {intuition_lvo::ZipWindow, IntuitionNatives::zip_window, "ZipWindow"},
    {intuition_lvo::LockIBase, IntuitionNatives::lock_i_base, "LockIBase"},
    {intuition_lvo::UnlockIBase, IntuitionNatives::unlock_i_base, "UnlockIBase"},
    {intuition_lvo::GetScreenData, IntuitionNatives::get_screen_data, "GetScreenData"},
    {intuition_lvo::RefreshGList, IntuitionNatives::refresh_glist, "RefreshGList"},
    {intuition_lvo::AddGList, IntuitionNatives::add_glist, "AddGList"},
    {intuition_lvo::RemoveGList, IntuitionNatives::remove_glist, "RemoveGList"},
    {intuition_lvo::NewModifyProp, IntuitionNatives::new_modify_prop, "NewModifyProp"},
    {intuition_lvo::QueryOverscan, IntuitionNatives::query_overscan, "QueryOverscan"},
    {intuition_lvo::LockPubScreen, IntuitionNatives::lock_pub_screen, "LockPubScreen"},
    {intuition_lvo::SetMenuStrip, IntuitionNatives::set_menu_strip, "SetMenuStrip"},
    {intuition_lvo::ResetMenuStrip, IntuitionNatives::set_menu_strip, "ResetMenuStrip"},
    {intuition_lvo::ClearMenuStrip, IntuitionNatives::clear_menu_strip, "ClearMenuStrip"},
    {intuition_lvo::ItemAddress, IntuitionNatives::item_address, "ItemAddress"},
    {intuition_lvo::BeginRefresh, IntuitionNatives::begin_refresh, "BeginRefresh"},
    {intuition_lvo::EndRefresh, IntuitionNatives::end_refresh, "EndRefresh"},
    {intuition_lvo::FreeSysRequest, IntuitionNatives::free_sys_request, "FreeSysRequest"},
    {intuition_lvo::AllocRemember, IntuitionNatives::alloc_remember, "AllocRemember"},
    {intuition_lvo::FreeRemember, IntuitionNatives::free_remember, "FreeRemember"},
    {intuition_lvo::EasyRequestArgs, IntuitionNatives::easy_request_args, "EasyRequestArgs"},
    {intuition_lvo::BuildEasyRequestArgs, IntuitionNatives::build_easy_request_args,
     "BuildEasyRequestArgs"},
    {intuition_lvo::SysReqHandler, IntuitionNatives::sys_req_handler, "SysReqHandler"},
    {intuition_lvo::AutoRequest, IntuitionNatives::auto_request, "AutoRequest"},
    {intuition_lvo::GetScreenDrawInfo, IntuitionNatives::get_screen_draw_info,
     "GetScreenDrawInfo"},
    {intuition_lvo::FreeScreenDrawInfo, IntuitionNatives::free_screen_draw_info,
     "FreeScreenDrawInfo"},
    {intuition_lvo::UnlockPubScreen, IntuitionNatives::unlock_pub_screen, "UnlockPubScreen"},
    {intuition_lvo::LockPubScreenList, IntuitionNatives::lock_pub_screen_list,
     "LockPubScreenList"},
    {intuition_lvo::UnlockPubScreenList, IntuitionNatives::unlock_pub_screen_list,
     "UnlockPubScreenList"},
    {intuition_lvo::GetDefaultPubScreen, IntuitionNatives::get_default_pub_screen,
     "GetDefaultPubScreen"},
    {intuition_lvo::SetDefaultPubScreen, IntuitionNatives::set_default_pub_screen,
     "SetDefaultPubScreen"},
    {intuition_lvo::OpenWindowTagList, IntuitionNatives::open_window_tag_list,
     "OpenWindowTagList"},
    {intuition_lvo::OpenScreenTagList, IntuitionNatives::open_screen_tag_list,
     "OpenScreenTagList"},
};

}

Rect Intuition::close_box_rect(i32 left, i32 top, const chrome::Metrics& metrics) {
    const Rect box = chrome::close_button_box(metrics);
    return Rect{left + box.x0, top + box.y0, left + box.x1, top + box.y1};
}

Rect Intuition::depth_box_rect(i32 left, i32 top, i32 width, const chrome::Metrics& metrics) {
    const Rect box = chrome::depth_button_box(width, metrics);
    return Rect{left + box.x0, top + box.y0, left + box.x1, top + box.y1};
}

Rect Intuition::zoom_box_rect(i32 left, i32 top, i32 width, u32 flags,
                              const chrome::Metrics& metrics) {
    const Rect box = chrome::zoom_button_box(width, flags, metrics);
    return Rect{left + box.x0, top + box.y0, left + box.x1, top + box.y1};
}

Rect Intuition::screen_depth_box_rect(i32 width, const chrome::Metrics& metrics) {
    const Rect box = chrome::depth_button_box(width, metrics);
    return Rect{box.x0, 0, width - 1, metrics.bar_height()};
}

Rect Intuition::size_box_rect(i32 left, i32 top, i32 width, i32 height, u32 flags) {
    const i32 right = left + width - 1;
    const i32 bottom = top + height - 1;
    const i32 y0 = (flags & ndk::WFLG_SIZEBBOTTOM) != 0 ? bottom - 8 : bottom - 10;
    return Rect{right - 10, y0, right - 1, bottom - 1};
}

bool Intuition::init(Machine& m, Exec& exec, Graphics& graphics, DisplayState& display) {
    machine_ = &m;
    exec_ = &exec;
    graphics_ = &graphics;
    display_ = &display;
    graphics.set_text_backdrop(&Intuition::bar_behind_text, this);
    graphics.set_vp_bitmap_shown(&Intuition::on_vp_bitmap, this);
    display.palette.ctx = this;
    display.palette.colormap_of = [](void* ctx, u32 bitmap) {
        return static_cast<const Intuition*>(ctx)->colormap_of_bitmap(bitmap);
    };
    clock_ = nullptr;
    base_ = 0;
    front_ = 0;
    default_screen_ = 0;
    screen_font_ = 0;
    screen_font_attr_ = 0;
    workbench_hooks_ = WorkbenchHooks{};
    workbench_redraw_ = nullptr;
    workbench_redraw_ctx_ = nullptr;
    workbench_retheme_ = nullptr;
    workbench_retheme_ctx_ = nullptr;
    screen_redraw_ = nullptr;
    screen_redraw_ctx_ = nullptr;
    workbench_closed_ = false;
    workbench_task_ = 0;
    workbench_hook_caller_ = 0;
    pub_screen_list_ = 0;
    reply_port_ = 0;
    active_window_ = 0;
    pressed_gadget_window_ = 0;
    pressed_gadget_screen_ = 0;
    pressed_gadget_ = GadgetKind::None;
    bar_button_lit_ = false;
    drag_ = Drag::None;
    drag_window_ = 0;
    drag_screen_ = 0;
    drag_gadget_ = 0;
    icon_drag_ = IconDrag{};
    drag_box_ = DragBox{};
    menu_.active = false;
    menu_.screen = 0;
    menu_.window = 0;
    menu_.strip = 0;
    menu_.title = menu_layout::kNoTitle;
    menu_.item = -1;
    menu_.sub = -1;
    menu_.sub_hover = false;
    menu_.title_count = 0;
    menu_.item_count = 0;
    menu_.sub_count = 0;
    menu_.overlay = Rect{0, 0, -1, -1};
    mouse_x_ = 0;
    mouse_y_ = 0;
    view_x_ = 0;
    view_y_ = 0;
    input_screen_ = 0;
    dropped_messages_ = 0;
    input_head_ = 0;
    input_count_ = 0;
    input_depth_ = 0;
    input_task_ = 0;
    input_stack_top_ = 0;
    custom_ = ActiveCustom{};
    string_ = ActiveString{};
    batches_.clear();
    changes_.clear();
    making_.clear();
    change_serial_ = 0;
    activations_ = 0;
    running_change_ = 0;
    running_task_ = 0;
    running_changes_ = false;
    removing_ = 0;
    visits_.clear();
    refreshes_.clear();
    ibase_lock_ = 0;
    pub_list_lock_ = 0;
    menu_lock_ = 0;
    menu_locked_ = false;
    command_down_ = kNoCommandKey;
    display.front_screen = 0;
    display.shown_count = 0;
    set_front_mode(display, kInvalidModeId);
    display.palette_dirty = false;
    screens_.clear();
    windows_.clear();
    messages_.clear();
    screen_records_.clear();
    window_records_.clear();
    exec.set_free_guard(&Intuition::keeps_plane_memory, this);
    requesters_.clear();
    gadget_hooks_.clear();
    blocks_.clear();
    for (bool& set : palette_prefs_set_) {
        set = false;
    }
    for (u32& rgb : palette_prefs_) {
        rgb = 0;
    }
    for (PenPrefs& prefs : pen_prefs_) {
        prefs = PenPrefs{};
    }
    wb_mode_ = ScreenModePrefs{};
    wb_mode_sent_ = false;
    for (PointerShape& shape : pointer_shapes_) {
        shape = kDefaultPointerShape;
    }
    for (u32& bitmap : pointer_bitmaps_) {
        bitmap = 0;
    }
    window_pointers_.clear();
    display.pointer = nullptr;
    for (bool& seen : unhandled_gadget_types_) {
        seen = false;
    }
    for (NativeVector& v : vectors_) {
        v = NativeVector{nullptr, nullptr};
    }
    for (FunctionSlot& s : slots_) {
        s = FunctionSlot{};
    }
    for (const IntuitionFunction& f : kIntuitionFunctions) {
        vectors_[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    const u32 reply_port = exec.create_port();
    if (reply_port == 0) {
        return false;
    }
    const u32 base = exec.make_native_library(kIntuitionName, kHombreLibVersion, vectors_, kVectors,
                                              this, kIntuitionBaseBytes, slots_);
    if (base == 0) {
        exec.delete_port(reply_port);
        return false;
    }
    reply_port_ = reply_port;
    {
        const InternalCall system(exec);
        ibase_lock_ = exec.alloc_mem(ndk::SS_SIZE, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        pub_list_lock_ = exec.alloc_mem(ndk::SS_SIZE, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        menu_lock_ = exec.alloc_mem(ndk::SS_SIZE, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    }
    if (ibase_lock_ == 0 || pub_list_lock_ == 0 || menu_lock_ == 0 ||
        !exec.add_program_end_hook(program_ended, this)) {
        return false;
    }
    exec.watch_semaphore(ibase_lock_);
    exec.watch_semaphore(pub_list_lock_);
    exec.watch_semaphore(menu_lock_);
    exec.set_task_end_hook(task_ended, this);
    exec.set_reply_handler(reply_port_, reply_message, this);
    display.damage = DamageSink{on_damage, this};
    boopsi_.set_gate_context(exec, base, slots_, kBoopsiGates);
    if (!boopsi_.init(m, exec)) {
        return false;
    }
    boopsi_.set_idcmp_update_hook(notify_idcmp_update, this);
    boopsi_.set_sys_image_renderer(draw_sys_image, this);
    if (boopsi_.make_native_class("buttongclass", boopsi_.gadget_class(), 0, button_class,
                                  this) == 0 ||
        boopsi_.make_native_class("propgclass", boopsi_.gadget_class(), kPropClassBytes,
                                  prop_class, this) == 0 ||
        boopsi_.make_native_class("strgclass", boopsi_.gadget_class(), kStrgClassBytes,
                                  strg_class, this) == 0 ||
        boopsi_.make_native_class("frameiclass", boopsi_.find_class_named("imageclass"),
                                  kFrameClassBytes, frame_class, this) == 0) {
        return false;
    }
    strg_class_ = boopsi_.find_class_named("strgclass");
    base_ = base;
    return true;
}

// The fields of the IntuitionBase past the Library node: ViewLord (a View)
// at 34, then ActiveWindow, ActiveScreen and FirstScreen, and further on
// MouseY and MouseX.
void Intuition::sync_base() {
    if (machine_ == nullptr || base_ == 0) {
        return;
    }
    Bus b(*machine_);
    u32 active_screen = front_;
    if (active_window_ != 0 && window_open(active_window_)) {
        const u32 screen = b.r32(active_window_ + ndk::wd_WScreen);
        if (b.ok() && screen != 0) {
            active_screen = screen;
        }
    }
    b.w32(base_ + kViewLordAt, front_ != 0 ? front_ + ndk::sc_ViewPort : 0);
    b.w32(base_ + kActiveWindowAt, active_window_ != 0 && window_open(active_window_)
                                       ? active_window_
                                       : 0);
    b.w32(base_ + kActiveScreenAt, active_screen);
    b.w32(base_ + kFirstScreenAt, front_);
    b.w16(base_ + kMouseYAt, static_cast<u32>(view_y_));
    b.w16(base_ + kMouseXAt, static_cast<u32>(view_x_));
}

void Intuition::begin_batch() {
    const u32 task = exec_ != nullptr ? exec_->this_task() : 0;
    for (Batch& batch : batches_) {
        if (batch.task == task) {
            ++batch.depth;
            return;
        }
    }
    batches_.push_back(Batch{task, 1});
}

bool Intuition::batching() const {
    const u32 task = exec_ != nullptr ? exec_->this_task() : 0;
    return std::any_of(batches_.begin(), batches_.end(),
                       [task](const Batch& batch) { return batch.task == task; });
}

void Intuition::flush_palette() {
    if (display_ == nullptr || !display_->palette_dirty || machine_ == nullptr || batching()) {
        return;
    }
    display_->palette_dirty = false;
    const u32 screen = display_->front_screen;
    if (screen == 0) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(screen);
    if (srec != nullptr) {
        if (chrome::style_for_depth(srec->depth) == chrome::Style::Modern) {
            compose(screen, Rect{0, 0, static_cast<i32>(srec->width) - 1,
                                 static_cast<i32>(srec->height) - 1});
        } else {
            refresh_screen(screen);
        }
        return;
    }
    Bus b(*machine_);
    const u32 width = b.r16(screen + ndk::sc_Width);
    const u32 height = b.r16(screen + ndk::sc_Height);
    if (b.ok() && width > 0 && height > 0) {
        refresh_full(*display_, *machine_, screen, width, height);
    }
}

void Intuition::set_workbench_hooks(const WorkbenchHooks& hooks) {
    workbench_hooks_ = hooks;
    workbench_task_ = exec_ != nullptr ? exec_->this_task() : 0;
}

void Intuition::set_workbench_redraw(WorkbenchRedraw redraw, void* ctx) {
    workbench_redraw_ = redraw;
    workbench_redraw_ctx_ = ctx;
}

void Intuition::set_workbench_retheme(WorkbenchRetheme retheme, void* ctx) {
    workbench_retheme_ = retheme;
    workbench_retheme_ctx_ = ctx;
}

void Intuition::set_screen_redraw(ScreenRedraw redraw, void* ctx) {
    screen_redraw_ = redraw;
    screen_redraw_ctx_ = ctx;
}

void Intuition::set_default_screen(u32 screen) {
    default_screen_ = screen;
    if (screen == 0) {
        return;
    }
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    apply_font_prefs(screen);
    apply_palette_prefs(*rec);
    apply_pen_prefs(screen);
    update_chrome_palette(screen);
    flush_palette();
    publish_pens();
}

void Intuition::apply_pen_prefs(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || rec->draw_info == 0 || machine_ == nullptr) {
        return;
    }
    const u16* pens = pen_prefs_for(rec->depth);
    if (pens == nullptr) {
        return;
    }
    Bus b(*machine_);
    for (u32 i = 0; i < kDriPenCount; ++i) {
        b.w16(rec->draw_info + kDrawInfoPensAt + i * 2, pens[i]);
    }
    if (default_candidate(screen)) {
        update_chrome_palette(screen);
    }
    publish_pens();
}

bool Intuition::default_candidate(u32 screen) const {
    return screen == default_screen_ || (default_screen_ == 0 && screen == front_);
}

const u16* Intuition::pen_prefs_for(u32 depth) const {
    const PenPrefs& prefs = pen_prefs_[depth > 2 ? 1 : 0];
    return prefs.set ? prefs.pen : nullptr;
}

// Type 7: the BitMap of the image, the hot spot, the width in words, the
// pointer size, the height, which pointer (0 normal, 1 busy) and a long of 0.
// The BitMap is kept, not copied: IPrefs frees the one that comes back.
u32 Intuition::store_pointer_prefs(u32 prefs, u32 size) {
    constexpr u32 kRecordBytes = 16;
    constexpr u32 kNoPreviousBitmap = 0xFFFFFFFF;
    constexpr u32 kMaxPlanes = 2;
    if (prefs == 0 || machine_ == nullptr || size < kRecordBytes) {
        return 0;
    }
    Bus b(*machine_);
    const u32 bitmap = b.r32(prefs);
    const u32 hot_x = b.r16(prefs + 4);
    const u32 hot_y = b.r16(prefs + 6);
    const u32 words = b.r16(prefs + 8);
    // +10 and +12 are the pointer's resolution choices, which a pointer
    // drawn on the screen's own pixels does without; the rows are the
    // BitMap's.
    const u32 which = b.r16(prefs + 14);
    if (!b.ok() || bitmap == 0 || words == 0 || which > 1) {
        return 0;
    }
    const u32 rows = b.r16(bitmap + ndk::bm_Rows);
    if (!b.ok() || rows == 0) {
        return 0;
    }
    const u32 bytes_per_row = b.r16(bitmap + ndk::bm_BytesPerRow);
    const u32 depth = b.r8(bitmap + ndk::bm_Depth);
    const u32 planes = depth < kMaxPlanes ? depth : kMaxPlanes;
    u32 width = words * 16;
    width = width < kMaxPointerWidth ? width : kMaxPointerWidth;
    width = width < bytes_per_row * 8 ? width : bytes_per_row * 8;
    const u32 height = rows < kMaxPointerHeight ? rows : kMaxPointerHeight;
    if (!b.ok() || planes == 0 || width == 0) {
        return 0;
    }
    const u32 width_bytes = (width + 7) / 8;
    const u8* plane_data[kMaxPlanes]{};
    for (u32 plane = 0; plane < planes; ++plane) {
        plane_data[plane] =
            b.bytes_at(b.r32(bitmap + ndk::bm_Planes + plane * 4),
                       (height - 1) * bytes_per_row + width_bytes);
    }
    if (!b.ok()) {
        return 0;
    }
    PointerShape& shape = pointer_shapes_[which];
    shape.width = static_cast<u16>(width);
    shape.height = static_cast<u16>(height);
    shape.hot_x = static_cast<i16>(hot_x);
    shape.hot_y = static_cast<i16>(hot_y);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u32 pixel = 0;
            for (u32 plane = 0; plane < planes; ++plane) {
                const u32 bits = plane_data[plane][y * bytes_per_row + (x >> 3)];
                pixel |= ((bits >> (7 - (x & 7))) & 1u) << plane;
            }
            shape.pixels[y][x] = static_cast<u8>(pixel);
        }
    }
    const u32 previous = pointer_bitmaps_[which];
    pointer_bitmaps_[which] = bitmap;
    // TODO: the busy pointer (which 1) shows with WA_BusyPointer; until
    // then it is only kept.
    if (which == 0) {
        // The active window's own pointer stays in front of it.
        display_->pointer = nullptr;
        show_pointer();
    }
    return previous != 0 ? previous : kNoPreviousBitmap;
}

void Intuition::set_pointer_colour(u32 colour, u32 rgb) {
    for (PointerShape& shape : pointer_shapes_) {
        shape.rgb[colour] = rgb;
    }
    shown_window_pointer_.rgb[colour] = rgb;
}

void Intuition::redraw_pointer() {
    if (display_ != nullptr) {
        refresh_screen(display_->front_screen);
    }
}

// Type 8: records of pen, red, green and blue, each 16 bits, ended by
// 0xFFFF. The high byte of a colour is its 8 bits. Pens 8 to 10 are the
// colours 1 to 3 of the pointer, not of a screen.
void Intuition::store_palette_prefs(u32 prefs, u32 size) {
    constexpr u32 kFirstPointerPen = 8;
    constexpr u32 kLastPointerPen = 10;
    if (prefs == 0 || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    u32 at = prefs;
    u32 used = 0;
    u32 entries = 0;
    bool pointer_changed = false;
    while (used + 2 <= size && entries < 256 && b.ok()) {
        const u32 pen = b.r16(at);
        if (!b.ok() || pen == 0xFFFF) {
            break;
        }
        if (used + 8 > size) {
            break;
        }
        const u32 rgb = ((b.r16(at + 2) >> 8) << 16) | ((b.r16(at + 4) >> 8) << 8) |
                        (b.r16(at + 6) >> 8);
        if (!b.ok()) {
            break;
        }
        if (pen >= kFirstPointerPen && pen <= kLastPointerPen) {
            set_pointer_colour(pen - kFirstPointerPen + 1, rgb);
            pointer_changed = true;
        } else if (pen < 256) {
            palette_prefs_[pen] = prefs_pen_rgb24(pen, rgb);
            palette_prefs_set_[pen] = true;
        }
        at += 8;
        used += 8;
        ++entries;
    }
    if (pointer_changed && display_->pointer != nullptr) {
        redraw_pointer();
    }
}

// Type 9: a count, a kind (0 for screens of four colours or fewer, 1 for
// the rest), four unused bytes and the pens, ended by 0xFFFF.
void Intuition::store_pen_prefs(u32 prefs, u32 size) {
    if (prefs == 0 || machine_ == nullptr || size < 8) {
        return;
    }
    Bus b(*machine_);
    const u32 count = b.r16(prefs);
    const u32 kind = b.r16(prefs + 2);
    if (!b.ok() || kind > 1) {
        return;
    }
    u32 n = count < kDriPenCount ? count : kDriPenCount;
    const u32 fit = (size - 8) / 2;
    if (n > fit) {
        n = fit;
    }
    PenPrefs& stored = pen_prefs_[kind];
    for (u32 i = 0; i < kDriPenCount; ++i) {
        stored.pen[i] = kDefaultDriPens[i];
    }
    for (u32 i = 0; i < n; ++i) {
        const u32 pen = b.r16(prefs + 8 + i * 2);
        if (!b.ok() || pen == 0xFFFF) {
            break;
        }
        // PEN_C3 to PEN_C0 name the palette's colours 4 to 7, which this
        // screen keeps in pens 4 to 7: its top pens are the chrome's.
        constexpr u32 kPenC3 = 0xFEFC;
        constexpr u32 kPenC0 = 0xFEFF;
        if (pen >= kPenC3 && pen <= kPenC0) {
            stored.pen[i] = static_cast<u16>(4 + (pen - kPenC3));
        } else if (pen < 256) {
            stored.pen[i] = static_cast<u16>(pen);
        }
    }
    stored.set = true;
}

// Type 1: the DisplayID, the Width and Height, the Depth and the Control
// word of the screenmode.prefs IPrefs read. Nothing changes on the screen
// until OpenWorkBench.
//
// Before it reads any preferences IPrefs sends the mode AmigaOS itself starts
// in: High Res, laced or not, at the mode's own size in four colours. The
// Workbench screen here starts in another, which stays, so that first record
// is nobody's choice. Sent again, it is the one a screenmode.prefs holds.
void Intuition::store_screen_mode_prefs(u32 prefs, u32 size) {
    constexpr u32 kRecordBytes = 12;
    constexpr u32 kHires = 0x8000;
    constexpr u32 kHiresLace = 0x8004;
    constexpr u32 kModeOwnSize = 0xFFFF;
    constexpr u32 kStartDepth = 2;
    constexpr u32 kStartControl = 2;
    if (prefs == 0 || machine_ == nullptr || size < kRecordBytes) {
        return;
    }
    Bus b(*machine_);
    const ScreenModePrefs record{true,
                                 b.r32(prefs),
                                 b.r16(prefs + 4),
                                 b.r16(prefs + 6),
                                 b.r16(prefs + 8),
                                 b.r16(prefs + 10)};
    if (!b.ok()) {
        return;
    }
    const bool starting_mode =
        !wb_mode_sent_ && (record.mode_id == kHires || record.mode_id == kHiresLace) &&
        record.width == kModeOwnSize && record.height == kModeOwnSize &&
        record.depth == kStartDepth && record.control == kStartControl;
    wb_mode_sent_ = true;
    if (!starting_mode) {
        wb_mode_ = record;
    }
}

void Intuition::apply_screen_mode_prefs(ScreenRecord& rec) {
    // A Width or Height of 0xFFFF is the mode's own size.
    constexpr u32 kModeOwnSize = 0xFFFF;
    if (!wb_mode_.set || machine_ == nullptr || exec_ == nullptr || graphics_ == nullptr ||
        display_ == nullptr) {
        return;
    }
    // On a listed HOMBRE mode the colours chosen pick the format.
    const display_modes::Mode* mode =
        display_modes::find(display_modes::resolve(wb_mode_.mode_id, wb_mode_.depth));
    const bool known = mode != nullptr;
    // A HOMBRE mode makes the screen deep, with 256 pens.
    const Surface surface = known ? Surface{mode->deep, mode->pixfmt} : Surface{};
    const u32 depth = surface.deep && wb_mode_.depth != 0 ? 8 : wb_mode_.depth;
    const u32 width = known && wb_mode_.width == kModeOwnSize ? mode->width : wb_mode_.width;
    const u32 height = known && wb_mode_.height == kModeOwnSize ? mode->height : wb_mode_.height;
    if (!known || depth == 0 || depth > mode->max_depth || !fits_a_bitmap(width, height)) {
        LogLine().text("intuition: Workbench screen mode ").hex(wb_mode_.mode_id)
            .text(" not usable").send();
        return;
    }
    if (same_display_mode(rec.mode_id, mode->id) && rec.width == width &&
        rec.height == height && rec.depth == depth) {
        return;
    }

    // Everything the new screen needs is allocated before anything of the old
    // one is let go, so that too little memory leaves the screen as it is.
    struct WindowFit {
        u32 window = 0;
        AxisFit x{};
        AxisFit y{};
        u32 bytes_per_row = 0;
        u32 plane_bytes = 0;
        u32 planes = 0;
    };
    std::vector<WindowFit> fits;
    ScreenBuffers fresh;
    bool allocated =
        fresh.size(width, height, depth, surface) && fresh.allocate(*exec_, *graphics_);
    for (const WindowRecord& w : window_records_) {
        if (!allocated) {
            break;
        }
        if (w.screen != rec.addr) {
            continue;
        }
        WindowFit& fit = fits.emplace_back();
        fit.window = w.addr;
        fit.x = fit_axis(w.left, w.width, w.min_w, w.lim_w, static_cast<i32>(rec.width),
                         static_cast<i32>(width));
        fit.y = fit_axis(w.top, w.height, w.min_h, w.lim_h, static_cast<i32>(rec.height),
                         static_cast<i32>(height));
        fit.bytes_per_row = (static_cast<u32>(fit.x.lim) + 15) / 16 * 2;
        fit.plane_bytes = depth * fit.bytes_per_row * static_cast<u32>(fit.y.lim);
        if (surface.deep &&
            !deep_size(static_cast<u32>(fit.x.lim), static_cast<u32>(fit.y.lim), surface.fmt,
                       fit.bytes_per_row, fit.plane_bytes)) {
            allocated = false;
            break;
        }
    }
    // Allocated once the windows are walked: a patch on AllocMem may open or
    // close windows.
    for (WindowFit& fit : fits) {
        if (!allocated) {
            break;
        }
        fit.planes = exec_->alloc_mem(fit.plane_bytes,
                                      (surface.deep ? ndk::MEMF_FAST : ndk::MEMF_CHIP) |
                                          kDisplayMemory);
        allocated = fit.planes != 0;
    }
    // A deep screen and its windows each take an entry in graphics' table
    // of deep bitmaps; those already deep keep theirs.
    if (allocated && surface.deep && !rec.surface.deep &&
        graphics_->deep_room() < 2 + static_cast<u32>(fits.size())) {
        allocated = false;
    }
    if (!allocated) {
        fresh.release(*exec_, *graphics_);
        for (const WindowFit& fit : fits) {
            if (fit.planes != 0) {
                exec_->free_mem(fit.planes, fit.plane_bytes);
            }
        }
        LogLine().text("intuition: no memory for the Workbench screen mode").send();
        return;
    }

    Bus b(*machine_);
    const u32 screen = rec.addr;
    free_display_pixels(*exec_, *graphics_, rec.planes, rec.planes_bytes);
    free_display_pixels(*exec_, *graphics_, rec.backdrop_planes, rec.backdrop_planes_bytes);
    exec_->free_mem(rec.colors, rec.colors_bytes);
    exec_->free_mem(rec.low_colors, rec.low_colors_bytes);
    rec.take(fresh);
    rec.width = width;
    rec.height = height;
    rec.depth = depth;
    rec.mode_id = mode->id;
    rec.pending = Rect{0, 0, -1, -1};
    rec.surface = surface;
    if (!surface.deep) {
        graphics_->release_palette(rec.colormap);
    }
    rec.palette = surface.deep ? graphics_->palette_for(rec.colormap) : nullptr;
    write_screen_size(b, screen, width, height, *mode);
    fresh.attach(b, *graphics_, screen + ndk::sc_BitMap, rec.backdrop_bitmap, rec.colormap,
                 height, depth, rec.palette);
    write_default_palette(b, depth, fresh.colors, fresh.low_colors, nullptr, nullptr);
    record_chrome_pens(rec);
    rec.chrome_owned = rec.depth >= 5;
    if (surface.deep) {
        graphics_->palettes_changed();
    }
    graphics_->set_vp_mode_id(screen + ndk::sc_ViewPort, mode->id);
    ++display_->palette_gen;
    if (display_->front_screen == screen) {
        show_front_mode(mode->id);
    }
    // A shorter view may leave the screen's top below it.
    place_screen(rec, rec.top);
    publish_view();
    if (rec.draw_info != 0) {
        // The pens that fit the new depth, as a DrawInfo made now would have.
        const u16* pens = pen_prefs_for(depth);
        b.w16(rec.draw_info + kDriDepth, depth);
        for (u32 i = 0; i < kDriPenCount; ++i) {
            b.w16(rec.draw_info + kDrawInfoPensAt + i * 2,
                  pens != nullptr ? pens[i] : kDefaultDriPens[i]);
        }
    }
    const chrome::DrawInfoPens pens = screen_pens(b, rec.draw_info, pen_prefs_for(depth));

    // A window has its own planes in the depth of its screen. Its borders,
    // gadgets and whatever its size hook draws come back on the cleared ones.
    begin_batch();
    for (const WindowFit& fit : fits) {
        // A size hook of a window before this one may have closed it.
        WindowRecord* found = find_window_record(fit.window);
        if (found == nullptr) {
            exec_->free_mem(fit.planes, fit.plane_bytes);
            continue;
        }
        WindowRecord& wrec = *found;
        // The old planes go once the window shows the new ones: a patch on
        // FreeMem may close the window.
        const u32 old_planes = wrec.planes;
        const u32 old_planes_bytes = wrec.planes_bytes;
        wrec.planes = fit.planes;
        wrec.planes_bytes = fit.plane_bytes;
        wrec.left = fit.x.at;
        wrec.top = fit.y.at;
        wrec.width = fit.x.size;
        wrec.height = fit.y.size;
        wrec.min_w = fit.x.min;
        wrec.min_h = fit.y.min;
        wrec.lim_w = fit.x.lim;
        wrec.lim_h = fit.y.lim;
        wrec.max_w = fit.x.lim;
        wrec.max_h = fit.y.lim;
        if (surface.deep) {
            if (graphics_->attach_deep(wrec.bitmap, wrec.planes, wrec.planes_bytes,
                                       fit.bytes_per_row, static_cast<u32>(fit.x.lim),
                                       static_cast<u32>(fit.y.lim), surface.fmt, rec.palette,
                                       rec.colormap)) {
                graphics_->deep(wrec.bitmap)->layer = wrec.layer;
            }
        } else {
            graphics_->detach_deep(wrec.bitmap);
            init_planar_bitmap(b, wrec.bitmap, fit.bytes_per_row, static_cast<u32>(fit.y.lim),
                               depth, wrec.planes);
        }
        const auto put = [&](u32 at, i32 value) { b.w16(at, static_cast<u32>(value)); };
        put(wrec.addr + ndk::wd_LeftEdge, wrec.left);
        put(wrec.addr + ndk::wd_TopEdge, wrec.top);
        put(wrec.addr + ndk::wd_Width, wrec.width);
        put(wrec.addr + ndk::wd_Height, wrec.height);
        put(wrec.addr + ndk::wd_MinWidth, wrec.min_w);
        put(wrec.addr + ndk::wd_MinHeight, wrec.min_h);
        put(wrec.addr + ndk::wd_MaxWidth, wrec.lim_w);
        put(wrec.addr + ndk::wd_MaxHeight, wrec.lim_h);
        place_layers(b, wrec);

        const u32 window = wrec.addr;
        WindowView w = load_window(b, window);
        w.rp = wrec.rp;
        {
            const FrameClip frame(b, wrec.rp, [&] { return window_open(window); });
            chrome::draw_window_chrome(*graphics_, b, wrec.rp,
                                       to_chrome(w, active_window_ == window,
                                                 held_bar_button(window), window_metrics(window),
                                                 pens));
        }
        if (w.first_gadget != 0) {
            draw_gadget_list(b, window, w.first_gadget, kMaxGadgets);
        }
        exec_->free_mem(old_planes, old_planes_bytes);
        // A gadget's own drawing code may close the window, and the hook too.
        WindowRecord* kept = find_window_record(window);
        if (kept != nullptr && kept->size_hook != nullptr) {
            kept->size_hook(kept->size_ctx, window);
            kept = find_window_record(window);
        }
        if (kept != nullptr && window_open(window)) {
            post_newsize(*kept);
        }
    }
    end_batch();
    LogLine().text("intuition: Workbench screen ").dec(width).text("x").dec(height).text("x")
        .dec(depth).send();
}

void Intuition::open_workbench_windows() {
    if (!workbench_closed_) {
        return;
    }
    workbench_closed_ = false;
    workbench_closer_ = 0;
    if (workbench_hooks_.open != nullptr) {
        const u32 outer = workbench_hook_caller_;
        workbench_hook_caller_ = exec_->this_task();
        workbench_hooks_.open(workbench_hooks_.ctx);
        workbench_hook_caller_ = outer;
    }
}

void Intuition::reopen_workbench_closed_by(u32 task) {
    if (!workbench_closed_ || task == 0 || task != workbench_closer_) {
        return;
    }
    open_workbench_windows();
    LogLine().text("intuition: Workbench opened again after the program that closed it").send();
}

void Intuition::redraw_workbench_screen() {
    if (default_screen_ == 0) {
        return;
    }
    ask_change(Change{Change::Kind::RedrawScreen, default_screen_});
}

void Intuition::keep_through_workbench_reset(u32 window) {
    if (!window_open(window)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec != nullptr) {
        rec->survives_reset = true;
    }
    // IPrefs looks for windows that would block a reset itself, by the
    // WFLG_WBENCHWINDOW bit in each window's wd_Flags; the window carries
    // it there so IPrefs lets the reset go ahead as well.
    if (machine_ != nullptr) {
        Bus b(*machine_);
        b.w32(window + ndk::wd_Flags, b.r32(window + ndk::wd_Flags) | ndk::WFLG_WBENCHWINDOW);
    }
}

u32 Intuition::screen_font() const {
    if (screen_font_ != 0 || graphics_ == nullptr) {
        return screen_font_;
    }
    return graphics_->topaz_font();
}

u32 Intuition::screen_font_attr() const {
    if (screen_font_attr_ != 0 || graphics_ == nullptr) {
        return screen_font_attr_;
    }
    return graphics_->topaz_attr();
}

u32 Intuition::font_of_screen(u32 screen) const {
    const ScreenRecord* rec = find_screen_record(screen);
    return rec != nullptr ? rec->font : 0;
}

chrome::Metrics Intuition::font_chrome(u32 font) const {
    chrome::Metrics metrics;
    if (font == 0 || graphics_ == nullptr) {
        return metrics;
    }
    const Graphics::FontMetrics cell = graphics_->font_metrics(font);
    metrics.font = font;
    metrics.font_height = cell.y_size;
    metrics.font_baseline = cell.baseline;
    metrics.font_width = cell.x_size > 0 ? cell.x_size : metrics.font_width;
    return metrics;
}

const chrome::Metrics& Intuition::window_metrics(u32 window) const {
    static constexpr chrome::Metrics kBuiltIn{};
    const WindowRecord* rec = find_window_record(window);
    return rec != nullptr ? rec->metrics : kBuiltIn;
}

void Intuition::set_screen_font(ScreenRecord& rec, u32 text_attr, bool windows_inherit) {
    if (machine_ == nullptr || graphics_ == nullptr || rec.font_attr == 0) {
        return;
    }
    const auto fits_a_bar = [&](u32 font) {
        return graphics_->font_metrics(font).y_size <= chrome::kMaxTitleFontHeight;
    };
    u32 font = text_attr != 0 ? graphics_->open_font(text_attr) : 0;
    if (font != 0 && !fits_a_bar(font)) {
        graphics_->close_font(font);
        font = 0;
    }
    if (font == 0) {
        font = graphics_->default_font();
        font = fits_a_bar(font) ? font : graphics_->topaz_font();
        graphics_->hold_font(font);
    }
    graphics_->close_font(rec.font);
    rec.font = font;
    rec.windows_inherit_font = windows_inherit;
    rec.metrics = font_chrome(font);

    // The screen's own TextAttr names the font it got, so that a program
    // opening sc_Font gets the same one.
    Bus b(*machine_);
    const u32 name = rec.font_attr + ndk::TextAttr_SIZEOF;
    const u32 font_name = b.r32(font + ndk::LN_NAME);
    for (u32 i = 0; i + 1 < kScreenFontNameBytes; ++i) {
        const u32 c = font_name != 0 ? b.r8(font_name + i) : 0;
        b.w8(name + i, c);
        if (c == 0) {
            break;
        }
    }
    b.w8(name + kScreenFontNameBytes - 1, 0);
    b.w32(rec.font_attr + ndk::ta_Name, name);
    b.w16(rec.font_attr + ndk::ta_YSize, b.r16(font + ndk::tf_YSize));
    b.w8(rec.font_attr + ndk::ta_Style, b.r8(font + ndk::tf_Style));
    b.w8(rec.font_attr + ndk::ta_Flags, b.r8(font + ndk::tf_Flags) & ~ndk::FPF_REMOVED);
    b.w32(rec.addr + ndk::sc_Font, rec.font_attr);
    b.w8(rec.addr + ndk::sc_BarHeight, static_cast<u32>(rec.metrics.bar_height()));
    graphics_->set_font(rec.addr + ndk::sc_RastPort, font);
    if (rec.draw_info != 0) {
        b.w32(rec.draw_info + kDriFont, font);
    }
}

void Intuition::apply_font_prefs(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || screen != default_screen_ || machine_ == nullptr ||
        graphics_ == nullptr || (rec->font == screen_font() && !rec->windows_inherit_font)) {
        return;
    }
    for (const WindowRecord& window : window_records_) {
        if (window.screen == screen && (window.flags & ndk::WFLG_WBENCHWINDOW) != 0) {
            return;
        }
    }
    const i32 old_bar = rec->metrics.bar_height();
    set_screen_font(*rec, screen_font_attr(), false);
    // The patch on SetFont may have closed the screen.
    rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    const i32 bar = rec->metrics.bar_height();
    const i32 right = static_cast<i32>(rec->width) - 1;
    const i32 bottom = old_bar > bar ? old_bar : bar;
    const u32 background = background_pen(screen);
    Bus b(*machine_);
    begin_batch();
    graphics_->set_pens(rec->backdrop_rp, background, background, ndk::JAM2);
    graphics_->rect_fill(rec->backdrop_rp, 0, 0, right, bottom);
    if (!rec->quiet) {
        chrome::draw_screen_bar(*graphics_, b, rec->backdrop_rp, rec->width, rec->title,
                                screen_pens(b, rec->draw_info, pen_prefs_for(rec->depth)),
                                rec->metrics, screen_depth_held(screen));
    }
    compose(screen, Rect{0, 0, right, bottom});
    // A window the higher bar would reach under moves down below it.
    const bool quiet = rec->quiet;
    for (const WindowRecord& window : window_records_) {
        if (!quiet && window.screen == screen && window.top < bar &&
            (window.flags & ndk::WFLG_BACKDROP) == 0) {
            move_window_to(window.addr, window.left, bar);
        }
    }
    end_batch();
}

u32 Intuition::background_pen(u32 screen) {
    const u32 info = screen_draw_info(screen);
    if (info == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 pens = b.r32(info + kDriPens);
    return b.ok() && pens != 0 ? b.r16(pens + kDriBackgroundPen * 2) & 0xFF : 0;
}

// Type 2: a struct IFontPrefs, the font's TextAttr, its name and what it
// is. IPrefs closes the font when SetIPrefs returns, so the one Intuition
// keeps is opened here. A TextAttr is copied into Intuition's own guest
// memory, the name within it, and the previous one freed.
void Intuition::store_font_prefs(u32 prefs, u32 size) {
    if (prefs == 0 || size < kIFontPrefsBytes || machine_ == nullptr || graphics_ == nullptr ||
        exec_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    u8 ifont[kIFontPrefsBytes];
    for (u32 i = 0; i < kIFontPrefsBytes; ++i) {
        ifont[i] = static_cast<u8>(b.r8(prefs + i));
    }
    if (!b.ok()) {
        return;
    }
    const u32 type = (ifont[kIFontTypeOffset] << 8) | ifont[kIFontTypeOffset + 1];
    if (type > 1) {
        return;
    }
    const u32 attr = exec_->alloc_mem(kIFontAttrBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (attr == 0) {
        return;
    }
    const u32 name = attr + ndk::TextAttr_SIZEOF;
    for (u32 i = 0; i < kIFontNameBytes - 1; ++i) {
        b.w8(name + i, ifont[ndk::TextAttr_SIZEOF + i]);
    }
    b.w32(attr + ndk::ta_Name, name);
    b.w16(attr + ndk::ta_YSize, (ifont[ndk::ta_YSize] << 8) | ifont[ndk::ta_YSize + 1]);
    b.w8(attr + ndk::ta_Style, ifont[ndk::ta_Style]);
    b.w8(attr + ndk::ta_Flags, ifont[ndk::ta_Flags]);
    const u32 font = b.ok() ? graphics_->open_font(attr) : 0;
    if (font == 0) {
        exec_->free_mem(attr, kIFontAttrBytes);
        return;
    }
    if (type == 0) {
        graphics_->set_default_font(font);
        graphics_->close_font(font);
        exec_->free_mem(attr, kIFontAttrBytes);
        return;
    }
    graphics_->close_font(screen_font_);
    exec_->free_mem(screen_font_attr_, kIFontAttrBytes);
    screen_font_ = font;
    screen_font_attr_ = attr;
    apply_font_prefs(default_screen_);
}

void Intuition::write_colormap_rgb(ScreenRecord& rec, u32 pen, u32 rgb) {
    if (machine_ == nullptr || rec.colors == 0 || rec.depth == 0 ||
        pen >= (1u << rec.depth)) {
        return;
    }
    Bus b(*machine_);
    const u32 red = (rgb >> 16) & 0xFF;
    const u32 green = (rgb >> 8) & 0xFF;
    const u32 blue = rgb & 0xFF;
    b.w16(rec.colors + pen * 2, ((red >> 4) << 8) | ((green >> 4) << 4) | (blue >> 4));
    if (rec.low_colors != 0) {
        b.w16(rec.low_colors + pen * 2,
              ((red & 0xF) << 8) | ((green & 0xF) << 4) | (blue & 0xF));
    }
}

void Intuition::apply_palette_prefs(ScreenRecord& rec) {
    bool changed = false;
    for (u32 pen = 0; pen < 256; ++pen) {
        if (!palette_prefs_set_[pen]) {
            continue;
        }
        write_colormap_rgb(rec, pen, palette_prefs_[pen]);
        changed = true;
    }
    if (!changed) {
        return;
    }
    if (machine_ != nullptr) {
        Bus b(*machine_);
        write_top_pens(b, rec.depth, rec.colors, rec.low_colors, palette_prefs_set_);
    }
    record_chrome_pens(rec);
    // A deep screen's pens draw in graphics' copy of the palette.
    if (graphics_ != nullptr && rec.surface.deep) {
        graphics_->palettes_changed();
    }
    if (display_ == nullptr) {
        return;
    }
    ++display_->palette_gen;
    if (display_->front_screen == rec.addr) {
        display_->palette_dirty = true;
    }
}

bool Intuition::screen_pen_rgb(ScreenRecord& rec, u32* pen_rgb) {
    if (machine_ == nullptr || graphics_ == nullptr) {
        return false;
    }
    const u32 info = screen_draw_info(rec.addr);
    if (info == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 pens = b.r32(info + kDriPens);
    if (!b.ok() || pens == 0) {
        return false;
    }
    for (u32 i = 0; i < kDriPenCount; ++i) {
        // A pen the ColorMap does not have keeps the colour of the default
        // pen in its place.
        u32 pen = b.r16(pens + i * 2);
        u8 red = 0;
        u8 green = 0;
        u8 blue = 0;
        if (!b.ok()) {
            return false;
        }
        if (!graphics_->color_of(rec.colormap, pen, red, green, blue)) {
            pen = kDefaultDriPens[i];
            if (!graphics_->color_of(rec.colormap, pen, red, green, blue)) {
                continue;
            }
        }
        pen_rgb[i] = (static_cast<u32>(red) << 16) | (static_cast<u32>(green) << 8) | blue;
    }
    return true;
}

void Intuition::write_chrome_palette(ScreenRecord& rec, const u32* palette) {
    if (machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    // A pen shared by several chrome pens has the colour of the one it takes
    // its colour from.
    for (u32 chrome_pen = chrome::kDerivedBase; chrome_pen < chrome::kTopPenBase;
         ++chrome_pen) {
        const u32 pen = chrome::physical_pen(static_cast<u8>(chrome_pen), rec.depth);
        if (chrome::logical_pen(pen, rec.depth) == chrome_pen) {
            write_colormap_rgb(rec, pen, palette[chrome_pen - chrome::kDerivedBase]);
        }
    }
    write_top_pens(b, rec.depth, rec.colors, rec.low_colors, palette_prefs_set_);
    for (u32 i = 0; i < chrome::kDerivedCount; ++i) {
        rec.chrome_written[i] = palette[i];
    }
    rec.chrome_owned = true;
    if (rec.surface.deep) {
        graphics_->palettes_changed();
    }
    if (display_ != nullptr) {
        ++display_->palette_gen;
        if (display_->front_screen == rec.addr) {
            display_->palette_dirty = true;
        }
    }
}

void Intuition::write_theme_palette(ScreenRecord& rec, chrome::Theme theme) {
    u32 palette[chrome::kDerivedCount]{};
    chrome::theme_palette(theme, nullptr, palette);
    write_chrome_palette(rec, palette);
}

void Intuition::update_chrome_palette(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || chrome::style_for_depth(rec->depth) != chrome::Style::Modern ||
        machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    u32 pen_rgb[kDriPenCount]{};
    if (!screen_pen_rgb(*rec, pen_rgb)) {
        return;
    }
    u32 palette[chrome::kDerivedCount]{};
    chrome::theme_palette(chrome::theme(), pen_rgb, palette);
    for (u32 i = 0; i < chrome::kDrawInfoPens; ++i) {
        rec->chrome_basis[i] = pen_rgb[i];
    }
    write_chrome_palette(*rec, palette);
    flush_palette();
}

namespace {

// The colours of the screen's chrome pens now, each in its chrome pen's
// place; false when the ColorMap cannot be read. A pen several chrome pens
// share counts once, for the one it takes its colour from.
bool read_chrome_pens(Graphics& graphics, u32 colormap, u32 depth, u32* out) {
    for (u32 chrome_pen = chrome::kDerivedBase; chrome_pen < chrome::kTopPenBase;
         ++chrome_pen) {
        const u32 pen = chrome::physical_pen(static_cast<u8>(chrome_pen), depth);
        if (chrome::logical_pen(pen, depth) != chrome_pen) {
            out[chrome_pen - chrome::kDerivedBase] = 0;
            continue;
        }
        u8 red = 0;
        u8 green = 0;
        u8 blue = 0;
        if (!graphics.color_of(colormap, pen, red, green, blue)) {
            return false;
        }
        out[chrome_pen - chrome::kDerivedBase] =
            (static_cast<u32>(red) << 16) | (static_cast<u32>(green) << 8) | blue;
    }
    return true;
}

}

void Intuition::record_chrome_pens(ScreenRecord& rec) {
    if (rec.depth < 5 || rec.colors == 0 || graphics_ == nullptr) {
        return;
    }
    u32 now[chrome::kDerivedCount]{};
    if (!read_chrome_pens(*graphics_, rec.colormap, rec.depth, now)) {
        return;
    }
    for (u32 i = 0; i < chrome::kDerivedCount; ++i) {
        const u32 chrome_pen = chrome::kDerivedBase + i;
        const u32 pen = chrome::physical_pen(static_cast<u8>(chrome_pen), rec.depth);
        if (chrome::logical_pen(pen, rec.depth) == chrome_pen) {
            rec.chrome_written[i] = now[i];
        }
    }
}

chrome::Skin Intuition::gadget_skin(u32 rp) {
    if (machine_ == nullptr || rp == 0) {
        return chrome::Skin::Classic;
    }
    Bus b(*machine_);
    const chrome::Skin skin = chrome::skin_for_depth(chrome::rastport_depth(b, rp));
    if (skin != chrome::Skin::OS4 && skin != chrome::Skin::Elementary) {
        return skin;
    }
    return gadget_chrome_owned(rp) ? skin : chrome::Skin::Classic;
}

bool Intuition::gadget_chrome_owned(u32 rp) {
    if (machine_ == nullptr || rp == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 bitmap = b.r32(rp + ndk::rp_BitMap);
    if (!b.ok() || bitmap == 0) {
        return false;
    }
    u32 screen = 0;
    for (const WindowRecord& wrec : window_records_) {
        if (wrec.bitmap == bitmap) {
            screen = wrec.screen;
            break;
        }
    }
    const ScreenRecord* srec = nullptr;
    if (screen != 0) {
        srec = find_screen_record(screen);
    } else {
        for (const ScreenRecord& rec : screen_records_) {
            if (rec.addr + ndk::sc_BitMap == bitmap || rec.shown == bitmap ||
                rec.backdrop_bitmap == bitmap) {
                srec = &rec;
                break;
            }
        }
    }
    return srec != nullptr && srec->chrome_owned;
}

void Intuition::set_pen_watch(void (*watch)(void* ctx, const u32* pen_rgb), void* ctx) {
    pen_watch_ = watch;
    pen_watch_ctx_ = ctx;
    pen_rgb_published_ = false;
}

void Intuition::publish_pens() {
    if (pen_watch_ == nullptr || machine_ == nullptr) {
        return;
    }
    const u32 screen = default_screen_ != 0 ? default_screen_ : front_;
    ScreenRecord* rec = screen != 0 ? find_screen_record(screen) : nullptr;
    if (rec == nullptr) {
        return;
    }
    u32 pen_rgb[chrome::kDrawInfoPens]{};
    if (!screen_pen_rgb(*rec, pen_rgb)) {
        return;
    }
    if (pen_rgb_published_ &&
        std::equal(std::begin(pen_rgb), std::end(pen_rgb), std::begin(published_pen_rgb_))) {
        return;
    }
    for (u32 i = 0; i < chrome::kDrawInfoPens; ++i) {
        published_pen_rgb_[i] = pen_rgb[i];
    }
    pen_rgb_published_ = true;
    pen_watch_(pen_watch_ctx_, published_pen_rgb_);
}

// The input task makes the change, where it may wait for every lock it
// takes: the one asking may be a poll that interrupted a program in the
// middle of its drawing. Every pick is queued, one back to the theme in use
// too, as a pick queued before it may not have been made yet.
void Intuition::set_theme(chrome::Theme theme) {
    Change change{Change::Kind::Retheme, 0};
    change.theme = static_cast<u8>(theme);
    ask_later(change);
}

void Intuition::refresh_screen_gadgets(u32 screen) {
    const ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr || machine_ == nullptr) {
        return;
    }
    std::vector<u32> windows;
    u32 window = srec->first_window;
    for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
        windows.push_back(window);
        const WindowRecord* wrec = find_window_record(window);
        if (wrec == nullptr) {
            break;
        }
        window = wrec->next_window;
    }
    Bus b(*machine_);
    for (const u32 id : windows) {
        if (!window_open(id)) {
            continue;
        }
        if (const Requester* req = find_requester(id)) {
            paint_requester_body(*req);
        }
        const u32 first = b.r32(id + ndk::wd_FirstGadget);
        if (b.ok() && first != 0) {
            draw_gadget_list(b, id, first, kMaxGadgets);
        }
        // The window's requesters lie over its gadgets, the oldest lowest;
        // each is drawn again whole, its gadgets with it.
        std::vector<Block> requests;
        for (const Block& block : blocks_) {
            if (block.window == id) {
                requests.push_back(block);
            }
        }
        for (const Block& block : requests) {
            if (window_open(id) && block.box.x1 >= block.box.x0 &&
                block.box.y1 >= block.box.y0) {
                draw_requester(b, block);
            }
        }
    }
}

void Intuition::retheme_now(chrome::Theme theme) {
    const chrome::Theme old = chrome::theme();
    if (old == theme || machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    struct ScreenState {
        u32 addr;
        bool owned;
    };
    std::vector<ScreenState> screens;
    screens.reserve(screen_records_.size());
    for (ScreenRecord& srec : screen_records_) {
        if (srec.addr == 0) {
            continue;
        }
        screens.push_back(ScreenState{srec.addr, srec.chrome_owned});
    }
    chrome::set_theme(theme);
    begin_batch();
    for (const ScreenState& state : screens) {
        if (!state.owned) {
            continue;
        }
        ScreenRecord* rec = find_screen_record(state.addr);
        if (rec == nullptr) {
            continue;
        }
        if (default_candidate(rec->addr)) {
            update_chrome_palette(rec->addr);
        } else {
            write_theme_palette(*rec, theme);
        }
    }
    if (workbench_retheme_ != nullptr) {
        workbench_retheme_(workbench_retheme_ctx_);
    }
    for (const ScreenState& state : screens) {
        const ScreenRecord* srec = find_screen_record(state.addr);
        if (srec == nullptr || srec->depth == 0 ||
            !chrome::chrome_differs(old, theme, srec->depth)) {
            continue;
        }
        const u32 screen = state.addr;
        std::vector<u32> windows;
        u32 window = srec->first_window;
        for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
            windows.push_back(window);
            const WindowRecord* wrec = find_window_record(window);
            if (wrec == nullptr) {
                break;
            }
            window = wrec->next_window;
        }
        if (!srec->quiet) {
            redraw_screen_bar(screen);
        }
        for (const u32 id : windows) {
            if (window_open(id)) {
                refresh_window_frame_now(id);
            }
        }
        refresh_screen_gadgets(screen);
        const ScreenRecord* after = find_screen_record(screen);
        if (after != nullptr) {
            compose(screen, Rect{0, 0, static_cast<i32>(after->width) - 1,
                                 static_cast<i32>(after->height) - 1});
        }
    }
    end_batch();
    publish_pens();
}

void Intuition::palette_moved_now(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec != nullptr && rec->depth >= 5) {
        bool taken = false;
        if (rec->chrome_owned && rec->colors != 0 && graphics_ != nullptr) {
            for (u32 i = 0; i < chrome::kDerivedCount && !taken; ++i) {
                const u32 chrome_pen = chrome::kDerivedBase + i;
                const u32 pen = chrome::physical_pen(static_cast<u8>(chrome_pen), rec->depth);
                if (chrome::logical_pen(pen, rec->depth) != chrome_pen) {
                    continue;
                }
                u8 red = 0;
                u8 green = 0;
                u8 blue = 0;
                if (graphics_->color_of(rec->colormap, pen, red, green, blue)) {
                    const u32 colour = (static_cast<u32>(red) << 16) |
                                       (static_cast<u32>(green) << 8) | blue;
                    taken = colour != rec->chrome_written[i];
                }
            }
        }
        if (taken) {
            rec->chrome_owned = false;
            refresh_screen_gadgets(screen);
        }
        if (default_candidate(screen) && rec->chrome_owned) {
            u32 pen_rgb[chrome::kDrawInfoPens]{};
            rec = find_screen_record(screen);
            if (rec != nullptr && screen_pen_rgb(*rec, pen_rgb) &&
                !std::equal(std::begin(pen_rgb), std::end(pen_rgb),
                            std::begin(rec->chrome_basis))) {
                update_chrome_palette(screen);
            }
        }
    }
    publish_pens();
}

void Intuition::reset_screen(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    const u32 background = background_pen(screen);
    Bus b(*machine_);
    const i32 right = static_cast<i32>(rec->width) - 1;
    const i32 bottom = static_cast<i32>(rec->height) - 1;
    begin_batch();
    graphics_->set_pens(rec->backdrop_rp, background, background, ndk::JAM2);
    graphics_->rect_fill(rec->backdrop_rp, 0, 0, right, bottom);
    if (!rec->quiet) {
        chrome::draw_screen_bar(*graphics_, b, rec->backdrop_rp, rec->width, rec->title,
                                screen_pens(b, rec->draw_info, pen_prefs_for(rec->depth)),
                                rec->metrics, screen_depth_held(screen));
    }
    compose(screen, Rect{0, 0, right, bottom});
    end_batch();
}

void Intuition::redraw_workbench_screen_now(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || screen != default_screen_ || machine_ == nullptr ||
        graphics_ == nullptr) {
        return;
    }
    // What a program wrote into the screen bitmap while it had the display
    // is no window's or backdrop's drawing: it is dropped rather than
    // adopted, so that compose replaces it with what their owners drew.
    rec->composed.clear();
    reset_screen(screen);
    rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    std::vector<u32> windows;
    for (u32 window = rec->first_window;
         window != 0 && windows.size() <= window_records_.size();) {
        const WindowRecord* wrec = find_window_record(window);
        if (wrec == nullptr) {
            break;
        }
        windows.push_back(window);
        window = wrec->next_window;
    }
    begin_batch();
    Bus b(*machine_);
    for (const u32 window : windows) {
        if (!window_open(window)) {
            continue;
        }
        // The Workbench paints inside its windows' borders only: what a
        // window held from its opening is cleared first.
        const WindowRecord* held = find_window_record(window);
        if (held != nullptr && (held->flags & ndk::WFLG_WBENCHWINDOW) != 0) {
            graphics_->set_pens(held->rp, 0, 0, ndk::JAM2);
            graphics_->rect_fill(held->rp, 0, 0, held->width - 1, held->height - 1);
        }
        refresh_window_frame_now(window);
        const WindowRecord* wrec = find_window_record(window);
        if (wrec == nullptr || wrec->screen != screen) {
            continue;
        }
        const u32 first = b.r32(window + ndk::wd_FirstGadget);
        if (b.ok() && first != 0) {
            draw_gadget_list(b, window, first, kMaxGadgets);
        }
    }
    if (workbench_redraw_ != nullptr) {
        workbench_redraw_(workbench_redraw_ctx_, screen);
    }
    if (screen_redraw_ != nullptr) {
        screen_redraw_(screen_redraw_ctx_, screen);
    }
    for (const u32 window : windows) {
        const WindowRecord* wrec = find_window_record(window);
        if (wrec == nullptr || wrec->screen != screen || wrec->closing ||
            (wrec->flags & ndk::WFLG_REFRESHBITS) != ndk::WFLG_SIMPLE_REFRESH) {
            continue;
        }
        post_intuimessage(window, ndk::IDCMP_REFRESHWINDOW, 0);
    }
    end_batch();
    LogLine().text("intuition: Workbench screen redrawn").send();
}

void Intuition::end_batch() {
    const u32 task = exec_ != nullptr ? exec_->this_task() : 0;
    const auto batch = std::find_if(batches_.begin(), batches_.end(),
                                    [task](const Batch& b) { return b.task == task; });
    if (batch == batches_.end() || --batch->depth != 0) {
        return;
    }
    batches_.erase(batch);
    if (display_ != nullptr && display_->palette_dirty) {
        ScreenRecord* front = find_screen_record(display_->front_screen);
        if (front != nullptr &&
            (chrome::style_for_depth(front->depth) == chrome::Style::Modern ||
             (front->pending.x0 <= front->pending.x1 &&
              front->pending.y0 <= front->pending.y1))) {
            display_->palette_dirty = false;
            front->pending = Rect{0, 0, static_cast<i32>(front->width) - 1,
                                  static_cast<i32>(front->height) - 1};
        }
    }
    for (ScreenRecord& srec : screen_records_) {
        if (srec.pending.x0 <= srec.pending.x1 && srec.pending.y0 <= srec.pending.y1) {
            const Rect r = srec.pending;
            srec.pending = Rect{0, 0, -1, -1};
            compose(srec.addr, r);
        }
    }
    flush_palette();
}

void Intuition::compose(u32 screen, Rect r) {
    const raster::AccelGuard accel;
    if (screen == 0 || machine_ == nullptr) {
        return;
    }
    ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr || srec->width == 0 || srec->height == 0) {
        return;
    }
    const i32 sw = static_cast<i32>(srec->width);
    const i32 sh = static_cast<i32>(srec->height);
    if (r.x0 < 0) {
        r.x0 = 0;
    }
    if (r.y0 < 0) {
        r.y0 = 0;
    }
    if (r.x1 >= sw) {
        r.x1 = sw - 1;
    }
    if (r.y1 >= sh) {
        r.y1 = sh - 1;
    }
    if (r.x1 < r.x0 || r.y1 < r.y0) {
        return;
    }
    if (batching()) {
        srec->pending = unite_rect(srec->pending, r);
        return;
    }
    // A task that holds the screen's bitmap locked keeps it as it is; what
    // changed is composed once it lets go.
    if (graphics_->bitmap_held_elsewhere(srec->shown)) {
        srec->held = unite_rect(srec->held, r);
        arm_release_wake();
        return;
    }
    r = unite_rect(r, srec->held);
    srec->held = Rect{0, 0, -1, -1};
    // A palette that moved is seen once, at every depth: shade tables or
    // not, the screen takes the display's count before the change runs.
    if (display_ != nullptr && srec->palette_gen != display_->palette_gen) {
        srec->palette_gen = display_->palette_gen;
        ask_change(Change{Change::Kind::PaletteMoved, screen});
        if (chrome::style_for_depth(srec->depth) == chrome::Style::Modern) {
            rebuild_shade_tables(*srec);
        }
    }
    Bus b(*machine_);
    raster::Bitmap dst{};
    raster::Bitmap backdrop{};
    if (!raster::load_bitmap(b, srec->shown, dst) ||
        !raster::load_bitmap(b, srec->backdrop_bitmap, backdrop)) {
        return;
    }
    // A bitmap a buffer swap installed holds what the program drew: that
    // is the backdrop now, and the copy of what compose left is stale.
    if (srec->retake) {
        srec->retake = false;
        raster::copy_rect(b, dst, 0, 0, backdrop, 0, 0, sw, sh);
        srec->composed.clear();
    }
    // The front screen's planes are built up in place, erased first: the
    // display must not show them until the rectangle is whole and reported.
    const HeldPlanes held(display_ != nullptr && display_->front_screen == screen
                              ? display_->plane_hold
                              : PlaneHold{nullptr, nullptr});
    adopt_screen_writes(b, *srec, dst, r);
    raster::copy_rect(b, backdrop, r.x0, r.y0, dst, r.x0, r.y0, r.x1 - r.x0 + 1, r.y1 - r.y0 + 1);

    std::vector<const WindowRecord*> order;
    order.reserve(window_records_.size());
    u32 win = srec->first_window;
    while (win != 0 && order.size() <= window_records_.size()) {
        const WindowRecord* wrec = find_window_record(win);
        if (wrec == nullptr) {
            break;
        }
        order.push_back(wrec);
        win = wrec->next_window;
    }
    for (auto from_back = order.rbegin(); from_back != order.rend(); ++from_back) {
        const WindowRecord* wrec = *from_back;
        if (has_shadow(srec->depth, wrec->flags) && wrec->width > 0 && wrec->height > 0) {
            const i32 wleft = wrec->left;
            const i32 wtop = wrec->top;
            const i32 wright = wleft + wrec->width - 1;
            const i32 wbottom = wtop + wrec->height - 1;
            struct ShadowBand {
                Rect rect;
                const u8* table;
                u32 percent;
            };
            const ShadowBand bands[4] = {
                {Rect{wright + 1, wtop + 4, wright + 2, wbottom}, srec->strong_shade, 70},
                {Rect{wright + 3, wtop + 4, wright + 4, wbottom + 2}, srec->light_shade, 85},
                {Rect{wleft + 4, wbottom + 1, wright + 2, wbottom + 2}, srec->strong_shade, 70},
                {Rect{wleft + 4, wbottom + 3, wright + 4, wbottom + 4}, srec->light_shade, 85},
            };
            for (const ShadowBand& band : bands) {
                const Rect clipped = intersect_rect(band.rect, r);
                if (clipped.x0 <= clipped.x1 && clipped.y0 <= clipped.y1) {
                    raster::shade_rect(b, dst, clipped, band.table, band.percent);
                }
            }
        }
        const i32 wx0 = r.x0 > wrec->left ? r.x0 : wrec->left;
        const i32 wy0 = r.y0 > wrec->top ? r.y0 : wrec->top;
        const i32 wx1 =
            r.x1 < wrec->left + wrec->width - 1 ? r.x1 : wrec->left + wrec->width - 1;
        const i32 wy1 =
            r.y1 < wrec->top + wrec->height - 1 ? r.y1 : wrec->top + wrec->height - 1;
        if (wx0 <= wx1 && wy0 <= wy1) {
            raster::Bitmap wbm{};
            if (raster::load_bitmap(b, wrec->bitmap, wbm)) {
                if (has_rounded_corners(srec->depth, wrec->flags, wrec->width)) {
                    const chrome::Skin skin = chrome::skin_for_depth(srec->depth);
                    raster::copy_rect_skip(b, wbm, wx0 - wrec->left, wy0 - wrec->top, dst, wx0,
                                           wy0, wx1 - wx0 + 1, wy1 - wy0 + 1, wrec->width,
                                           chrome::corner_insets(skin),
                                           chrome::corner_inset_rows(skin));
                } else {
                    raster::copy_rect(b, wbm, wx0 - wrec->left, wy0 - wrec->top, dst, wx0, wy0,
                                      wx1 - wx0 + 1, wy1 - wy0 + 1);
                }
            }
        }
    }
    if (b.ok() && drag_box_.screen == screen) {
        draw_drag_box(b, dst, *srec, r);
    }
    if (b.ok() && icon_drag_.screen == screen) {
        raster::RastPortView view{};
        view.bitmap = dst;
        view.clip = raster::Clip{r.x0, r.y0, r.x1, r.y1};
        view.ok = true;
        for (usize i = 0; i < icon_drag_.icons.size() && b.ok(); ++i) {
            if (!empty_rect(intersect_rect(icon_drag_.rects[i], r))) {
                const DragIcon& icon = icon_drag_.icons[i];
                draw_image_view(b, view, icon.image, icon.x, icon.y, Complement::None, false);
            }
        }
    }
    if (b.ok() && menu_.active && menu_.screen == screen) {
        draw_menu_overlay(b, dst, r);
    }
    // The display and the kept copy read the pixels the accelerator drew.
    raster::cpu_access(dst);
    if (b.ok()) {
        keep_composed(b, *srec, dst, r);
    }
    if (b.ok() && display_ != nullptr && display_shows(*display_, screen) &&
        display_->sink.refresh != nullptr) {
        display_->sink.refresh(display_->sink.ctx, *machine_, screen, r);
    }
}

namespace {

// Whether the planar bitmap has planes compose can compare, and fits a
// copy whose size a u32 holds.
bool comparable_planes(const raster::Bitmap& bm) {
    if (bm.deep || bm.depth == 0 || bm.depth > 8 || bm.bytes_per_row == 0 || bm.rows == 0) {
        return false;
    }
    if (static_cast<u64>(bm.bytes_per_row) * bm.rows * bm.depth > 0xFFFFFFFFull) {
        return false;
    }
    for (u32 p = 0; p < bm.depth; ++p) {
        if (bm.planes[p] == 0 || bm.planes[p] == 0xFFFFFFFFu) {
            return false;
        }
    }
    return true;
}

u32 plane_bytes(const raster::Bitmap& bm) {
    return bm.bytes_per_row * bm.rows;
}

// Whether the copy kept is of this bitmap as it is now: the same planes,
// rows, row length and depth.
bool kept_matches(const raster::Bitmap& bm, const u32* planes, u32 bytes_per_row, u32 rows,
                  u32 depth) {
    if (bm.bytes_per_row != bytes_per_row || bm.rows != rows || bm.depth != depth) {
        return false;
    }
    for (u32 p = 0; p < 8; ++p) {
        if ((p < bm.depth ? bm.planes[p] : 0) != planes[p]) {
            return false;
        }
    }
    return true;
}

// r inside the bitmap's pixels; empty when none of it is.
Rect clip_to_planes(const Rect& r, const raster::Bitmap& bm) {
    Rect c = r;
    const i64 right = static_cast<i64>(bm.bytes_per_row) * 8 - 1;
    const i64 bottom = static_cast<i64>(bm.rows) - 1;
    if (c.x0 < 0) {
        c.x0 = 0;
    }
    if (c.y0 < 0) {
        c.y0 = 0;
    }
    if (c.x1 > right) {
        c.x1 = static_cast<i32>(right);
    }
    if (c.y1 > bottom) {
        c.y1 = static_cast<i32>(bottom);
    }
    return c;
}

u8 load_byte(const u8* at) {
    return __atomic_load_n(at, __ATOMIC_RELAXED);
}

// The bits of byte column col of a row that lie in x0 to x1.
u8 column_mask(u32 col, i32 x0, i32 x1) {
    u8 mask = 0xFF;
    if (static_cast<i32>(col * 8) < x0) {
        mask &= static_cast<u8>(0xFFu >> (x0 - static_cast<i32>(col * 8)));
    }
    if (static_cast<i32>(col * 8 + 7) > x1) {
        mask &= static_cast<u8>(0xFFu << (static_cast<i32>(col * 8 + 7) - x1));
    }
    return mask;
}

}

void Intuition::keep_composed(Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                              const Rect& r) {
    if (dst.deep) {
        keep_composed_pixels(b, srec, dst, r);
        return;
    }
    if (!comparable_planes(dst)) {
        srec.composed.clear();
        return;
    }
    const u32 bytes = plane_bytes(dst);
    const bool fresh =
        srec.composed_deep || srec.composed.size() != bytes * dst.depth ||
        !kept_matches(dst, srec.composed_planes, srec.composed_bytes_per_row,
                      srec.composed_rows, srec.composed_depth);
    Rect keep = clip_to_planes(r, dst);
    if (fresh) {
        // A new bitmap, or one changed, is taken whole, as it is now.
        if (!srec.composed.resize(bytes * dst.depth, 0)) {
            srec.composed.clear();
            return;
        }
        for (u32 p = 0; p < 8; ++p) {
            srec.composed_planes[p] = p < dst.depth ? dst.planes[p] : 0;
        }
        srec.composed_bytes_per_row = dst.bytes_per_row;
        srec.composed_rows = dst.rows;
        srec.composed_depth = dst.depth;
        srec.composed_deep = false;
        keep = Rect{0, 0, static_cast<i32>(dst.bytes_per_row * 8) - 1,
                    static_cast<i32>(dst.rows) - 1};
    }
    if (keep.x1 < keep.x0 || keep.y1 < keep.y0) {
        return;
    }
    const u32 col0 = static_cast<u32>(keep.x0) / 8;
    const u32 col1 = static_cast<u32>(keep.x1) / 8;
    for (u32 p = 0; p < dst.depth; ++p) {
        for (i32 y = keep.y0; y <= keep.y1; ++y) {
            const u32 row = static_cast<u32>(y) * dst.bytes_per_row;
            const u8* src = b.bytes_at(dst.planes[p] + row + col0, col1 - col0 + 1);
            if (src == nullptr) {
                return;
            }
            u8* kept = &srec.composed[p * bytes + row];
            for (u32 col = col0; col <= col1; ++col) {
                const u8 mask = column_mask(col, keep.x0, keep.x1);
                kept[col] = static_cast<u8>((kept[col] & ~mask) | (load_byte(src + col - col0) & mask));
            }
        }
    }
}

void Intuition::adopt_screen_writes(Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                                    const Rect& area) {
    if (dst.deep) {
        adopt_pixel_writes(b, srec, dst, area);
        return;
    }
    if (srec.composed_deep || !comparable_planes(dst) ||
        srec.composed.size() != plane_bytes(dst) * dst.depth ||
        !kept_matches(dst, srec.composed_planes, srec.composed_bytes_per_row, srec.composed_rows,
                      srec.composed_depth)) {
        return;
    }
    const Rect r = clip_to_planes(area, dst);
    if (r.x1 < r.x0 || r.y1 < r.y0) {
        return;
    }
    struct Owner {
        Rect box;
        raster::Bitmap bitmap;
    };
    std::vector<Owner> owners;
    bool listed = false;
    const u32 bytes = plane_bytes(dst);
    const u32 col0 = static_cast<u32>(r.x0) / 8;
    const u32 col1 = static_cast<u32>(r.x1) / 8;
    raster::Bitmap backdrop{};
    for (i32 y = r.y0; y <= r.y1; ++y) {
        const u32 row = static_cast<u32>(y) * dst.bytes_per_row;
        for (u32 col = col0; col <= col1; ++col) {
            u8 changed = 0;
            for (u32 p = 0; p < dst.depth; ++p) {
                const u8* at = b.bytes_at(dst.planes[p] + row + col, 1);
                if (at == nullptr) {
                    return;
                }
                changed |= static_cast<u8>(load_byte(at) ^ srec.composed[p * bytes + row + col]);
            }
            changed &= column_mask(col, r.x0, r.x1);
            if (changed == 0) {
                continue;
            }
            if (!listed) {
                // The windows from the front back, each with its bitmap.
                listed = true;
                if (!raster::load_bitmap(b, srec.backdrop_bitmap, backdrop)) {
                    return;
                }
                u32 win = srec.first_window;
                while (win != 0 && owners.size() <= window_records_.size()) {
                    const WindowRecord* wrec = find_window_record(win);
                    if (wrec == nullptr) {
                        break;
                    }
                    Owner owner{Rect{wrec->left, wrec->top, wrec->left + wrec->width - 1,
                                     wrec->top + wrec->height - 1},
                                raster::Bitmap{}};
                    if (raster::load_bitmap(b, wrec->bitmap, owner.bitmap)) {
                        owners.push_back(owner);
                    }
                    win = wrec->next_window;
                }
            }
            for (u32 bit = 0; bit < 8; ++bit) {
                if ((changed & (0x80u >> bit)) == 0) {
                    continue;
                }
                const i32 x = static_cast<i32>(col * 8 + bit);
                u32 written = 0;
                u32 before = 0;
                for (u32 p = 0; p < dst.depth; ++p) {
                    const u8 mask = static_cast<u8>(0x80u >> bit);
                    if ((load_byte(b.bytes_at(dst.planes[p] + row + col, 1)) & mask) != 0) {
                        written |= 1u << p;
                    }
                    if ((srec.composed[p * bytes + row + col] & mask) != 0) {
                        before |= 1u << p;
                    }
                }
                const raster::Bitmap* target = &backdrop;
                i32 tx = x;
                i32 ty = y;
                for (const Owner& owner : owners) {
                    if (x >= owner.box.x0 && x <= owner.box.x1 && y >= owner.box.y0 &&
                        y <= owner.box.y1) {
                        target = &owner.bitmap;
                        tx = x - owner.box.x0;
                        ty = y - owner.box.y0;
                        break;
                    }
                }
                // What the owner drew there since wins over the write.
                if (raster::read_pixel(b, *target, tx, ty) == before) {
                    raster::write_pixel(b, *target, tx, ty, written);
                }
            }
            // Each write is taken once.
            for (u32 p = 0; p < dst.depth; ++p) {
                u8& kept = srec.composed[p * bytes + row + col];
                const u8 now = load_byte(b.bytes_at(dst.planes[p] + row + col, 1));
                kept = static_cast<u8>((kept & ~changed) | (now & changed));
            }
        }
    }
}

namespace {

// Whether the chunky bitmap has rows compose can compare, in a copy whose
// size a u32 holds.
bool comparable_pixels(const raster::Bitmap& bm) {
    return bm.deep && bm.pixels != 0 && bm.width != 0 && bm.rows != 0 &&
           static_cast<u64>(bm.width) * bytes_per_pixel(bm.fmt) <= bm.bytes_per_row &&
           static_cast<u64>(bm.bytes_per_row) * bm.rows <= 0xFFFFFFFFull;
}

// r inside the chunky bitmap's pixels; empty when none of it is.
Rect clip_to_pixels(const Rect& r, const raster::Bitmap& bm) {
    return Rect{std::max(r.x0, 0), std::max(r.y0, 0),
                std::min(r.x1, static_cast<i32>(bm.width) - 1),
                std::min(r.y1, static_cast<i32>(bm.rows) - 1)};
}

// Stores at x, y of target the value written over before on the screen's
// bitmap, unless what is there is no longer before: then the owner drew
// there since, and that wins.
void adopt_pixel(Bus& b, const raster::Bitmap& target, i32 x, i32 y, const raster::Bitmap& dst,
                 u32 before, u32 written) {
    if (!target.deep || x < 0 || y < 0 || static_cast<u32>(x) >= target.width ||
        static_cast<u32>(y) >= target.rows) {
        return;
    }
    const u32 ux = static_cast<u32>(x);
    const u32 uy = static_cast<u32>(y);
    const u32 there = raster::chunky::read_value(b, target, ux, uy);
    if (target.fmt == dst.fmt) {
        if (there == before) {
            raster::chunky::write_value(b, target, ux, uy, written);
        }
        return;
    }
    if (raster::chunky::value_rgb(target, there) == raster::chunky::value_rgb(dst, before)) {
        raster::chunky::write_value(
            b, target, ux, uy,
            raster::chunky::rgb_value(target, raster::chunky::value_rgb(dst, written)));
    }
}

}

bool Intuition::keeps_pixels_of(const ScreenRecord& srec, const raster::Bitmap& dst) {
    return srec.composed_deep && srec.composed_fmt == dst.fmt &&
           srec.composed_planes[0] == dst.pixels &&
           srec.composed_bytes_per_row == dst.bytes_per_row && srec.composed_rows == dst.rows &&
           srec.composed.size() == dst.bytes_per_row * dst.rows;
}

void Intuition::keep_composed_pixels(Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                                     const Rect& r) {
    if (!comparable_pixels(dst)) {
        srec.composed.clear();
        return;
    }
    Rect keep = clip_to_pixels(r, dst);
    if (!keeps_pixels_of(srec, dst)) {
        // A new bitmap, or one changed, is taken whole, as it is now.
        if (!srec.composed.resize(dst.bytes_per_row * dst.rows, 0)) {
            srec.composed.clear();
            return;
        }
        for (u32 p = 0; p < 8; ++p) {
            srec.composed_planes[p] = p == 0 ? dst.pixels : 0;
        }
        srec.composed_bytes_per_row = dst.bytes_per_row;
        srec.composed_rows = dst.rows;
        srec.composed_depth = dst.depth;
        srec.composed_deep = true;
        srec.composed_fmt = dst.fmt;
        keep = Rect{0, 0, static_cast<i32>(dst.width) - 1, static_cast<i32>(dst.rows) - 1};
    }
    if (keep.x1 < keep.x0 || keep.y1 < keep.y0) {
        return;
    }
    const u32 bpp = bytes_per_pixel(dst.fmt);
    const u32 count = static_cast<u32>(keep.x1 - keep.x0 + 1);
    const u32 x0 = static_cast<u32>(keep.x0);
    for (i32 y = keep.y0; y <= keep.y1; ++y) {
        const u32 uy = static_cast<u32>(y);
        const u8* src = raster::chunky::row(b, dst, x0, uy, count);
        if (src == nullptr) {
            srec.composed.clear();
            return;
        }
        __builtin_memcpy(&srec.composed[uy * dst.bytes_per_row + x0 * bpp], src, count * bpp);
    }
}

void Intuition::adopt_pixel_writes(Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                                   const Rect& area) {
    if (!comparable_pixels(dst) || !keeps_pixels_of(srec, dst)) {
        return;
    }
    const Rect r = clip_to_pixels(area, dst);
    if (r.x1 < r.x0 || r.y1 < r.y0) {
        return;
    }
    struct Owner {
        Rect box;
        raster::Bitmap bitmap;
    };
    std::vector<Owner> owners;
    bool listed = false;
    raster::Bitmap backdrop{};
    const u32 bpp = bytes_per_pixel(dst.fmt);
    const u32 count = static_cast<u32>(r.x1 - r.x0 + 1);
    const u32 x0 = static_cast<u32>(r.x0);
    for (i32 y = r.y0; y <= r.y1; ++y) {
        const u32 uy = static_cast<u32>(y);
        const u8* now = raster::chunky::row(b, dst, x0, uy, count);
        if (now == nullptr) {
            return;
        }
        u8* kept = &srec.composed[uy * dst.bytes_per_row + x0 * bpp];
        if (__builtin_memcmp(now, kept, count * bpp) == 0) {
            continue;
        }
        if (!listed) {
            // The windows from the front back, each with its bitmap.
            listed = true;
            if (!raster::load_bitmap(b, srec.backdrop_bitmap, backdrop)) {
                return;
            }
            u32 win = srec.first_window;
            while (win != 0 && owners.size() <= window_records_.size()) {
                const WindowRecord* wrec = find_window_record(win);
                if (wrec == nullptr) {
                    break;
                }
                Owner owner{Rect{wrec->left, wrec->top, wrec->left + wrec->width - 1,
                                 wrec->top + wrec->height - 1},
                            raster::Bitmap{}};
                if (raster::load_bitmap(b, wrec->bitmap, owner.bitmap)) {
                    owners.push_back(owner);
                }
                win = wrec->next_window;
            }
        }
        for (u32 i = 0; i < count; ++i) {
            const u8* at = now + i * bpp;
            u8* was = kept + i * bpp;
            const u32 written = load_pixel(dst.fmt, at);
            const u32 before = load_pixel(dst.fmt, was);
            if (written == before) {
                continue;
            }
            const i32 x = r.x0 + static_cast<i32>(i);
            const raster::Bitmap* target = &backdrop;
            i32 tx = x;
            i32 ty = y;
            for (const Owner& owner : owners) {
                if (x >= owner.box.x0 && x <= owner.box.x1 && y >= owner.box.y0 &&
                    y <= owner.box.y1) {
                    target = &owner.bitmap;
                    tx = x - owner.box.x0;
                    ty = y - owner.box.y0;
                    break;
                }
            }
            adopt_pixel(b, *target, tx, ty, dst, before, written);
            // Each write is taken once.
            store_pixel(dst.fmt, was, written);
        }
    }
}

void Intuition::adopt_screen_writes(u32 screen) {
    const ScreenRecord* srec = find_screen_record(screen);
    if (srec != nullptr) {
        adopt_screen_writes(screen, Rect{0, 0, static_cast<i32>(srec->width) - 1,
                                         static_cast<i32>(srec->height) - 1});
    }
}

void Intuition::adopt_screen_writes(u32 screen, const Rect& r) {
    ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr || machine_ == nullptr || srec->width == 0 || srec->height == 0) {
        return;
    }
    Bus b(*machine_);
    raster::Bitmap dst{};
    if (!raster::load_bitmap(b, srec->shown, dst)) {
        return;
    }
    adopt_screen_writes(b, *srec, dst, r);
}

void Intuition::rebuild_shade_tables(ScreenRecord& srec) {
    if (machine_ == nullptr || srec.depth == 0 || srec.depth > 8) {
        return;
    }
    const u32 count = 1u << srec.depth;
    for (u32 i = 0; i < 256; ++i) {
        srec.strong_shade[i] = static_cast<u8>(i);
        srec.light_shade[i] = static_cast<u8>(i);
    }
    Bus b(*machine_);
    const u32 map = b.r32(srec.addr + ndk::sc_ViewPort + ndk::vp_ColorMap);
    if (map == 0 || !b.ok()) {
        return;
    }
    const u8 cm_type = static_cast<u8>(b.r8(map + ndk::cm_Type));
    const u32 cm_count = b.r16(map + ndk::cm_Count);
    const u32 table = b.r32(map + ndk::cm_ColorTable);
    const u32 low_table =
        cm_type >= ndk::COLORMAP_TYPE_V39 ? b.r32(map + ndk::cm_LowColorBits) : 0;
    if (!b.ok() || table == 0) {
        return;
    }
    const u32 n = cm_count < count ? cm_count : count;
    u8 red[256]{};
    u8 green[256]{};
    u8 blue[256]{};
    u32 lum[256]{};
    for (u32 i = 0; i < n; ++i) {
        const u32 hi = b.r16(table + i * 2);
        if (low_table != 0) {
            const u32 lo = b.r16(low_table + i * 2);
            red[i] = static_cast<u8>((((hi >> 8) & 0xF) << 4) | ((lo >> 8) & 0xF));
            green[i] = static_cast<u8>((((hi >> 4) & 0xF) << 4) | ((lo >> 4) & 0xF));
            blue[i] = static_cast<u8>(((hi & 0xF) << 4) | (lo & 0xF));
        } else {
            red[i] = static_cast<u8>(((hi >> 8) & 0xF) * 0x11);
            green[i] = static_cast<u8>(((hi >> 4) & 0xF) * 0x11);
            blue[i] = static_cast<u8>((hi & 0xF) * 0x11);
        }
        lum[i] = 299u * red[i] + 587u * green[i] + 114u * blue[i];
    }
    if (!b.ok()) {
        return;
    }
    for (u32 p = 0; p < n; ++p) {
        const i32 str_r = (static_cast<i32>(red[p]) * 70 + 50) / 100;
        const i32 str_g = (static_cast<i32>(green[p]) * 70 + 50) / 100;
        const i32 str_b = (static_cast<i32>(blue[p]) * 70 + 50) / 100;
        const i32 lgt_r = (static_cast<i32>(red[p]) * 85 + 50) / 100;
        const i32 lgt_g = (static_cast<i32>(green[p]) * 85 + 50) / 100;
        const i32 lgt_b = (static_cast<i32>(blue[p]) * 85 + 50) / 100;
        u32 best_strong = p;
        u32 best_strong_dist = 0xFFFFFFFFu;
        u32 best_light = p;
        u32 best_light_dist = 0xFFFFFFFFu;
        for (u32 q = 0; q < n; ++q) {
            if (q == p || lum[q] >= lum[p]) {
                continue;
            }
            const i32 drs = static_cast<i32>(red[q]) - str_r;
            const i32 dgs = static_cast<i32>(green[q]) - str_g;
            const i32 dbs = static_cast<i32>(blue[q]) - str_b;
            const u32 dist_s = static_cast<u32>(drs * drs + dgs * dgs + dbs * dbs);
            if (dist_s < best_strong_dist) {
                best_strong_dist = dist_s;
                best_strong = q;
            }
            const i32 drl = static_cast<i32>(red[q]) - lgt_r;
            const i32 dgl = static_cast<i32>(green[q]) - lgt_g;
            const i32 dbl = static_cast<i32>(blue[q]) - lgt_b;
            const u32 dist_l = static_cast<u32>(drl * drl + dgl * dgl + dbl * dbl);
            if (dist_l < best_light_dist) {
                best_light_dist = dist_l;
                best_light = q;
            }
        }
        srec.strong_shade[p] = static_cast<u8>(best_strong);
        srec.light_shade[p] = static_cast<u8>(best_light);
    }
    if (display_ != nullptr) {
        srec.palette_gen = display_->palette_gen;
    }
}

bool Intuition::shade_tables(u32 screen, const u8*& strong, const u8*& light) {
    ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr || chrome::skin_for_depth(srec->depth) == chrome::Skin::Classic) {
        return false;
    }
    if (display_ != nullptr && srec->palette_gen != display_->palette_gen) {
        srec->palette_gen = display_->palette_gen;
        ask_change(Change{Change::Kind::PaletteMoved, screen});
        rebuild_shade_tables(*srec);
    }
    strong = srec->strong_shade;
    light = srec->light_shade;
    return true;
}

u32 Intuition::backdrop_rastport(u32 screen) const {
    const ScreenRecord* rec = find_screen_record(screen);
    return rec != nullptr ? rec->backdrop_rp : 0;
}

void Intuition::on_damage(void* ctx, Machine&, u32 bitmap, const Rect& rect) {
    if (ctx == nullptr || bitmap == 0 || rect.x1 < rect.x0 || rect.y1 < rect.y0) {
        return;
    }
    Intuition& self = *static_cast<Intuition*>(ctx);
    for (const WindowRecord& wrec : self.window_records_) {
        if (wrec.bitmap == bitmap) {
            const Rect screen_rect{rect.x0 + wrec.left, rect.y0 + wrec.top,
                                   rect.x1 + wrec.left, rect.y1 + wrec.top};
            self.compose(wrec.screen, screen_rect);
            return;
        }
    }
    for (const ScreenRecord& srec : self.screen_records_) {
        if (srec.backdrop_bitmap == bitmap) {
            self.compose(srec.addr, rect);
            return;
        }
        // A write into the screen's own bitmap goes to the window it shows
        // in at once, so that what the window draws later covers it.
        if (srec.shown == bitmap) {
            self.adopt_screen_writes(srec.addr, rect);
            return;
        }
    }
}

bool Intuition::has_screen(u32 screen) const {
    return std::find(screens_.begin(), screens_.end(), screen) != screens_.end();
}

u32 Intuition::colormap_of_bitmap(u32 bitmap) const {
    if (bitmap == 0) {
        return 0;
    }
    u32 screen = 0;
    for (const WindowRecord& rec : window_records_) {
        if (rec.bitmap == bitmap) {
            screen = rec.screen;
            break;
        }
    }
    for (const ScreenRecord& rec : screen_records_) {
        if (rec.addr == screen || rec.addr + ndk::sc_BitMap == bitmap ||
            rec.shown == bitmap || rec.backdrop_bitmap == bitmap) {
            return rec.colormap;
        }
    }
    return 0;
}

Intuition::ScreenRecord* Intuition::find_screen_record(u32 screen) {
    return screen_records_.find_if([&](const ScreenRecord& rec) { return rec.addr == screen; });
}

const Intuition::ScreenRecord* Intuition::find_screen_record(u32 screen) const {
    return screen_records_.find_if([&](const ScreenRecord& rec) { return rec.addr == screen; });
}

u32 Intuition::screen_mode_id(u32 screen) const {
    const ScreenRecord* rec = find_screen_record(screen);
    return rec != nullptr ? rec->mode_id : kInvalidModeId;
}

// A mode of the PAL or the NTSC monitor makes the machine one of that
// standard; the default monitor, the machine's own, and a monitor of no
// chip set leave it as it is.
void Intuition::show_front_mode(u32 mode_id) {
    set_front_mode(*display_, mode_id);
    // A screen larger than its mode is shown whole: the display does not
    // scroll over it, so what lay outside the mode could never be reached.
    if (front_ != 0) {
        Bus b(*machine_);
        const u16 width = b.r16(front_ + ndk::sc_Width);
        const u16 height = b.r16(front_ + ndk::sc_Height);
        display_->mode_width = std::max(display_->mode_width, width);
        display_->mode_height = std::max(display_->mode_height, height);
    }
    const u32 monitor = mode_id & display_modes::kMonitorIdMask;
    VideoStandard standard = VideoStandard::Ntsc;
    if (monitor == display_modes::kPalMonitorId) {
        standard = VideoStandard::Pal;
    } else if (monitor != display_modes::kNtscMonitorId) {
        return;
    }
    if (g_video_timing.select(standard)) {
        if (machine_ != nullptr && machine_->jit != nullptr) {
            machine_->jit->hardware_changed();
        }
        exec_->publish_video_standard();
        graphics_->publish_video_standard();
    }
}

void Intuition::write_links() {
    Bus b(*machine_);
    for (usize i = 0; i < screens_.size(); ++i) {
        b.w32(screens_[i] + kScNextScreen, i + 1 < screens_.size() ? screens_[i + 1] : 0);
    }
    sync_base();
}

// Writes the guest window list from the records, head first, and chains
// the windows' layers in the screen's Layer_Info in the same order, front
// to back: a GimmeZeroZero window's inner layer before its border layer.
void Intuition::write_window_links(u32 screen) {
    ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr) {
        return;
    }
    Bus b(*machine_);
    b.w32(screen + ndk::sc_FirstWindow, srec->first_window);
    u32 above = 0;
    const auto chain = [&](u32 layer) {
        b.w32(layer + ndk::ly_front, above);
        b.w32(layer + ndk::ly_back, 0);
        if (above == 0) {
            b.w32(screen + ndk::sc_LayerInfo + ndk::li_top_layer, layer);
        } else {
            b.w32(above + ndk::ly_back, layer);
        }
        above = layer;
    };
    b.w32(screen + ndk::sc_LayerInfo + ndk::li_top_layer, 0);
    u32 window = srec->first_window;
    for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
        WindowRecord* rec = find_window_record(window);
        if (rec == nullptr) {
            return;
        }
        b.w32(window + ndk::wd_NextWindow, rec->next_window);
        if (rec->inner_layer != 0) {
            chain(rec->inner_layer);
        }
        if (rec->layer != 0) {
            chain(rec->layer);
        }
        window = rec->next_window;
    }
}

void Intuition::refresh_screen(u32 screen) {
    if (screen == 0 || display_ == nullptr) {
        return;
    }
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    refresh_full(*display_, *machine_, screen, rec->width, rec->height);
}

bool Intuition::ScreenBuffers::size(u32 width_, u32 height, u32 depth, Surface surface_) {
    surface = surface_;
    width = width_;
    if (surface.deep) {
        u32 row = 0;
        u32 bytes = 0;
        if (!deep_size(width, height, surface.fmt, row, bytes)) {
            return false;
        }
        bytes_per_row = row;
        plane_bytes = bytes;
        color_bytes = 256 * 2;
        return true;
    }
    const u64 row_bytes = (static_cast<u64>(width) + 15) / 16 * 2;
    const u64 bytes = static_cast<u64>(depth) * row_bytes * height;
    if (bytes > 0xFFFFFFFF) {
        return false;
    }
    bytes_per_row = static_cast<u32>(row_bytes);
    plane_bytes = static_cast<u32>(bytes);
    color_bytes = (1u << depth) * 2;
    return true;
}

bool Intuition::ScreenBuffers::allocate(Exec& exec, Graphics& graphics) {
    constexpr u32 kType = ndk::MEMF_CHIP | ndk::MEMF_CLEAR;
    const u32 pixel_type = (surface.deep ? ndk::MEMF_FAST : ndk::MEMF_CHIP) | kDisplayMemory;
    const auto pixels = [&](u32 bytes) {
        if (surface.deep) {
            if (const u32 at = graphics.alloc_video_memory(bytes, gfx::VramHeap::Kind::Screen);
                at != 0) {
                return at;
            }
        }
        return exec.alloc_mem(bytes, pixel_type);
    };
    planes = pixels(plane_bytes);
    backdrop_planes = planes != 0 ? pixels(plane_bytes) : 0;
    colors = exec.alloc_mem(color_bytes, kType);
    low_colors = exec.alloc_mem(color_bytes, kType);
    if (planes != 0 && backdrop_planes != 0 && colors != 0 && low_colors != 0) {
        return true;
    }
    release(exec, graphics);
    return false;
}

void Intuition::ScreenBuffers::release(Exec& exec, Graphics& graphics) {
    free_display_pixels(exec, graphics, planes, plane_bytes);
    free_display_pixels(exec, graphics, backdrop_planes, plane_bytes);
    exec.free_mem(colors, color_bytes);
    exec.free_mem(low_colors, color_bytes);
    *this = ScreenBuffers{};
}

bool Intuition::plane_memory_kept(u32 addr, u32 bytes) const {
    // A free that starts in the block is one of its planes, unless it gives
    // the whole block back as the screen itself does.
    const auto inside = [&](u32 block, u32 block_bytes) {
        if (block == 0 || bytes == 0 || addr < block ||
            static_cast<u64>(addr) >= static_cast<u64>(block) + block_bytes) {
            return false;
        }
        return !(addr == block && bytes == block_bytes);
    };
    for (const ScreenRecord& rec : screen_records_) {
        if (inside(rec.planes, rec.planes_bytes) ||
            inside(rec.backdrop_planes, rec.backdrop_planes_bytes)) {
            return true;
        }
    }
    for (const WindowRecord& rec : window_records_) {
        if (inside(rec.planes, rec.planes_bytes)) {
            return true;
        }
    }
    return false;
}

bool Intuition::keeps_plane_memory(void* ctx, u32 addr, u32 bytes) {
    return static_cast<const Intuition*>(ctx)->plane_memory_kept(addr, bytes);
}

bool Intuition::ScreenBuffers::attach(Bus& b, Graphics& graphics, u32 bitmap,
                                      u32 backdrop_bitmap, u32 map, u32 height, u32 depth,
                                      const u32* palette) const {
    bool attached = true;
    if (surface.deep) {
        attached = graphics.attach_deep(bitmap, planes, plane_bytes, bytes_per_row, width,
                                        height, surface.fmt, palette, map) &&
                   graphics.attach_deep(backdrop_bitmap, backdrop_planes, plane_bytes,
                                        bytes_per_row, width, height, surface.fmt, palette, map);
        if (!attached) {
            graphics.detach_deep(bitmap);
            graphics.detach_deep(backdrop_bitmap);
        }
    } else {
        graphics.detach_deep(bitmap);
        graphics.detach_deep(backdrop_bitmap);
        init_planar_bitmap(b, bitmap, bytes_per_row, height, depth, planes);
        init_planar_bitmap(b, backdrop_bitmap, bytes_per_row, height, depth, backdrop_planes);
    }
    if (!attached) {
        return false;
    }
    b.w16(map + ndk::cm_Count, 1u << depth);
    b.w32(map + ndk::cm_ColorTable, colors);
    b.w32(map + ndk::cm_LowColorBits, low_colors);
    return true;
}

void Intuition::ScreenRecord::take(const ScreenBuffers& buffers) {
    planes = buffers.planes;
    planes_bytes = buffers.plane_bytes;
    backdrop_planes = buffers.backdrop_planes;
    backdrop_planes_bytes = buffers.plane_bytes;
    colors = buffers.colors;
    colors_bytes = buffers.color_bytes;
    low_colors = buffers.low_colors;
    low_colors_bytes = buffers.color_bytes;
}

template <typename Collect>
void Intuition::lock_for_patch(LockSet& locks, Collect collect) {
    if (machine_->jit->run_depth() == 0) {
        (void)take_locks(*exec_, locks, LockWait::Block, collect);
    }
}

Intuition::ViewSize Intuition::view_of(const ScreenRecord& rec) const {
    if (display_ != nullptr && (rec.addr == front_ || rec.surface.deep)) {
        return ViewSize{display_->mode_width, display_->mode_height};
    }
    const display_modes::Mode* mode = display_modes::find(rec.mode_id);
    const u32 width = mode != nullptr ? mode->width : 640;
    const u32 height = mode != nullptr ? mode->height : 400;
    return ViewSize{std::max(width, rec.width), std::max(height, rec.height)};
}

i32 Intuition::clamp_top(const ScreenRecord& rec, i32 top) const {
    const i32 keep = rec.quiet ? 1 : rec.metrics.bar_height() + 1;
    const i32 lowest = std::max(0, static_cast<i32>(view_of(rec).height) - keep);
    return std::clamp(top, 0, lowest);
}

void Intuition::place_screen(ScreenRecord& rec, i32 top) {
    rec.left = 0;
    rec.top = clamp_top(rec, top);
    Bus b(*machine_);
    const u32 vp = rec.addr + ndk::sc_ViewPort;
    b.w16(rec.addr + ndk::sc_LeftEdge, 0);
    b.w16(rec.addr + ndk::sc_TopEdge, static_cast<u32>(rec.top));
    b.w16(vp + ndk::vp_DxOffset, 0);
    b.w16(vp + ndk::vp_DyOffset, static_cast<u32>(rec.top));
}

// A screen of the other kind than the front one, planar or deep, is not
// shown, nor one wholly behind those in front of it.
void Intuition::publish_view() {
    if (display_ == nullptr) {
        return;
    }
    ShownScreen list[DisplayState::kMaxShownScreens]{};
    u32 count = 0;
    const ScreenRecord* front = front_ != 0 ? find_screen_record(front_) : nullptr;
    if (front != nullptr) {
        screen_stack::Stacked stacked[DisplayState::kMaxShownScreens]{};
        const u32 rows = std::max<u32>(display_->mode_height, 1);
        for (const u32 screen : screens_) {
            if (count == DisplayState::kMaxShownScreens) {
                break;
            }
            const ScreenRecord* rec = find_screen_record(screen);
            if (rec == nullptr || rec->surface.deep != front->surface.deep) {
                continue;
            }
            const ViewSize view = view_of(*rec);
            stacked[count] = screen_stack::Stacked{static_cast<u32>(rec->top),
                                                   std::max<u32>(view.height, 1)};
            if (screen != front_ && screen_stack::band_of(stacked, count, rows).empty()) {
                continue;
            }
            list[count] = ShownScreen{screen,
                                      rec->shown,
                                      static_cast<u16>(rec->top),
                                      static_cast<u16>(view.width),
                                      static_cast<u16>(view.height),
                                      rec->surface.deep,
                                      rec->surface.fmt};
            ++count;
        }
    }
    __atomic_fetch_add(&display_->shown_serial, 1, __ATOMIC_ACQ_REL);
    std::copy(std::begin(list), std::end(list), display_->shown);
    display_->shown_count = count;
    __atomic_fetch_add(&display_->shown_serial, 1, __ATOMIC_ACQ_REL);
}

u32 Intuition::open_screen(u32 new_screen, u32 tags) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::OpenScreenTagList)];
    if (exec_ != nullptr && exec_->patched(s)) {
        LockSet locks(*exec_);
        lock_for_patch(locks, [&](LockSet& set) { set.add(ibase_lock_); });
        const CallResult c = exec_->call_patched(
            s, kOpenScreenTagList, base_, args_of<kOpenScreenTagList>(new_screen, tags));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return open_screen_body(new_screen, tags);
}

// body of: OpenScreenTagList open_screen open_screen_tag_list
u32 Intuition::open_screen_body(u32 new_screen, u32 tags) {
    Bus b(*machine_);
    if (new_screen == 0 && tags == 0) {
        // No screen description: the run ends as a bus error. The address
        // is even and one past guest memory.
        b.r32((machine_->mem.size + 1) & ~1u);
        return 0;
    }
    OpenArgs a;
    read_new_screen(b, new_screen, a);
    read_tags(b, tags, a);
    if (!b.ok()) {
        return 0;
    }
    const bool workbench = wants_workbench_mode(a);
    const display_modes::Mode* mode = display_modes::find(requested_mode_id(a, workbench));
    auto reject = [&](u32 error) -> u32 {
        if (a.error_code != 0) {
            b.w32(a.error_code, error);
        }
        return 0;
    };
    if (mode == nullptr) {
        return reject(ndk::OSERR_UNKNOWNMODE);
    }
    if (wants_standard_size(a.width)) {
        a.width = standard_extent(b, a.dclip, mode->width, ndk::ra_MinX, ndk::ra_MaxX);
    }
    if (wants_standard_size(a.height)) {
        a.height = standard_extent(b, a.dclip, mode->height, ndk::ra_MinY, ndk::ra_MaxY);
    }
    if (a.depth == 0) {
        a.depth = workbench ? 8 : 1;
    }
    if (a.depth > mode->max_depth) {
        return reject(ndk::OSERR_TOODEEP);
    }
    // A listed HOMBRE mode opens in the format of the depth asked for.
    if (mode->any_depth) {
        mode = display_modes::find(display_modes::resolve(mode->id, a.depth));
        if (mode == nullptr) {
            return reject(ndk::OSERR_UNKNOWNMODE);
        }
    }
    if (!b.ok()) {
        return 0;
    }
    // A HOMBRE mode's screen is deep in the mode's format and has 256 pens,
    // whatever depth was asked for.
    const Surface surface{mode->deep, mode->pixfmt};
    if (surface.deep) {
        a.depth = 8;
    }
    if (a.width > 0xFFFF) {
        a.width = 0xFFFF;
    }
    if (a.height > 0xFFFF) {
        a.height = 0xFFFF;
    }

    if (!screen_records_.reserve()) {
        LogLine().text("intuition: screen limit reached").send();
        return 0;
    }

    ScreenBuffers buffers;
    if (!buffers.size(a.width, a.height, a.depth, surface)) {
        LogLine().text("intuition: screen too large").send();
        return 0;
    }

    u32 screen = 0;
    u32 backdrop_bitmap = 0;
    u32 backdrop_rp = 0;
    u32 map = 0;
    u32 title = 0;
    u32 title_bytes = 0;
    u32 font_attr = 0;
    u32 ras_info = 0;
    auto fail = [&](const char* problem = "intuition: no memory for a screen") -> u32 {
        if (font_attr != 0) {
            exec_->free_mem(font_attr, kScreenFontAttrBytes);
        }
        if (ras_info != 0) {
            exec_->free_mem(ras_info, ndk::RasInfo_SIZEOF);
        }
        if (title != 0) {
            exec_->free_mem(title, title_bytes);
        }
        if (map != 0) {
            exec_->free_mem(map, ndk::ColorMap_SIZEOF);
        }
        if (backdrop_rp != 0) {
            exec_->free_mem(backdrop_rp, ndk::RastPort_SIZEOF);
        }
        if (backdrop_bitmap != 0) {
            exec_->free_mem(backdrop_bitmap, ndk::BitMap_SIZEOF);
        }
        buffers.release(*exec_, *graphics_);
        if (screen != 0) {
            exec_->free_mem(screen, ndk::Screen_SIZEOF);
        }
        LogLine().text(problem).send();
        return 0;
    };

    screen = exec_->alloc_mem(ndk::Screen_SIZEOF, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
    if (screen == 0) {
        return fail();
    }
    exec_->watch_semaphore(screen + ndk::sc_LayerInfo + ndk::li_Lock);
    if (!buffers.allocate(*exec_, *graphics_)) {
        return fail();
    }
    backdrop_bitmap = exec_->alloc_mem(ndk::BitMap_SIZEOF, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
    if (backdrop_bitmap == 0) {
        return fail();
    }
    backdrop_rp = exec_->alloc_mem(ndk::RastPort_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (backdrop_rp == 0) {
        return fail();
    }
    map = exec_->alloc_mem(ndk::ColorMap_SIZEOF, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
    if (map == 0) {
        return fail();
    }
    if (a.title != 0) {
        title = copy_title(b, *exec_, a.title, title_bytes);
        if (title == 0) {
            return fail();
        }
    }
    font_attr = exec_->alloc_mem(kScreenFontAttrBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (font_attr == 0) {
        return fail();
    }
    ras_info = exec_->alloc_mem(ndk::RasInfo_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (ras_info == 0) {
        return fail();
    }

    const u32 bitmap = screen + ndk::sc_BitMap;
    const u32 rp = screen + ndk::sc_RastPort;
    const u32 vp = screen + ndk::sc_ViewPort;
    b.w8(screen + ndk::sc_WBorTop, chrome::kWBorTop);
    b.w8(screen + ndk::sc_WBorLeft, chrome::kBorderLeft);
    b.w8(screen + ndk::sc_WBorRight, chrome::kBorderRight);
    b.w8(screen + ndk::sc_WBorBottom, chrome::kBorderBottom);
    b.w8(screen + ndk::sc_DetailPen, a.detail);
    b.w8(screen + ndk::sc_BlockPen, a.block);
    b.w32(screen + ndk::sc_Title, title);
    b.w32(screen + ndk::sc_DefaultTitle, title);
    b.w32(screen + kScNextScreen, 0);

    write_screen_size(b, screen, a.width, a.height, *mode);
    const u32* palette = surface.deep ? graphics_->palette_for(map) : nullptr;
    if (!buffers.attach(b, *graphics_, bitmap, backdrop_bitmap, map, a.height, a.depth,
                        palette)) {
        graphics_->release_palette(map);
        return fail();
    }

    graphics_->init_rastport(rp);
    b.w32(rp + ndk::rp_BitMap, bitmap);
    graphics_->init_rastport(backdrop_rp);
    b.w32(backdrop_rp + ndk::rp_BitMap, backdrop_bitmap);

    b.w32(vp + ndk::vp_ColorMap, map);
    b.w32(ras_info + ndk::ri_BitMap, bitmap);
    b.w32(vp + ndk::vp_RasInfo, ras_info);
    b.w8(map + ndk::cm_Flags, 0);
    b.w8(map + ndk::cm_Type, ndk::COLORMAP_TYPE_V39);
    b.w32(map + ndk::cm_vp, vp);
    // The first screen is the one that becomes the default, so it takes the
    // palette IPrefs sent before it opened; other screens keep the default.
    const bool becomes_default = default_screen_ == 0;
    write_default_palette(b, a.depth, buffers.colors, buffers.low_colors,
                          becomes_default ? palette_prefs_set_ : nullptr, palette_prefs_);
    if (surface.deep) {
        graphics_->palettes_changed();
    }

    // The screen joins the list under IntuitionBase's lock.
    LockSet base(*exec_);
    base.add(ibase_lock_);
    if (!base.acquire() || !screen_records_.reserve()) {
        graphics_->detach_deep(bitmap);
        graphics_->detach_deep(backdrop_bitmap);
        graphics_->release_palette(map);
        return fail("intuition: the screen cannot open now");
    }
    screens_.insert(screens_.begin(), screen);
    front_ = screen;
    display_->front_screen = screen;
    show_front_mode(mode->id);
    display_->palette_dirty = false;
    write_links();
    ScreenRecord* rec = screen_records_.add();
    rec->addr = screen;
    rec->owner = exec_->this_task();
    rec->screen_bytes = ndk::Screen_SIZEOF;
    rec->take(buffers);
    rec->backdrop_bitmap = backdrop_bitmap;
    rec->backdrop_bitmap_bytes = ndk::BitMap_SIZEOF;
    rec->backdrop_rp = backdrop_rp;
    rec->backdrop_rp_bytes = ndk::RastPort_SIZEOF;
    rec->colormap = map;
    rec->colormap_bytes = ndk::ColorMap_SIZEOF;
    rec->title = title;
    rec->title_bytes = title_bytes;
    rec->font_attr = font_attr;
    rec->width = a.width;
    rec->height = a.height;
    rec->depth = a.depth;
    rec->mode_id = mode->id;
    rec->quiet = a.quiet;
    rec->draggable = a.draggable;
    rec->ras_info = ras_info;
    rec->shown = bitmap;
    rec->retake = false;
    rec->buffer_count = 0;
    rec->orphan = 0;
    rec->surface = surface;
    rec->palette = palette;
    record_chrome_pens(*rec);
    rec->chrome_owned = rec->depth >= 5;
    graphics_->set_vp_mode_id(vp, mode->id);
    rec->first_window = 0;
    rec->pending = Rect{0, 0, -1, -1};
    if (chrome::style_for_depth(a.depth) == chrome::Style::Modern) {
        rebuild_shade_tables(*rec);
    }
    // SA_SysFont 1 asks for the screen font of the preferences, which the
    // windows do not take into their RastPorts; SA_SysFont 0 and a screen
    // that names no font get the default font, any other its own.
    const bool preferred = a.sys_font_given && a.sys_font == 1;
    set_screen_font(*rec, preferred ? screen_font_attr() : a.sys_font_given ? 0 : a.font,
                    !preferred);
    place_screen(*rec, static_cast<i16>(a.top));
    publish_view();

    const i32 right = static_cast<i32>(a.width) - 1;
    const i32 bottom = static_cast<i32>(a.height) - 1;
    begin_batch();
    graphics_->set_pens(backdrop_rp, 0, 0, ndk::JAM2);
    graphics_->rect_fill(backdrop_rp, 0, 0, right, bottom);
    // A quiet screen shows no title bar: Intuition draws none on it.
    if (!a.quiet) {
        chrome::draw_screen_bar(*graphics_, b, backdrop_rp, a.width, title,
                                screen_pens(b, rec->draw_info, pen_prefs_for(rec->depth)),
                                rec->metrics, screen_depth_held(screen));
    }
    compose(screen, Rect{0, 0, right, bottom});
    end_batch();
    if (becomes_default && chrome::style_for_depth(a.depth) == chrome::Style::Modern) {
        update_chrome_palette(screen);
    }
    return screen;
}

bool Intuition::close_screen(u32 screen) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::CloseScreen)];
    if (exec_ != nullptr && exec_->patched(s)) {
        LockSet locks(*exec_);
        lock_for_patch(locks, [&](LockSet& set) { closing_locks(set, screen); });
        const CallResult c = exec_->call_patched(s, kCloseScreen, base_,
                                                 args_of<kCloseScreen>(screen));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return close_screen_body(screen);
}

// body of: CloseScreen close_screen
bool Intuition::close_screen_body(u32 screen) {
    if (!has_screen(screen) || has_windows(screen) || visitors(screen) != 0) {
        return false;
    }
    LockSet locks(*exec_);
    if (!take_locks(*exec_, locks, removing_ != 0 ? LockWait::WhenFree : LockWait::Block,
                    [&](LockSet& set) { closing_locks(set, screen); })) {
        return false;
    }
    // It may have changed while this task waited.
    const auto at = std::find(screens_.begin(), screens_.end(), screen);
    if (at == screens_.end() || has_windows(screen) || visitors(screen) != 0) {
        return false;
    }
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return false;
    }
    const bool was_front = at == screens_.begin();
    const bool was_shown = display_shows(*display_, screen);
    const u32 width = rec->width;
    const u32 height = rec->height;

    // What was dragged over the screen goes with it.
    if (icon_drag_.screen == screen) {
        icon_drag_ = IconDrag{};
    }
    if (drag_box_.screen == screen) {
        drag_box_ = DragBox{};
    }
    if (drag_screen_ == screen) {
        drag_ = Drag::None;
        drag_screen_ = 0;
    }
    if (pressed_gadget_screen_ == screen) {
        pressed_gadget_screen_ = 0;
        if (pressed_gadget_ == GadgetKind::ScreenDepth) {
            pressed_gadget_ = GadgetKind::None;
            bar_button_lit_ = false;
        }
    }
    if (input_screen_ == screen) {
        input_screen_ = 0;
    }
    screens_.erase(at);
    write_links();
    graphics_->detach_deep(screen + ndk::sc_BitMap);
    graphics_->detach_deep(rec->backdrop_bitmap);
    graphics_->release_palette(rec->colormap);
    if (rec->backdrop_rp != 0) {
        exec_->free_mem(rec->backdrop_rp, rec->backdrop_rp_bytes);
    }
    if (rec->backdrop_planes != 0) {
        free_display_pixels(*exec_, *graphics_, rec->backdrop_planes,
                            rec->backdrop_planes_bytes);
    }
    if (rec->backdrop_bitmap != 0) {
        exec_->free_mem(rec->backdrop_bitmap, rec->backdrop_bitmap_bytes);
    }
    if (rec->planes != 0) {
        free_display_pixels(*exec_, *graphics_, rec->planes, rec->planes_bytes);
    }
    if (rec->low_colors != 0) {
        exec_->free_mem(rec->low_colors, rec->low_colors_bytes);
    }
    if (rec->colors != 0) {
        exec_->free_mem(rec->colors, rec->colors_bytes);
    }
    if (rec->colormap != 0) {
        exec_->free_mem(rec->colormap, rec->colormap_bytes);
    }
    if (rec->title_bytes != 0) {
        exec_->free_mem(rec->title, rec->title_bytes);
    }
    graphics_->close_font(rec->font);
    if (rec->font_attr != 0) {
        exec_->free_mem(rec->font_attr, kScreenFontAttrBytes);
    }
    if (rec->draw_info != 0) {
        exec_->free_mem(rec->draw_info, kDrawInfoBytes);
    }
    if (rec->ras_info != 0) {
        exec_->free_mem(rec->ras_info, ndk::RasInfo_SIZEOF);
    }
    // Each buffer leaves the record before it is freed: freeing may run
    // patched guest code, which must not find it there.
    while (rec->buffer_count > 0) {
        const ScreenRecord::Buffer buffer = rec->buffers[--rec->buffer_count];
        graphics_->free_dbuf_info(buffer.dbi);
        exec_->free_mem(buffer.sb, ndk::ScreenBuffer_SIZEOF);
        if (buffer.owned) {
            graphics_->free_bitmap(buffer.bitmap);
        }
    }
    const u32 orphan = rec->orphan;
    rec->orphan = 0;
    if (orphan != 0) {
        graphics_->free_bitmap(orphan);
    }
    graphics_->clear_vp_mode_id(screen + ndk::sc_ViewPort);
    // Those waiting for the Layer_Info go on without it.
    exec_->unwatch_semaphore(screen + ndk::sc_LayerInfo + ndk::li_Lock);
    exec_->free_mem(screen, rec->screen_bytes);
    screen_records_.remove(rec);
    drop_changes(screen);
    if (default_screen_ == screen) {
        default_screen_ = 0;
    }

    if (was_front) {
        front_ = screens_.empty() ? 0 : screens_.front();
        display_->front_screen = front_;
        show_front_mode(screen_mode_id(front_));
        publish_view();
        display_->palette_dirty = false;
        sync_base();
        if (front_ != 0) {
            refresh_screen(front_);
        } else {
            refresh_full(*display_, *machine_, 0, width, height);
        }
    } else {
        publish_view();
        if (was_shown && front_ != 0) {
            refresh_screen(front_);
        }
    }
    return true;
}

void Intuition::move_screen(u32 screen, i32 dx, i32 dy) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::MoveScreen)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kMoveScreen, base_, args_of<kMoveScreen>(screen, dx, dy)).state !=
            CallState::Refused) {
        return;
    }
    move_screen_body(screen, dx, dy);
}

void Intuition::screen_to_front(u32 screen) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ScreenToFront)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kScreenToFront, base_, args_of<kScreenToFront>(screen)).state !=
            CallState::Refused) {
        return;
    }
    screen_to_front_body(screen);
}

// body of: ScreenToFront screen_to_front
void Intuition::screen_to_front_body(u32 screen) {
    ask_change(Change{Change::Kind::ScreenToFront, screen});
}

// body of: MoveScreen move_screen
// The rows to move by go with the change, which adds them to the top the
// screen has when it is made.
void Intuition::move_screen_body(u32 screen, i32, i32 dy) {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec != nullptr && rec->draggable) {
        ask_change(Change{Change::Kind::ScreenMoveBy, screen, 0, dy});
    }
}

void Intuition::screen_to_front_now(u32 screen) {
    const auto at = std::find(screens_.begin(), screens_.end(), screen);
    if (at == screens_.end()) {
        return;
    }
    std::rotate(screens_.begin(), at, at + 1);
    front_ = screen;
    display_->front_screen = screen;
    show_front_mode(screen_mode_id(screen));
    display_->palette_dirty = false;
    write_links();
    publish_view();
    refresh_screen(screen);
}

void Intuition::screen_to_back_now(u32 screen) {
    const auto at = std::find(screens_.begin(), screens_.end(), screen);
    if (at == screens_.end()) {
        return;
    }
    std::rotate(at, at + 1, screens_.end());
    front_ = screens_.front();
    display_->front_screen = front_;
    show_front_mode(screen_mode_id(front_));
    display_->palette_dirty = false;
    write_links();
    publish_view();
    refresh_screen(front_);
}

void Intuition::move_screen_now(u32 screen, i32 top, bool by) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    const i32 before = rec->top;
    const i64 wanted = by ? i64{before} + top : i64{top};
    place_screen(*rec, static_cast<i32>(std::clamp<i64>(wanted, -0x8000'0000LL, 0x7FFF'FFFF)));
    if (rec->top == before) {
        return;
    }
    publish_view();
    write_mouse_position();
    refresh_screen(front_);
}

Intuition::WindowRecord* Intuition::find_window_record(u32 window) {
    return window_records_.find_if([&](const WindowRecord& rec) { return rec.addr == window; });
}

const Intuition::WindowRecord* Intuition::find_window_record(u32 window) const {
    return window_records_.find_if([&](const WindowRecord& rec) { return rec.addr == window; });
}

bool Intuition::gadget_held_by(u32 task) const {
    if (machine_ == nullptr || task == 0) {
        return false;
    }
    const auto owned = [&](u32 window) {
        const WindowRecord* rec = window != 0 ? find_window_record(window) : nullptr;
        return rec != nullptr && rec->owner == task;
    };
    if (drag_ == Drag::Prop && drag_gadget_ != 0 && owned(drag_window_)) {
        const u32 gadget = native::guest_address(*machine_, drag_gadget_);
        u32 flags = 0;
        return machine_->mem.read16(gadget + ndk::gg_Flags, flags) &&
               (flags & ndk::GFLG_SELECTED) != 0;
    }
    return pressed_gadget_ != GadgetKind::None && owned(pressed_gadget_window_);
}

void Intuition::reply_message(void* ctx, u32 message) {
    static_cast<Intuition*>(ctx)->free_tracked_message(message);
}

bool Intuition::is_tracked_message(u32 message) const {
    if (machine_ == nullptr) {
        return false;
    }
    const u32 addr = native::guest_address(*machine_, message);
    if (addr == 0) {
        return false;
    }
    return std::any_of(messages_.begin(), messages_.end(),
                       [&](const TrackedMessage& tracked) { return tracked.message == addr; });
}

void Intuition::free_tracked_message(u32 message) {
    if (exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    const u32 addr = native::guest_address(*machine_, message);
    if (addr == 0) {
        return;
    }
    const auto tracked =
        std::find_if(messages_.begin(), messages_.end(),
                     [&](const TrackedMessage& entry) { return entry.message == addr; });
    if (tracked == messages_.end()) {
        return;
    }
    // It leaves the list before its attributes are freed: a patch on
    // FreeMem may run code that posts or frees other messages.
    const TrackedMessage entry = *tracked;
    messages_.erase(tracked);
    free_message_update(entry);
    Bus b(*machine_);
    const u32 idcmp_class = b.r32(addr + ndk::im_Class);
    const u32 window = b.r32(addr + ndk::im_IDCMPWindow);
    if (b.ok() && idcmp_class == ndk::IDCMP_NEWSIZE && window != 0) {
        WindowRecord* rec = find_window_record(window);
        if (rec != nullptr) {
            rec->newsize_pending = false;
            // A size reached while this NEWSIZE waited for its
            // reply is reported now that the window takes one again.
            if (drag_ == Drag::None || drag_window_ != window) {
                post_newsize(*rec);
            }
        }
    }
    exec_->free_mem(addr, ndk::IntuiMessage_SIZEOF);
}

void Intuition::free_message_update(const TrackedMessage& tracked) {
    if (tracked.update != 0) {
        exec_->free_mem(tracked.update, tracked.update_bytes);
    }
}

void Intuition::notify_idcmp_update(void* ctx, u32 window, const u32* tags, u32 count,
                                    u32 flags, u16 code) {
    (void)flags;
    static_cast<Intuition*>(ctx)->post_idcmp_update(window, tags, count, code);
}

// Puts a copy of the notification's attributes in guest memory as the
// IAddress of the window's IDCMP_IDCMPUPDATE, which frees it with the
// message; a message the window asks for but cannot get frees it at once.
// The message's Code is code.
void Intuition::post_idcmp_update(u32 window, const u32* tags, u32 count, u16 code) {
    if (exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    const u32 bytes = (count + 1) * ndk::ti_SIZEOF;
    const u32 list = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (list == 0) {
        return;
    }
    Bus b(*machine_);
    for (u32 i = 0; i < count; ++i) {
        b.w32(list + i * ndk::ti_SIZEOF, tags[i * 2]);
        b.w32(list + i * ndk::ti_SIZEOF + ndk::ti_Data, tags[i * 2 + 1]);
    }
    b.w32(list + count * ndk::ti_SIZEOF, ndk::TAG_DONE);
    if (!b.ok() || !post_intuimessage(window, ndk::IDCMP_IDCMPUPDATE, code, list, bytes)) {
        exec_->free_mem(list, bytes);
    }
}

void Intuition::flush_window_messages(u32 port) {
    if (port == 0 || exec_ == nullptr) {
        return;
    }
    for (u32 i = 0; i < kMaxMessages; ++i) {
        const u32 msg = exec_->get_message(port);
        if (msg == 0) {
            break;
        }
        free_tracked_message(msg);
    }
}

void Intuition::remove_window_messages(u32 port, u32 window) {
    if (port == 0 || window == 0 || exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 list = port + ndk::mp_MsgList;
    u32 node = b.r32(list + ndk::LH_HEAD);
    for (u32 step = 0; step < kMaxMessages * 32 && node != 0; ++step) {
        const u32 succ = b.r32(node + ndk::LN_SUCC);
        if (!b.ok() || succ == 0) {
            break;
        }
        if (is_tracked_message(node) && b.r32(node + ndk::im_IDCMPWindow) == window) {
            const u32 pred = b.r32(node + ndk::LN_PRED);
            if (!b.ok()) {
                break;
            }
            b.w32(pred + ndk::LN_SUCC, succ);
            b.w32(succ + ndk::LN_PRED, pred);
            if (!b.ok()) {
                break;
            }
            free_tracked_message(node);
        }
        node = succ;
    }
}

bool Intuition::post_intuimessage(u32 window, u32 idcmp_class, u16 code, u32 iaddress,
                                  u32 iaddress_bytes, u16 qualifier, bool unasked) {
    if (!window_open(window)) {
        return false;
    }
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || !display_shows(*display_, rec->screen) || rec->user_port == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 idcmp = b.r32(window + ndk::wd_IDCMPFlags);
    if (!b.ok() || ((idcmp & idcmp_class) == 0 && !unasked)) {
        return false;
    }
    if (messages_.size() >= kMaxMessages) {
        ++dropped_messages_;
        return false;
    }
    const u32 msg = exec_->alloc_mem(ndk::IntuiMessage_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (msg == 0) {
        return false;
    }
    // A patch on AllocMem may have closed the window.
    rec = find_window_record(window);
    if (rec == nullptr || rec->user_port == 0) {
        exec_->free_mem(msg, ndk::IntuiMessage_SIZEOF);
        return false;
    }
    const u64 us = clock_ != nullptr ? clock_() : 0;
    const u32 seconds = static_cast<u32>(us / 1000000);
    const u32 micros = static_cast<u32>(us % 1000000);
    const ScreenPoint at = pointer_on(rec->screen);
    const i16 rel_x = static_cast<i16>(at.x - rec->left);
    const i16 rel_y = static_cast<i16>(at.y - rec->top);
    b.w32(msg + ndk::mn_ReplyPort, reply_port_);
    b.w16(msg + ndk::mn_Length, ndk::IntuiMessage_SIZEOF);
    b.w32(msg + ndk::im_Class, idcmp_class);
    b.w16(msg + ndk::im_Code, code);
    b.w16(msg + ndk::im_Qualifier, qualifier);
    b.w32(msg + ndk::im_IAddress, iaddress);
    b.w16(msg + ndk::im_MouseX, static_cast<u16>(rel_x));
    b.w16(msg + ndk::im_MouseY, static_cast<u16>(rel_y));
    b.w32(msg + ndk::im_Seconds, seconds);
    b.w32(msg + ndk::im_Micros, micros);
    b.w32(msg + ndk::im_IDCMPWindow, window);
    b.w32(msg + ndk::im_SpecialLink, 0);
    if (!b.ok() || !exec_->post_message(rec->user_port, msg)) {
        exec_->free_mem(msg, ndk::IntuiMessage_SIZEOF);
        return false;
    }
    // A patch on PutMsg may have closed the window too.
    rec = find_window_record(window);
    messages_.push_back(TrackedMessage{msg, rec != nullptr ? rec->owner : 0,
                                       iaddress_bytes != 0 ? iaddress : 0, iaddress_bytes});
    return true;
}

void Intuition::post_mouse_button(u16 code) {
    post_intuimessage(active_window_, ndk::IDCMP_MOUSEBUTTONS, code, 0, 0, qualifier_);
}

void Intuition::redraw_window_bar(u32 window) {
    if (machine_ == nullptr || graphics_ == nullptr || !window_open(window)) {
        return;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::RefreshFrame, window});
        return;
    }
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    Bus b(*machine_);
    WindowView w = load_window(b, window);
    if (srec == nullptr || !w.ok || (w.flags & ndk::WFLG_BORDERLESS) != 0) {
        return;
    }
    w.rp = rec->rp;
    {
        const FrameClip frame(b, rec->rp, [&] { return window_open(window); });
        chrome::draw_window_bar(
            *graphics_, b, rec->rp,
            to_chrome(w, active_window_ == window, held_bar_button(window), window_metrics(window),
                      screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth))));
    }
    if (chrome::skin_for_depth(srec->depth) == chrome::Skin::Classic ||
        chrome::skin_for_depth(srec->depth) == chrome::Skin::OS4) {
        // These skins paint the whole frame in the pens of the window's
        // state, over the gadgets in the borders, which come back on top of
        // it.
        if (w.first_gadget != 0) {
            draw_gadget_list(b, window, w.first_gadget, kMaxGadgets, true);
        }
        rec = find_window_record(window);
        if (rec != nullptr && rec->width > 0 && rec->height > 0) {
            compose(rec->screen, Rect{rec->left, rec->top, rec->left + rec->width - 1,
                                      rec->top + rec->height - 1});
        }
        return;
    }
    const i32 bar_bottom = rec->metrics.bar_height();
    const i32 y1 = rec->height - 1 < bar_bottom ? rec->height - 1 : bar_bottom;
    if (rec->width > 0 && y1 >= 0) {
        compose(rec->screen,
                Rect{rec->left, rec->top, rec->left + rec->width - 1, rec->top + y1});
    }
}

void Intuition::redraw_screen_bar(u32 screen) {
    if (machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || rec->quiet) {
        return;
    }
    Bus b(*machine_);
    chrome::draw_screen_bar(*graphics_, b, rec->backdrop_rp, rec->width, rec->title,
                            screen_pens(b, rec->draw_info, pen_prefs_for(rec->depth)),
                            rec->metrics, screen_depth_held(screen));
    compose(screen, Rect{0, 0, static_cast<i32>(rec->width) - 1, rec->metrics.bar_height()});
}

bool Intuition::screen_depth_held(u32 screen) const {
    return bar_button_lit_ && pressed_gadget_ == GadgetKind::ScreenDepth &&
           pressed_gadget_screen_ == screen;
}

chrome::BarButton Intuition::held_bar_button(u32 window) const {
    if (!bar_button_lit_ || window == 0 || window != pressed_gadget_window_) {
        return chrome::BarButton::None;
    }
    if (pressed_gadget_ == GadgetKind::Close) {
        return chrome::BarButton::Close;
    }
    if (pressed_gadget_ == GadgetKind::Zoom) {
        return chrome::BarButton::Zoom;
    }
    return pressed_gadget_ == GadgetKind::Depth ? chrome::BarButton::Depth
                                                : chrome::BarButton::None;
}

void Intuition::light_bar_button(bool lit) {
    if (lit == bar_button_lit_) {
        return;
    }
    bar_button_lit_ = lit;
    if (pressed_gadget_ == GadgetKind::ScreenDepth) {
        redraw_screen_bar(pressed_gadget_screen_);
    } else {
        redraw_window_bar(pressed_gadget_window_);
    }
}

// Makes the window the active one, 0 for none. WFLG_WINDOWACTIVE moves to
// its wd_Flags from those of the window active before.
void Intuition::set_active_window(u32 window) {
    const u32 prev = active_window_;
    active_window_ = window;
    if (machine_ == nullptr) {
        return;
    }
    // The keys go to the window made active: a gadget of another that had
    // them ends.
    if (prev != window && custom_.gadget != 0 && custom_.window != window) {
        abort_custom_gadget();
    }
    if (prev != window && string_.gadget != 0 && string_.window != window) {
        end_string(false, 0);
    }
    Bus b(*machine_);
    if (prev != 0 && prev != window && window_open(prev)) {
        b.w32(prev + ndk::wd_Flags, b.r32(prev + ndk::wd_Flags) & ~ndk::WFLG_WINDOWACTIVE);
    }
    if (window != 0) {
        b.w32(window + ndk::wd_Flags, b.r32(window + ndk::wd_Flags) | ndk::WFLG_WINDOWACTIVE);
    }
    sync_base();
    if (prev != window) {
        show_pointer();
    }
}

// Text on a window's title bar in the pen a 3.1 bar is filled with, FILLPEN
// while the window is active and BACKGROUNDPEN while it is not, as a
// program prints into the bar, has the bar drawn again behind it: a 3.1
// bar is that one pen, and the modern bar drawn here is not.
bool Intuition::bar_behind_text(void* ctx, u32 rp, u32 bg, const Rect& box, Rect& keep) {
    Intuition& in = *static_cast<Intuition*>(ctx);
    if (in.machine_ == nullptr || rp == 0) {
        return false;
    }
    Bus b(*in.machine_);
    const u32 layer = b.r32(rp + ndk::rp_Layer);
    if (layer == 0 || !b.ok()) {
        return false;
    }
    for (const WindowRecord& entry : in.window_records_) {
        if (entry.layer != layer) {
            continue;
        }
        const u32 window = entry.addr;
        const u32 screen = entry.screen;
        const u32 info = in.screen_draw_info(screen);
        if (info == 0) {
            return false;
        }
        // The patch run on GetScreenDrawInfo may have closed the window.
        const WindowRecord* rec = in.find_window_record(window);
        if (rec == nullptr || rec->layer != layer) {
            return false;
        }
        u16 pens[sysimage::kPenCount];
        sysimage::read_pens(b, info, pens);
        const bool active = window == in.active_window_;
        const u32 bar_pen = pens[active ? sysimage::FillPen : sysimage::BackgroundPen];
        const i32 width = static_cast<i16>(b.r16(window + ndk::wd_Width));
        const i32 bar_height = static_cast<i32>(b.r8(window + ndk::wd_BorderTop));
        if (!b.ok() || bg != bar_pen || width <= 0 || bar_height <= 0) {
            return false;
        }
        const Rect bar{0, 0, width - 1, bar_height - 1};
        const Rect part{box.x0 > bar.x0 ? box.x0 : bar.x0, box.y0 > bar.y0 ? box.y0 : bar.y0,
                        box.x1 < bar.x1 ? box.x1 : bar.x1, box.y1 < bar.y1 ? box.y1 : bar.y1};
        if (part.x0 > part.x1 || part.y0 > part.y1) {
            return false;
        }
        const ScreenRecord* srec = in.find_screen_record(screen);
        WindowView w = load_window(b, window);
        if (srec == nullptr || !w.ok || (w.flags & ndk::WFLG_BORDERLESS) != 0 ||
            chrome::skin_for_depth(srec->depth) == chrome::Skin::Classic) {
            return false;
        }
        w.rp = rec->rp;
        const i32 left = rec->left;
        const i32 top = rec->top;
        if (!chrome::draw_window_bar_part(
                *in.graphics_, b, rec->rp,
                to_chrome(w, active, in.held_bar_button(window), in.window_metrics(window),
                          screen_pens(b, srec->draw_info, in.pen_prefs_for(srec->depth))),
                part)) {
            return false;
        }
        in.compose(screen, Rect{left + part.x0, top + part.y0, left + part.x1, top + part.y1});
        keep = bar;
        return true;
    }
    return false;
}

// A sprite is two control words, then a row each of a word of the low
// plane and one of the high plane, leftmost pixel in the top bit; the
// offsets place its top left corner from the hot spot.
void Intuition::set_window_pointer(u32 window, u32 sprite, i32 height, i32 width,
                                   i32 x_offset, i32 y_offset) {
    if (machine_ == nullptr || !window_open(window)) {
        return;
    }
    if (sprite == 0 || height <= 0 || width <= 0) {
        clear_window_pointer(window);
        return;
    }
    Bus b(*machine_);
    const u32 rows = static_cast<u32>(height) < kMaxPointerHeight ? static_cast<u32>(height)
                                                                  : kMaxPointerHeight;
    const u32 columns = width < 16 ? static_cast<u32>(width) : 16;
    PointerShape shape{};
    shape.width = static_cast<u16>(columns);
    shape.height = static_cast<u16>(rows);
    shape.hot_x = static_cast<i16>(-x_offset);
    shape.hot_y = static_cast<i16>(-y_offset);
    for (u32 y = 0; y < rows; ++y) {
        const u32 low = b.r16(sprite + 4 + y * 4);
        const u32 high = b.r16(sprite + 6 + y * 4);
        for (u32 x = 0; x < columns; ++x) {
            const u32 bit = 15 - x;
            shape.pixels[y][x] =
                static_cast<u8>(((low >> bit) & 1u) | (((high >> bit) & 1u) << 1));
        }
    }
    if (!b.ok()) {
        return;
    }
    b.w32(window + ndk::wd_Pointer, sprite);
    b.w8(window + ndk::wd_PtrHeight, static_cast<u32>(height) & 0xFF);
    b.w8(window + ndk::wd_PtrWidth, static_cast<u32>(width) & 0xFF);
    b.w8(window + ndk::wd_XOffset, static_cast<u32>(x_offset) & 0xFF);
    b.w8(window + ndk::wd_YOffset, static_cast<u32>(y_offset) & 0xFF);
    bool found = false;
    for (WindowPointer& own : window_pointers_) {
        if (own.window == window) {
            own.shape = shape;
            found = true;
        }
    }
    if (!found) {
        window_pointers_.push_back(WindowPointer{window, shape});
    }
    if (window == active_window_) {
        show_pointer();
    }
}

void Intuition::clear_window_pointer(u32 window) {
    if (machine_ == nullptr || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    b.w32(window + ndk::wd_Pointer, 0);
    b.w8(window + ndk::wd_PtrHeight, 0);
    b.w8(window + ndk::wd_PtrWidth, 0);
    b.w8(window + ndk::wd_XOffset, 0);
    b.w8(window + ndk::wd_YOffset, 0);
    const usize before = window_pointers_.size();
    std::erase_if(window_pointers_, [&](const WindowPointer& own) { return own.window == window; });
    if (window_pointers_.size() != before && window == active_window_) {
        show_pointer();
    }
}

void Intuition::show_pointer() {
    if (display_ == nullptr) {
        return;
    }
    const PointerShape* shown = pointer_bitmaps_[0] != 0 ? &pointer_shapes_[0] : nullptr;
    for (const WindowPointer& own : window_pointers_) {
        if (active_window_ != 0 && own.window == active_window_) {
            shown_window_pointer_ = own.shape;
            for (u32 colour = 1; colour < 4; ++colour) {
                shown_window_pointer_.rgb[colour] = pointer_shapes_[0].rgb[colour];
            }
            shown = &shown_window_pointer_;
        }
    }
    const bool was_own = display_->pointer == &shown_window_pointer_;
    if (shown == display_->pointer && !was_own) {
        return;
    }
    display_->pointer = shown;
    redraw_pointer();
}

u32 Intuition::new_activation() {
    std::erase_if(changes_, [](const Change& c) { return c.kind == Change::Kind::Activate; });
    return ++activations_;
}

void Intuition::activate_window(u32 window) {
    // The newest activation replaces any still to come. A click in the
    // active window needs no lock.
    const u32 activation = new_activation();
    if (window != active_window_) {
        Change change{Change::Kind::Activate, window};
        change.activation = activation;
        ask_change(change);
    }
}

void Intuition::activate_window_now(u32 window) {
    if (window == active_window_ || (window != 0 && !window_open(window))) {
        return;
    }
    const u32 prev = active_window_;
    set_active_window(window);
    begin_batch();
    if (prev != 0) {
        post_intuimessage(prev, ndk::IDCMP_INACTIVEWINDOW, 0);
        redraw_window_bar(prev);
    }
    if (window != 0) {
        post_intuimessage(window, ndk::IDCMP_ACTIVEWINDOW, 0);
        redraw_window_bar(window);
    }
    end_batch();
}

u32 Intuition::window_at(i32 x, i32 y) const {
    const u32 screen = input_screen_ != 0 ? input_screen_ : front_;
    if (screen == 0) {
        return 0;
    }
    const ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr) {
        return 0;
    }
    u32 window = srec->first_window;
    for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
        const WindowRecord* rec = find_window_record(window);
        if (rec == nullptr) {
            return 0;
        }
        if (!rec->closing && x >= rec->left && x < rec->left + rec->width && y >= rec->top &&
            y < rec->top + rec->height) {
            return window;
        }
        window = rec->next_window;
    }
    return 0;
}

// The left border a window needs for the gadgets of its list that sit in
// that border: past their right edge and two pixels of frame. A gadget
// whose left edge counts from the window's right edge takes no room there.
u32 left_border_for_gadgets(Bus& b, u32 first) {
    u32 border = 0;
    for (u32 step = 0; step < Intuition::kMaxGadgets && first != 0; ++step) {
        const u32 next = b.r32(first + ndk::gg_NextGadget);
        const u32 activation = b.r16(first + ndk::gg_Activation);
        const u32 flags = b.r16(first + ndk::gg_Flags);
        const i32 left = static_cast<i16>(b.r16(first + ndk::gg_LeftEdge));
        const i32 width = static_cast<i16>(b.r16(first + ndk::gg_Width));
        const i32 edge = left + width + 2;
        if ((activation & ndk::GACT_LEFTBORDER) != 0 && (flags & ndk::GFLG_RELRIGHT) == 0 &&
            width > 0 && edge > 0 && static_cast<u32>(edge) > border) {
            border = static_cast<u32>(edge);
        }
        first = next;
    }
    return border;
}

u32 Intuition::open_window(u32 new_window, u32 tags, bool copy_title) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::OpenWindowTagList)];
    if (exec_ != nullptr && exec_->patched(s)) {
        Bus b(*machine_);
        WindowArgs a;
        read_new_window(b, new_window, a);
        read_window_tags(b, tags, a);
        LockSet locks(*exec_);
        lock_for_patch(locks, [&](LockSet& set) {
            opening_locks(set, asked_screen(a, front_), a.flags);
        });
        const CallResult c = exec_->call_patched(
            s, kOpenWindowTagList, base_, args_of<kOpenWindowTagList>(new_window, tags));
        if (c.state != CallState::Refused) {
            if (copy_title && c.d0 != 0) {
                keep_title_copy(c.d0, 0);
            }
            return c.d0;
        }
    }
    return open_window_body(new_window, tags, copy_title);
}

// body of: OpenWindowTagList open_window open_window_tag_list
u32 Intuition::open_window_body(u32 new_window, u32 tags, bool copy_title) {
    Bus b(*machine_);
    if (new_window == 0 && tags == 0) {
        b.r32((machine_->mem.size + 1) & ~1u);
        return 0;
    }
    WindowArgs a;
    read_new_window(b, new_window, a);
    read_window_tags(b, tags, a);
    if (!b.ok()) {
        return 0;
    }
    // Only WA_Zoom gives a window its zoom gadget, whatever the flags say.
    a.flags = a.has_zoom ? a.flags | ndk::WFLG_HASZOOM : a.flags & ~ndk::WFLG_HASZOOM;
    // WA_SuperBitMap makes a super bitmap window; without a BitMap there is
    // none, and the window keeps what is hidden as a smart one does.
    if (a.super_tag) {
        a.flags = (a.flags & ~ndk::WFLG_REFRESHBITS) | ndk::WFLG_SUPER_BITMAP;
    }
    if ((a.flags & ndk::WFLG_REFRESHBITS) != ndk::WFLG_SUPER_BITMAP || a.super_bitmap == 0) {
        a.super_bitmap = 0;
        if ((a.flags & ndk::WFLG_REFRESHBITS) == ndk::WFLG_SUPER_BITMAP) {
            a.flags &= ~ndk::WFLG_REFRESHBITS;
        }
    }

    const u32 screen = asked_screen(a, front_);
    if (!has_screen(screen)) {
        LogLine().text("intuition: window without a screen").send();
        return 0;
    }
    const i32 screen_w = static_cast<i32>(b.r16(screen + ndk::sc_Width));
    const i32 screen_h = static_cast<i32>(b.r16(screen + ndk::sc_Height));
    // A deep screen's windows are deep as well, with its 256 pens.
    const ScreenRecord* deep_screen = find_screen_record(screen);
    const Surface surface = deep_screen != nullptr ? deep_screen->surface : Surface{};
    const u32 depth = surface.deep ? 8 : b.r8(screen + ndk::sc_BitMap + ndk::bm_Depth);
    if (!b.ok() || screen_w <= 0 || screen_h <= 0 || depth == 0 || depth > 8) {
        return 0;
    }

    ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr || !window_records_.reserve()) {
        LogLine().text("intuition: no memory for another window").send();
        return 0;
    }

    i32 left = a.left < 0 ? 0 : a.left;
    i32 top = a.top < 0 ? 0 : a.top;
    if (left >= screen_w) {
        left = screen_w - 1;
    }
    if (top >= screen_h) {
        top = screen_h - 1;
    }
    const bool borderless = (a.flags & ndk::WFLG_BORDERLESS) != 0;
    const bool has_size = !borderless && (a.flags & ndk::WFLG_SIZEGADGET) != 0;
    const bool size_bottom = has_size && (a.flags & ndk::WFLG_SIZEBBOTTOM) != 0;
    const bool size_right = has_size && (!size_bottom || (a.flags & ndk::WFLG_SIZEBRIGHT) != 0);
    u32 border_left = borderless ? 1 : chrome::kBorderLeft;
    if (!borderless) {
        // A gadget in the left border needs the room for its box and the
        // two pixels of frame past it.
        const u32 needed = left_border_for_gadgets(b, a.gadgets);
        if (needed > border_left) {
            border_left = needed > 0xFF ? 0xFF : needed;
        }
    }
    const u32 border_top = borderless ? 1 : static_cast<u32>(srec->metrics.border_top());
    const u32 border_right =
        borderless ? 1 : (size_right ? chrome::kSizeBorderRight : chrome::kBorderRight);
    const u32 border_bottom =
        borderless ? 1 : (size_bottom ? chrome::kSizeBorderBottom : chrome::kBorderBottom);
    // WA_InnerWidth and WA_InnerHeight size the window by what lies inside
    // its borders.
    if (a.inner_width != 0) {
        a.width = a.inner_width + border_left + border_right;
    }
    if (a.inner_height != 0) {
        a.height = a.inner_height + border_top + border_bottom;
    }
    // A window asked for over the screen's title bar opens below it, as
    // far down as its height still fits; a backdrop stays where it asked,
    // and so does any window of a quiet screen, which shows no bar.
    const i32 bar = static_cast<i32>(b.r8(screen + ndk::sc_BarHeight));
    const ScreenRecord* host = find_screen_record(screen);
    const bool quiet = host != nullptr && host->quiet;
    if ((a.flags & ndk::WFLG_BACKDROP) == 0 && !quiet && top < bar) {
        const i32 fits = a.height == 0 ? bar : screen_h - static_cast<i32>(a.height);
        const i32 lowest = fits < bar ? fits : bar;
        top = lowest > top ? lowest : top;
    }
    const u32 room_x = static_cast<u32>(screen_w - left);
    const u32 room_y = static_cast<u32>(screen_h - top);
    const i32 width =
        a.width == 0 || a.width > room_x ? static_cast<i32>(room_x) : static_cast<i32>(a.width);
    const i32 height =
        a.height == 0 || a.height > room_y ? static_cast<i32>(room_y) : static_cast<i32>(a.height);

    const i32 floor_w = 40;
    const i32 floor_h = static_cast<i32>(border_top) + 10;
    i32 min_w = a.min_width == 0 ? width
                : a.min_width > static_cast<u32>(screen_w) ? screen_w
                : static_cast<i32>(a.min_width);
    i32 min_h = a.min_height == 0 ? height
                : a.min_height > static_cast<u32>(screen_h) ? screen_h
                : static_cast<i32>(a.min_height);
    i32 lim_w = a.max_width == 0 ? width
                : a.max_width >= 0xFFFF || a.max_width > static_cast<u32>(screen_w)
                    ? screen_w
                    : static_cast<i32>(a.max_width);
    i32 lim_h = a.max_height == 0 ? height
                : a.max_height >= 0xFFFF || a.max_height > static_cast<u32>(screen_h)
                    ? screen_h
                    : static_cast<i32>(a.max_height);
    if (min_w < floor_w) {
        min_w = floor_w;
    }
    if (min_w > screen_w) {
        min_w = screen_w;
    }
    if (lim_w < floor_w) {
        lim_w = floor_w;
    }
    if (lim_w > screen_w) {
        lim_w = screen_w;
    }
    if (min_h < floor_h) {
        min_h = floor_h;
    }
    if (min_h > screen_h) {
        min_h = screen_h;
    }
    if (lim_h < floor_h) {
        lim_h = floor_h;
    }
    if (lim_h > screen_h) {
        lim_h = screen_h;
    }
    if (min_w > width) {
        min_w = width;
    }
    if (lim_w < width) {
        lim_w = width;
    }
    if (min_h > height) {
        min_h = height;
    }
    if (lim_h < height) {
        lim_h = height;
    }
    const i32 max_w = lim_w;
    const i32 max_h = lim_h;

    u64 bytes_per_row = (static_cast<u64>(max_w) + 15) / 16 * 2;
    u64 total_planes_bytes = static_cast<u64>(depth) * bytes_per_row * static_cast<u64>(max_h);
    if (surface.deep) {
        u32 row = 0;
        u32 bytes = 0;
        total_planes_bytes = deep_size(static_cast<u32>(max_w), static_cast<u32>(max_h),
                                       surface.fmt, row, bytes)
                                 ? bytes
                                 : 0;
        bytes_per_row = row;
    }
    if (total_planes_bytes == 0 || total_planes_bytes > 0xFFFFFFFF) {
        LogLine().text("intuition: no memory for a window").send();
        return 0;
    }
    const u32 bpr = static_cast<u32>(bytes_per_row);
    const u32 planes_bytes = static_cast<u32>(total_planes_bytes);

    u32 window = 0;
    u32 rp = 0;
    u32 layer = 0;
    u32 inner_rp = 0;
    u32 inner_layer = 0;
    u32 bitmap = 0;
    u32 planes = 0;
    u32 title = 0;
    u32 title_bytes = 0;
    u32 user_port = 0;
    bool user_port_owned = false;
    const bool gzz = (a.flags & ndk::WFLG_GIMMEZEROZERO) != 0;
    auto fail = [&](const char* problem = "intuition: no memory for a window") -> u32 {
        if (user_port_owned && user_port != 0) {
            exec_->delete_port(user_port);
        }
        if (title_bytes != 0) {
            exec_->free_mem(title, title_bytes);
        }
        if (planes != 0) {
            exec_->free_mem(planes, planes_bytes);
        }
        if (bitmap != 0) {
            graphics_->detach_deep(bitmap);
            exec_->free_mem(bitmap, ndk::BitMap_SIZEOF);
        }
        if (inner_layer != 0) {
            exec_->free_mem(inner_layer, ndk::Layer_SIZEOF);
        }
        if (inner_rp != 0) {
            exec_->free_mem(inner_rp, ndk::RastPort_SIZEOF);
        }
        if (layer != 0) {
            exec_->free_mem(layer, ndk::Layer_SIZEOF);
        }
        if (rp != 0) {
            exec_->free_mem(rp, ndk::RastPort_SIZEOF);
        }
        if (window != 0) {
            exec_->free_mem(window, ndk::Window_SIZEOF);
        }
        LogLine().text(problem).send();
        return 0;
    };

    window = exec_->alloc_mem(ndk::Window_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (window == 0) {
        return fail();
    }
    rp = exec_->alloc_mem(ndk::RastPort_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (rp == 0) {
        return fail();
    }
    layer = exec_->alloc_mem(ndk::Layer_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (layer == 0) {
        return fail();
    }
    exec_->watch_semaphore(layer + ndk::ly_Lock);
    // A GimmeZeroZero window draws through a layer of its own inside the
    // borders, which keep the outer one.
    if (gzz) {
        inner_rp = exec_->alloc_mem(ndk::RastPort_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (inner_rp == 0) {
            return fail();
        }
        inner_layer = exec_->alloc_mem(ndk::Layer_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (inner_layer == 0) {
            return fail();
        }
        exec_->watch_semaphore(inner_layer + ndk::ly_Lock);
    }
    bitmap = exec_->alloc_mem(ndk::BitMap_SIZEOF, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
    if (bitmap == 0) {
        return fail();
    }
    planes = exec_->alloc_mem(planes_bytes, (surface.deep ? ndk::MEMF_FAST : ndk::MEMF_CHIP) |
                                            kDisplayMemory);
    if (planes == 0) {
        return fail();
    }
    if (a.title != 0 && copy_title) {
        title = hombre::copy_title(b, *exec_, a.title, title_bytes);
        if (title == 0) {
            return fail();
        }
    } else {
        title = a.title;
    }
    if (a.idcmp != 0) {
        user_port = b.r32(window + ndk::wd_UserPort);
        if (user_port == 0) {
            user_port = exec_->create_port();
            if (user_port == 0) {
                return fail("intuition: no free signal for a window's port");
            }
            user_port_owned = true;
        }
    }

    // A patch on AllocMem may have closed the screen.
    srec = find_screen_record(screen);
    if (srec == nullptr) {
        return fail();
    }

    if (surface.deep) {
        if (!graphics_->attach_deep(bitmap, planes, planes_bytes, bpr, static_cast<u32>(max_w),
                                    static_cast<u32>(max_h), surface.fmt, srec->palette,
                                    srec->colormap)) {
            return fail();
        }
        graphics_->deep(bitmap)->layer = layer;
    } else {
        init_planar_bitmap(b, bitmap, bpr, static_cast<u32>(max_h), depth, planes);
    }

    b.w16(window + ndk::wd_LeftEdge, static_cast<u32>(left));
    b.w16(window + ndk::wd_TopEdge, static_cast<u32>(top));
    b.w16(window + ndk::wd_Width, static_cast<u32>(width));
    b.w16(window + ndk::wd_Height, static_cast<u32>(height));
    b.w16(window + ndk::wd_MinWidth, static_cast<u32>(min_w));
    b.w16(window + ndk::wd_MinHeight, static_cast<u32>(min_h));
    b.w16(window + ndk::wd_MaxWidth, static_cast<u32>(lim_w));
    b.w16(window + ndk::wd_MaxHeight, static_cast<u32>(lim_h));
    b.w32(window + ndk::wd_Flags, a.flags);
    b.w32(window + ndk::wd_Title, title);
    b.w32(window + ndk::wd_WScreen, screen);
    b.w32(window + ndk::wd_RPort, gzz ? inner_rp : rp);
    b.w8(window + ndk::wd_BorderLeft, border_left);
    b.w8(window + ndk::wd_BorderTop, border_top);
    b.w8(window + ndk::wd_BorderRight, border_right);
    b.w8(window + ndk::wd_BorderBottom, border_bottom);
    b.w32(window + ndk::wd_BorderRPort, gzz ? rp : 0);
    b.w32(window + ndk::wd_IDCMPFlags, a.idcmp);
    b.w32(window + ndk::wd_UserPort, user_port);
    b.w8(window + ndk::wd_DetailPen, a.detail);
    b.w8(window + ndk::wd_BlockPen, a.block);
    b.w32(window + ndk::wd_WLayer, gzz ? inner_layer : layer);
    b.w32(window + ndk::wd_IFont, srec->font);
    b.w32(window + ndk::wd_FirstGadget, a.gadgets);
    b.w32(window + ndk::wd_NextWindow, 0);

    graphics_->init_rastport(rp);
    b.w32(rp + ndk::rp_BitMap, bitmap);
    b.w32(rp + ndk::rp_Layer, layer);
    b.w8(rp + ndk::rp_FgPen, 1);
    b.w8(rp + ndk::rp_BgPen, 0);
    b.w8(rp + ndk::rp_DrawMode, ndk::JAM2);
    b.w16(rp + ndk::rp_cp_x, 0);
    b.w16(rp + ndk::rp_cp_y, 6);
    if (srec->windows_inherit_font) {
        graphics_->set_font(rp, srec->font);
    }
    if (gzz) {
        graphics_->init_rastport(inner_rp);
        b.w32(inner_rp + ndk::rp_BitMap, bitmap);
        b.w32(inner_rp + ndk::rp_Layer, inner_layer);
        b.w8(inner_rp + ndk::rp_FgPen, 1);
        b.w8(inner_rp + ndk::rp_BgPen, 0);
        b.w8(inner_rp + ndk::rp_DrawMode, ndk::JAM2);
        b.w16(inner_rp + ndk::rp_cp_x, 0);
        b.w16(inner_rp + ndk::rp_cp_y, 6);
        if (srec->windows_inherit_font) {
            graphics_->set_font(inner_rp, srec->font);
        }
    }
    // The window joins the screen under its locks and those of its own layers.
    LockSet locks(*exec_);
    const bool locked = take_locks(*exec_, locks, LockWait::Block, [&](LockSet& set) {
        opening_locks(set, screen, a.flags);
        set.add(layer + ndk::ly_Lock);
        set.add(inner_layer != 0 ? inner_layer + ndk::ly_Lock : 0);
    });
    // A patch on InitRastPort or SetFont, or a task that ran while this one
    // waited, may have closed the screen.
    srec = find_screen_record(screen);
    if (!locked || srec == nullptr || !window_records_.reserve()) {
        return fail("intuition: the window cannot open now");
    }

    // The layer a program draws through keeps the super bitmap; any other
    // is over the window's own bitmap, which holds all of it.
    const u32 super = a.super_bitmap;
    const u32 refresh = super != 0 ? ndk::LAYERSUPER | ndk::LAYERSMART
                        : (a.flags & ndk::WFLG_REFRESHBITS) == ndk::WFLG_SIMPLE_REFRESH
                            ? ndk::LAYERSIMPLE
                            : ndk::LAYERSMART;
    const u32 backdrop = (a.flags & ndk::WFLG_BACKDROP) != 0 ? ndk::LAYERBACKDROP : 0;
    b.w32(layer + ndk::ly_rp, rp);
    b.w32(layer + ndk::ly_SuperBitMap, super != 0 && !gzz ? super : bitmap);
    b.w32(layer + ndk::ly_Window, window);
    b.w16(layer + ndk::ly_Flags, (gzz ? ndk::LAYERSMART : refresh) | backdrop);
    if (gzz) {
        b.w32(inner_layer + ndk::ly_rp, inner_rp);
        b.w32(inner_layer + ndk::ly_SuperBitMap, super != 0 ? super : bitmap);
        b.w32(inner_layer + ndk::ly_Window, window);
        b.w16(inner_layer + ndk::ly_Flags, refresh | backdrop);
    }

    // What a program drew on the screen before stays with what lay there.
    adopt_screen_writes(screen);
    WindowRecord* rec = window_records_.add();
    rec->addr = window;
    // The Workbench's windows stay the Workbench's even when IPrefs' task
    // runs the hook that opens them.
    const u32 opener = exec_->this_task();
    rec->owner = workbench_hook_caller_ != 0 && opener == workbench_hook_caller_ &&
                         workbench_task_ != 0
                     ? workbench_task_
                     : opener;
    rec->window_bytes = ndk::Window_SIZEOF;
    rec->screen = screen;
    rec->next_window = 0;
    rec->left = left;
    rec->top = top;
    rec->width = width;
    rec->height = height;
    rec->flags = a.flags;
    rec->max_w = max_w;
    rec->max_h = max_h;
    rec->min_w = min_w;
    rec->min_h = min_h;
    rec->lim_w = lim_w;
    rec->lim_h = lim_h;
    rec->rp = rp;
    rec->rp_bytes = ndk::RastPort_SIZEOF;
    rec->layer = layer;
    rec->layer_bytes = ndk::Layer_SIZEOF;
    rec->inner_rp = inner_rp;
    rec->inner_layer = inner_layer;
    rec->bitmap = bitmap;
    rec->bitmap_bytes = ndk::BitMap_SIZEOF;
    rec->planes = planes;
    rec->planes_bytes = planes_bytes;
    rec->title = title;
    rec->title_bytes = title_bytes;
    rec->metrics = srec->metrics;
    graphics_->hold_font(rec->metrics.font);
    rec->user_port = user_port;
    rec->user_port_owned = user_port_owned;
    rec->size_hook = nullptr;
    rec->size_ctx = nullptr;
    rec->close_hook = nullptr;
    rec->close_ctx = nullptr;
    rec->newsize_pending = false;
    rec->newsize_w = width;
    rec->newsize_h = height;
    rec->zoom_box = a.zoom_box;
    place_layers(b, *rec);
    const u32 insert_after =
        (a.flags & ndk::WFLG_BACKDROP) != 0 ? last_normal_window(*srec) : 0;
    insert_window_after(*srec, *rec, insert_after);
    write_window_links(screen);
    write_mouse_position();
    windows_.push_back(window);

    begin_batch();
    if ((a.flags & ndk::WFLG_ACTIVATE) != 0) {
        (void)new_activation();
        const u32 prev = active_window_;
        set_active_window(window);
        if (prev != 0) {
            post_intuimessage(prev, ndk::IDCMP_INACTIVEWINDOW, 0);
            redraw_window_bar(prev);
        }
        post_intuimessage(window, ndk::IDCMP_ACTIVEWINDOW, 0);
    }
    // A super bitmap layer opens showing its BitMap; a GimmeZeroZero one
    // inside the borders drawn first, any other under them.
    if (super != 0 && !gzz) {
        graphics_->copy_super_bitmap(layer);
    }
    WindowView w = load_window(b, window);
    w.rp = rp;
    chrome::draw_window_chrome(
        *graphics_, b, rp,
        to_chrome(w, active_window_ == window, held_bar_button(window), window_metrics(window),
                  screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth))));
    if (super != 0 && gzz) {
        graphics_->copy_super_bitmap(inner_layer);
    }
    if (a.gadgets != 0) {
        layout_gadgets(b, window, a.gadgets, kMaxGadgets, true);
        draw_gadget_list(b, window, a.gadgets, kMaxGadgets);
    }
    // A gadget's method may have closed the window and its screen.
    const ScreenRecord* now = find_screen_record(screen);
    if (now != nullptr && window_open(window)) {
        compose(screen, window_damage_rect(now->depth, left, top, width, height, a.flags));
    }
    end_batch();
    char name[41];
    name[0] = '\0';
    const u32 title_at = b.r32(window + ndk::wd_Title);
    for (u32 i = 0; title_at != 0 && i + 1 < sizeof name; ++i) {
        const u32 c = b.r8(title_at + i);
        name[i] = c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '\0';
        name[i + 1] = '\0';
        if (c == 0 || !b.ok()) {
            name[i] = '\0';
            break;
        }
    }
    LogLine().text("intuition: window ").text(name).text(" opened").send();
    return window;
}

void Intuition::close_window(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::CloseWindow)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kCloseWindow, base_, args_of<kCloseWindow>(window)).state !=
            CallState::Refused) {
        return;
    }
    close_window_body(window);
}

// body of: CloseWindow close_window
void Intuition::close_window_body(u32 window) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        std::erase(windows_, window);
        return;
    }
    LockSet locks(*exec_);
    const bool locked = take_screen(locks, rec->screen,
                                    removing_ != 0 ? LockWait::WhenFree : LockWait::Block);
    // It may have closed while this task waited.
    if (!window_open(window)) {
        return;
    }
    detach_window(window);
    if (locked) {
        destroy_window(window);
    } else {
        ask_later(Change{Change::Kind::CloseWindow, window});
    }
}

// The window is closed to its program: nothing of the program's stays in
// use, and input passes it by. Its place on the screen stays until
// destroy_window.
void Intuition::detach_window(u32 window) {
    drop_requester(window);
    if (custom_.window == window) {
        drop_custom_gadget();
    }
    if (string_.window == window) {
        string_ = ActiveString{};
    }
    std::erase_if(blocks_, [&](const Block& block) { return block.window == window; });
    if (menu_.active && menu_.window == window) {
        leave_menu_mode();
    }
    std::erase_if(window_pointers_, [&](const WindowPointer& own) { return own.window == window; });
    if (active_window_ == window) {
        active_window_ = 0;
        show_pointer();
    }
    if (pressed_gadget_window_ == window) {
        pressed_gadget_window_ = 0;
        pressed_gadget_ = GadgetKind::None;
        bar_button_lit_ = false;
    }
    if (drag_window_ == window) {
        drag_window_ = 0;
        drag_gadget_ = 0;
        drag_ = Drag::None;
    }
    clear_window_gadget_hooks(window);
    Bus(*machine_).w32(window + ndk::wd_FirstGadget, 0);
    drop_requests(window);
    drop_changes(window);
    std::erase(windows_, window);
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    rec->closing = true;
    rec->size_hook = nullptr;
    rec->close_hook = nullptr;
    if (rec->user_port != 0) {
        if (rec->user_port_owned) {
            flush_window_messages(rec->user_port);
            exec_->delete_port(rec->user_port);
            Bus(*machine_).w32(window + ndk::wd_UserPort, 0);
        } else {
            remove_window_messages(rec->user_port, window);
        }
    }
}

// Takes a detached window off its screen and frees what it owns.
void Intuition::destroy_window(u32 window) {
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    std::erase_if(refreshes_, [window](const Refresh& r) { return r.window == window; });
    const u32 screen = rec->screen;
    const i32 left = rec->left;
    const i32 top = rec->top;
    const i32 width = rec->width;
    const i32 height = rec->height;
    const u32 flags = rec->flags;

    ScreenRecord* srec = find_screen_record(screen);
    if (srec != nullptr) {
        if (srec->first_window == window) {
            srec->first_window = rec->next_window;
        } else {
            u32 prev = srec->first_window;
            for (u32 step = 0; step <= window_records_.size() && prev != 0; ++step) {
                WindowRecord* prec = find_window_record(prev);
                if (prec == nullptr) {
                    break;
                }
                if (prec->next_window == window) {
                    prec->next_window = rec->next_window;
                    break;
                }
                prev = prec->next_window;
            }
        }
        write_window_links(screen);
    }
    // Those waiting for the window's layers go on without them.
    exec_->unwatch_semaphore(rec->layer + ndk::ly_Lock);
    if (rec->inner_layer != 0) {
        exec_->unwatch_semaphore(rec->inner_layer + ndk::ly_Lock);
    }
    if (rec->title_bytes != 0) {
        exec_->free_mem(rec->title, rec->title_bytes);
    }
    graphics_->close_font(rec->metrics.font);
    if (rec->planes != 0) {
        exec_->free_mem(rec->planes, rec->planes_bytes);
    }
    if (rec->bitmap != 0) {
        graphics_->detach_deep(rec->bitmap);
        exec_->free_mem(rec->bitmap, rec->bitmap_bytes);
    }
    if (rec->inner_layer != 0) {
        exec_->free_mem(rec->inner_layer, ndk::Layer_SIZEOF);
    }
    if (rec->inner_rp != 0) {
        exec_->free_mem(rec->inner_rp, ndk::RastPort_SIZEOF);
    }
    if (rec->layer != 0) {
        exec_->free_mem(rec->layer, rec->layer_bytes);
    }
    if (rec->rp != 0) {
        exec_->free_mem(rec->rp, rec->rp_bytes);
    }
    exec_->free_mem(window, rec->window_bytes);
    window_records_.remove(rec);

    // A patch run while the window was freed may have closed the screen.
    const ScreenRecord* now = find_screen_record(screen);
    if (now != nullptr) {
        compose(screen, window_damage_rect(now->depth, left, top, width, height, flags));
    }
}

Intuition::Requester* Intuition::find_requester(u32 window) {
    return requesters_.find_if([&](const Requester& req) { return req.window == window; });
}

const Intuition::Requester* Intuition::find_requester(u32 window) const {
    return requesters_.find_if([&](const Requester& req) { return req.window == window; });
}

void Intuition::drop_requester(u32 window) {
    requesters_.remove_if([&](const Requester& req) { return req.window == window; });
}

i32 Intuition::requester_line_height(u32 window) {
    Bus b(*machine_);
    u32 screen = window != 0 && window_open(window) ? b.r32(window + ndk::wd_WScreen) : 0;
    if (screen == 0) {
        screen = default_screen_ != 0 ? default_screen_ : front_;
    }
    const ScreenRecord* rec = screen != 0 ? find_screen_record(screen) : nullptr;
    return rec != nullptr ? rec->metrics.font_height : 8;
}

void Intuition::paint_requester_body(const Requester& req) {
    if (machine_ == nullptr || graphics_ == nullptr || !window_open(req.window)) {
        return;
    }
    Bus b(*machine_);
    const u32 rp = b.r32(req.window + ndk::wd_RPort);
    const u32 screen = b.r32(req.window + ndk::wd_WScreen);
    const ScreenRecord* srec = find_screen_record(screen);
    if (!b.ok() || rp == 0 || srec == nullptr) {
        return;
    }
    const i32 req_w = static_cast<i32>(b.r16(req.window + ndk::wd_Width));
    const i32 req_h = static_cast<i32>(b.r16(req.window + ndk::wd_Height));
    const u32 depth = b.r8(b.r32(rp + ndk::rp_BitMap) + ndk::bm_Depth);
    const chrome::DrawInfoPens drawinfo =
        screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth));
    const chrome::BoxPens pens = chrome::requester_pens(depth, drawinfo);
    const chrome::Metrics& style = srec->metrics;
    begin_batch();
    chrome::AmigaSurface state{*graphics_, rp};
    const chrome::Surface surface = chrome::amiga_surface(state, depth);
    const chrome::Skin skin = chrome::skin_for_depth(depth);
    const chrome::Look look{depth};
    const Rect paper{static_cast<i32>(chrome::kBorderLeft), style.border_top(),
                     req_w - static_cast<i32>(chrome::kBorderRight) - 1,
                     req_h - static_cast<i32>(chrome::kBorderBottom) - 1};
    if (paper.x1 >= paper.x0 && paper.y1 >= paper.y0) {
        const bool papered =
            skin == chrome::Skin::OS4 || skin == chrome::Skin::Elementary;
        surface.fill(surface.ctx, paper, papered ? look(chrome::kInactiveBar2) : 0);
    }
    if (req.text_box.x1 >= req.text_box.x0 && req.text_box.y1 >= req.text_box.y0) {
        chrome::paint_requester_field(surface, depth, drawinfo, req.text_box);
        for (u32 i = 0; i < req.run_count && i < kMaxRequesterLines; ++i) {
            const Requester::Run& run = req.runs[i];
            const i32 x = req.text_box.x0 + kRequesterTextPad + run.left;
            const i32 top = req.text_box.y0 + kRequesterTextPad + run.top;
            if (top + style.font_height - 1 > req.text_box.y1) {
                continue;
            }
            draw_requester_text(*graphics_, rp, x, top + style.font_baseline,
                                req.text + run.offset, run.length,
                                req.text_box.x1 - kRequesterTextPad - x + 1, pens.text,
                                style.font);
        }
    }
    for (u32 i = 0; i < req.button_count; ++i) {
        chrome::paint_requester_button(surface, depth, drawinfo, req.buttons[i], false);
        chrome::paint_label(surface, req.buttons[i],
                            reinterpret_cast<const u8*>(req.labels[i]), req.label_length[i],
                            pens.text, style);
    }
    end_batch();
}

u32 Intuition::build_requester(u32 window, u32 title, const RequesterText* text, u32 text_count,
                               const RequesterLabel* labels, u32 label_count, u32 idcmp,
                               i32 min_width, i32 min_height) {
    if (machine_ == nullptr || exec_ == nullptr || graphics_ == nullptr) {
        return 0;
    }
    if (!requesters_.reserve()) {
        LogLine().text("intuition: requester limit reached").send();
        return 0;
    }
    Bus b(*machine_);
    u32 screen = 0;
    if (window != 0 && window_open(window)) {
        screen = b.r32(window + ndk::wd_WScreen);
    }
    if (screen == 0) {
        screen = default_screen_ != 0 ? default_screen_ : front_;
    }
    if (!has_screen(screen)) {
        LogLine().text("intuition: requester without a screen").send();
        return 0;
    }
    const i32 screen_w = static_cast<i32>(b.r16(screen + ndk::sc_Width));
    const i32 screen_h = static_cast<i32>(b.r16(screen + ndk::sc_Height));
    if (!b.ok() || screen_w <= 0 || screen_h <= 0) {
        return 0;
    }

    Requester req;
    req.idcmp = idcmp;
    const u32 button_count =
        label_count < kMaxRequesterButtons ? label_count : kMaxRequesterButtons;
    for (u32 i = 0; i < button_count; ++i) {
        u32 length = labels[i].length;
        if (length >= kMaxRequesterLabel) {
            length = kMaxRequesterLabel - 1;
        }
        for (u32 j = 0; j < length; ++j) {
            req.labels[i][j] = labels[i].text[j];
        }
        req.labels[i][length] = '\0';
        req.label_length[i] = static_cast<u8>(length);
        ++req.button_count;
    }

    // The text and the labels are in the font of the screen's titles.
    const chrome::Metrics style = find_screen_record(screen)->metrics;
    const auto text_span = [&](const char* chars, u32 length) {
        return static_cast<i32>(
            graphics_->text_width(style.font, reinterpret_cast<const u8*>(chars), length));
    };
    i32 text_right = 0;
    i32 text_bottom = 0;
    for (u32 i = 0; i < text_count; ++i) {
        text_right = larger(text_right, text[i].left + text_span(text[i].text, text[i].length));
        text_bottom = larger(text_bottom, text[i].top + style.font_height);
    }
    i32 widest_label = 0;
    for (u32 i = 0; i < req.button_count; ++i) {
        widest_label = larger(widest_label, text_span(req.labels[i], req.label_length[i]));
    }

    const i32 button_h = style.font_height + kRequesterButtonLeading;
    const i32 button_w = widest_label + kRequesterButtonPad;
    const i32 button_row_w =
        req.button_count <= 1
            ? button_w
            : static_cast<i32>(req.button_count) * button_w +
                  static_cast<i32>(req.button_count - 1) * kRequesterButtonGap;
    const i32 text_box_w = text_right + 2 * kRequesterTextPad;
    const i32 text_box_h = text_bottom + 2 * kRequesterTextPad;
    const i32 content_w = larger(text_box_w, button_row_w);
    const i32 content_h = text_box_h + kRequesterGap + button_h;
    i32 width = content_w + 2 * kRequesterMargin + static_cast<i32>(chrome::kBorderLeft) +
                static_cast<i32>(chrome::kBorderRight);
    const i32 border_top = style.border_top();
    i32 height = content_h + 2 * kRequesterMargin + border_top +
                 static_cast<i32>(chrome::kBorderBottom);
    width = larger(width, min_width);
    height = larger(height, min_height);
    width = smaller(width, screen_w);
    height = smaller(height, screen_h);
    const i32 left = (screen_w - width) / 2;
    const i32 top = (screen_h - height) / 2;

    u32 requester_title = title;
    if (requester_title == 0 && window != 0 && window_open(window)) {
        requester_title = b.r32(window + ndk::wd_Title);
    }
    const bool literal_title = requester_title == 0;
    const u32 title_bytes = literal_title ? sizeof kSystemRequestTitle : 0;
    const u32 new_window_bytes = ndk::NewWindow_SIZEOF + title_bytes;
    const u32 new_window = exec_->alloc_mem(new_window_bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (new_window == 0) {
        LogLine().text("intuition: no memory for a requester").send();
        return 0;
    }
    if (literal_title) {
        requester_title = new_window + ndk::NewWindow_SIZEOF;
        for (u32 i = 0; i < sizeof kSystemRequestTitle; ++i) {
            b.w8(requester_title + i, static_cast<u8>(kSystemRequestTitle[i]));
        }
    }
    b.w16(new_window + ndk::nw_LeftEdge, static_cast<u32>(left));
    b.w16(new_window + ndk::nw_TopEdge, static_cast<u32>(top));
    b.w16(new_window + ndk::nw_Width, static_cast<u32>(width));
    b.w16(new_window + ndk::nw_Height, static_cast<u32>(height));
    b.w8(new_window + ndk::nw_DetailPen, 0);
    b.w8(new_window + ndk::nw_BlockPen, 1);
    b.w32(new_window + ndk::nw_IDCMPFlags, ndk::IDCMP_MOUSEBUTTONS | idcmp);
    b.w32(new_window + ndk::nw_Flags, ndk::WFLG_DRAGBAR | ndk::WFLG_DEPTHGADGET |
                                          ndk::WFLG_ACTIVATE | ndk::WFLG_RMBTRAP);
    b.w32(new_window + ndk::nw_Title, requester_title);
    b.w32(new_window + ndk::nw_Screen, screen);
    b.w16(new_window + ndk::nw_Type, ndk::CUSTOMSCREEN);
    const u32 requester = b.ok() ? open_window(new_window, 0) : 0;
    exec_->free_mem(new_window, new_window_bytes);
    if (!b.ok()) {
        return 0;
    }
    if (requester == 0) {
        LogLine().text("intuition: could not open the requester").send();
        return 0;
    }

    const i32 req_w = static_cast<i32>(b.r16(requester + ndk::wd_Width));
    const i32 req_h = static_cast<i32>(b.r16(requester + ndk::wd_Height));
    const i32 inner_x0 = static_cast<i32>(chrome::kBorderLeft) + kRequesterMargin;
    const i32 inner_x1 =
        req_w - static_cast<i32>(chrome::kBorderRight) - 1 - kRequesterMargin;
    const i32 inner_y0 = border_top + kRequesterMargin;
    const i32 inner_y1 =
        req_h - static_cast<i32>(chrome::kBorderBottom) - 1 - kRequesterMargin;
    const i32 button_y1 = inner_y1;
    const i32 button_y0 = button_y1 - button_h + 1;
    const i32 span = larger(0, inner_x1 - inner_x0 + 1);
    const i32 last_x = larger(inner_x0, inner_x1 - button_w + 1);
    for (u32 i = 0; i < req.button_count; ++i) {
        i32 x = inner_x0;
        if (req.button_count == 1) {
            x = span > button_w ? inner_x0 + (span - button_w) / 2 : inner_x0;
        } else {
            x = inner_x0 + (last_x - inner_x0) * static_cast<i32>(i) /
                               static_cast<i32>(req.button_count - 1);
        }
        req.buttons[i] = Rect{x, button_y0, x + button_w - 1, button_y1};
    }
    req.window = requester;
    req.text_box = Rect{inner_x0, inner_y0,
                        smaller(inner_x0 + text_box_w - 1, inner_x1),
                        smaller(inner_y0 + text_box_h - 1, button_y0 - kRequesterGap - 1)};
    for (u32 i = 0; i < text_count && req.run_count < kMaxRequesterLines; ++i) {
        const u32 room = req.text_bytes < kMaxRequesterText ? kMaxRequesterText - req.text_bytes
                                                            : 0;
        u32 length = text[i].length < room ? text[i].length : room;
        for (u32 j = 0; j < length; ++j) {
            req.text[req.text_bytes + j] = text[i].text[j];
        }
        req.runs[req.run_count++] =
            Requester::Run{req.text_bytes, length, text[i].left, text[i].top};
        req.text_bytes += length;
    }
    Requester* stored = requesters_.add();
    *stored = req;
    paint_requester_body(*stored);

    char name[41];
    name[0] = '\0';
    const u32 title_at = b.r32(requester + ndk::wd_Title);
    for (u32 i = 0; title_at != 0 && i + 1 < sizeof name; ++i) {
        const u32 c = b.r8(title_at + i);
        name[i] = c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '\0';
        name[i + 1] = '\0';
        if (c == 0 || !b.ok()) {
            name[i] = '\0';
            break;
        }
    }
    LogLine().text("intuition: requester ").text(name).text(" opened").send();
    return requester;
}

u32 Intuition::build_easy_request(u32 window, u32 easy_struct, u32 idcmp, u32 args) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::BuildEasyRequestArgs)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kBuildEasyRequestArgs, base_,
            args_of<kBuildEasyRequestArgs>(window, easy_struct, idcmp, args));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return build_easy_request_body(window, easy_struct, idcmp, args);
}

// body of: BuildEasyRequestArgs build_easy_request build_easy_request_args
u32 Intuition::build_easy_request_body(u32 window, u32 easy_struct, u32 idcmp, u32 args) {
    if (machine_ == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    const u32 easy_title = b.r32(easy_struct + ndk::es_Title);
    const u32 text_format = b.r32(easy_struct + ndk::es_TextFormat);
    const u32 gadget_format = b.r32(easy_struct + ndk::es_GadgetFormat);
    if (!b.ok()) {
        return 0;
    }
    if (gadget_format == 0) {
        LogLine().text("intuition: requester without gadgets").send();
        return 0;
    }

    char text[kMaxRequesterText];
    char gadgets[kMaxRequesterGadgetText];
    u32 stream = args;
    if (!format_requester_text(b, text_format, stream, text, sizeof text) ||
        !format_requester_text(b, gadget_format, stream, gadgets, sizeof gadgets)) {
        return 0;
    }

    RequesterLine lines[kMaxRequesterLines];
    const u32 line_count = split_requester_lines(text, lines, kMaxRequesterLines);
    RequesterText runs[kMaxRequesterLines];
    const i32 line_height = requester_line_height(window);
    for (u32 i = 0; i < line_count; ++i) {
        runs[i] = RequesterText{lines[i].text, lines[i].length, 0,
                                static_cast<i32>(i) * line_height};
    }

    RequesterLabel labels[kMaxRequesterButtons];
    char label_text[kMaxRequesterButtons][kMaxRequesterLabel];
    u32 label_count = 0;
    bool too_many_buttons = false;
    char* at = gadgets;
    for (;;) {
        char* end = at;
        while (*end != '\0' && *end != '|') {
            ++end;
        }
        if (label_count < kMaxRequesterButtons) {
            u32 length = static_cast<u32>(end - at);
            if (length >= kMaxRequesterLabel) {
                length = kMaxRequesterLabel - 1;
            }
            for (u32 i = 0; i < length; ++i) {
                label_text[label_count][i] = at[i];
            }
            label_text[label_count][length] = '\0';
            labels[label_count] = RequesterLabel{label_text[label_count], length};
            ++label_count;
        } else {
            too_many_buttons = true;
        }
        if (*end == '\0') {
            break;
        }
        at = end + 1;
    }
    if (too_many_buttons) {
        LogLine().text("intuition: requester has more than ").dec(kMaxRequesterButtons)
            .text(" buttons").send();
    }

    return build_requester(window, easy_title, runs, line_count, labels, label_count, idcmp, 0,
                           0);
}

i32 Intuition::sys_req_handler(u32 window, u32 idcmp_ptr, bool wait) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::SysReqHandler)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kSysReqHandler, base_, args_of<kSysReqHandler>(window, idcmp_ptr, wait));
        if (c.state != CallState::Refused) {
            return static_cast<i32>(c.d0);
        }
    }
    return sys_req_handler_body(window, idcmp_ptr, wait);
}

// body of: SysReqHandler sys_req_handler
i32 Intuition::sys_req_handler_body(u32 window, u32 idcmp_ptr, bool wait) {
    Requester* req = find_requester(window);
    if (req == nullptr || machine_ == nullptr || exec_ == nullptr || graphics_ == nullptr) {
        return -2;
    }
    Bus b(*machine_);
    const u32 port = b.r32(window + ndk::wd_UserPort);
    if (!b.ok() || port == 0) {
        return -2;
    }
    for (;;) {
        const u32 message = exec_->get_message(port);
        if (message == 0) {
            if (!wait) {
                return -2;
            }
            const u32 bit = b.r8(port + ndk::mp_SigBit);
            if (!b.ok() || bit >= 32) {
                return -2;
            }
            if (exec_->wait_for(1u << bit, ~u64(0)) == 0) {
                return -2;
            }
            // Other tasks ran while this one waited, and may have closed the window.
            req = find_requester(window);
            if (req == nullptr) {
                return -2;
            }
            continue;
        }
        const u32 idcmp_class = b.r32(message + ndk::im_Class);
        const u32 code = b.r16(message + ndk::im_Code);
        const i32 mouse_x = static_cast<i16>(b.r16(message + ndk::im_MouseX));
        const i32 mouse_y = static_cast<i16>(b.r16(message + ndk::im_MouseY));
        exec_->reply_message(message);
        // A patch on ReplyMsg may have closed the requester's window.
        req = find_requester(window);
        if (req == nullptr || !b.ok()) {
            return -2;
        }
        if (idcmp_class != ndk::IDCMP_MOUSEBUTTONS && (idcmp_class & req->idcmp) != 0) {
            if (idcmp_ptr != 0) {
                Bus out(*machine_);
                out.w32(idcmp_ptr, idcmp_class);
            }
            return -1;
        }
        if (idcmp_class != ndk::IDCMP_MOUSEBUTTONS) {
            continue;
        }
        i32 hit = -1;
        for (u32 i = 0; i < req->button_count; ++i) {
            const Rect& box = req->buttons[i];
            if (mouse_x >= box.x0 && mouse_x <= box.x1 && mouse_y >= box.y0 &&
                mouse_y <= box.y1) {
                hit = static_cast<i32>(i);
                break;
            }
        }
        if (code == ndk::SELECTDOWN) {
            const i32 before = req->pressed;
            req->pressed = hit;
            if (before >= 0 && before != hit) {
                draw_requester_button(window, static_cast<u32>(before), false);
            }
            if (hit >= 0) {
                draw_requester_button(window, static_cast<u32>(hit), true);
            }
        } else if (code == ndk::SELECTUP && req->pressed >= 0) {
            const u32 pressed = static_cast<u32>(req->pressed);
            req->pressed = -1;
            if (hit == static_cast<i32>(pressed)) {
                return pressed + 1 == req->button_count ? 0 : static_cast<i32>(pressed + 1);
            }
            draw_requester_button(window, pressed, false);
        }
    }
}

void Intuition::draw_requester_button(u32 window, u32 index, bool pressed) {
    if (machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        return;
    }
    const Requester* req = find_requester(window);
    if (req == nullptr || index >= req->button_count) {
        return;
    }
    Bus b(*machine_);
    const u32 rp = b.r32(window + ndk::wd_RPort);
    if (!b.ok() || rp == 0) {
        return;
    }
    const u32 depth = b.r8(b.r32(rp + ndk::rp_BitMap) + ndk::bm_Depth);
    const ScreenRecord* srec = find_screen_record(b.r32(window + ndk::wd_WScreen));
    if (!b.ok() || srec == nullptr) {
        return;
    }
    const chrome::DrawInfoPens drawinfo =
        screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth));
    const chrome::BoxPens pens = chrome::requester_pens(depth, drawinfo);
    begin_batch();
    chrome::AmigaSurface state{*graphics_, rp};
    const chrome::Surface surface = chrome::amiga_surface(state, depth);
    chrome::paint_requester_button(surface, depth, drawinfo, req->buttons[index], pressed);
    chrome::paint_label(surface, req->buttons[index],
                        reinterpret_cast<const u8*>(req->labels[index]),
                        req->label_length[index], pens.text, window_metrics(window));
    end_batch();
}

void Intuition::free_sys_request(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::FreeSysRequest)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kFreeSysRequest, base_, args_of<kFreeSysRequest>(window)).state !=
            CallState::Refused) {
        return;
    }
    free_sys_request_body(window);
}

// body of: FreeSysRequest free_sys_request
void Intuition::free_sys_request_body(u32 window) {
    if (window == 0 || window == 1 || find_requester(window) == nullptr) {
        return;
    }
    close_window(window);
}

i32 Intuition::easy_request(u32 window, u32 easy_struct, u32 idcmp_ptr, u32 args) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::EasyRequestArgs)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kEasyRequestArgs, base_,
            args_of<kEasyRequestArgs>(window, easy_struct, idcmp_ptr, args));
        if (c.state != CallState::Refused) {
            return static_cast<i32>(c.d0);
        }
    }
    return easy_request_body(window, easy_struct, idcmp_ptr, args);
}

// body of: EasyRequestArgs easy_request easy_request_args
i32 Intuition::easy_request_body(u32 window, u32 easy_struct, u32 idcmp_ptr, u32 args) {
    if (machine_ == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    // The classes that end the requester early come in through *idcmp_ptr,
    // which also takes the class that ended it.
    const u32 idcmp = idcmp_ptr != 0 ? b.r32(idcmp_ptr) : 0;
    const u32 requester = b.ok() ? build_easy_request(window, easy_struct, idcmp, args) : 0;
    if (requester == 0) {
        return 0;
    }
    i32 result = -2;
    while (result == -2 && machine_->cpu.exit == m68k::ExitReason::None) {
        result = sys_req_handler(requester, idcmp_ptr, true);
    }
    free_sys_request(requester);
    return result;
}

bool Intuition::auto_request(u32 window, u32 body, u32 pos_text, u32 neg_text, u32 pos_flags,
                             u32 neg_flags, i32 width, i32 height) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::AutoRequest)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kAutoRequest, base_,
            args_of<kAutoRequest>(window, body, pos_text, neg_text, pos_flags, neg_flags, width,
                                  height));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return auto_request_body(window, body, pos_text, neg_text, pos_flags, neg_flags, width,
                             height);
}

// body of: AutoRequest auto_request
bool Intuition::auto_request_body(u32 window, u32 body, u32 pos_text, u32 neg_text,
                                  u32 pos_flags, u32 neg_flags, i32 width, i32 height) {
    if (machine_ == nullptr || exec_ == nullptr || graphics_ == nullptr) {
        return false;
    }
    Bus b(*machine_);
    char text[kMaxRequesterText];
    RequesterText runs[kMaxRequesterLines];
    u32 run_count = 0;
    u32 used = 0;
    for (u32 it = body; it != 0 && run_count < kMaxRequesterLines;
         it = b.r32(it + kItNextText)) {
        const u32 text_at = b.r32(it + kItText);
        const u32 chars = itext_chars(b, text_at);
        const u32 room = used < kMaxRequesterText - 1 ? kMaxRequesterText - 1 - used : 0;
        const u32 length = chars < room ? chars : room;
        for (u32 i = 0; i < length; ++i) {
            text[used + i] = static_cast<char>(b.r8(text_at + i));
        }
        runs[run_count++] = RequesterText{text + used, length,
                                          static_cast<i16>(b.r16(it + kItLeftEdge)),
                                          static_cast<i16>(b.r16(it + kItTopEdge))};
        used += length;
        if (!b.ok()) {
            return false;
        }
    }

    char label_text[2][kMaxRequesterLabel];
    RequesterLabel labels[2];
    u32 label_count = 0;
    auto read_label = [&](u32 it, char* out) {
        const u32 text_at = b.r32(it + kItText);
        const u32 chars = itext_chars(b, text_at);
        const u32 length = chars < kMaxRequesterLabel - 1 ? chars : kMaxRequesterLabel - 1;
        for (u32 i = 0; i < length; ++i) {
            out[i] = static_cast<char>(b.r8(text_at + i));
        }
        out[length] = '\0';
        return length;
    };
    if (pos_text != 0) {
        const u32 length = read_label(pos_text, label_text[label_count]);
        labels[label_count] = RequesterLabel{label_text[label_count], length};
        ++label_count;
    }
    if (neg_text != 0) {
        const u32 length = read_label(neg_text, label_text[label_count]);
        labels[label_count] = RequesterLabel{label_text[label_count], length};
        ++label_count;
    }
    if (!b.ok()) {
        return false;
    }

    const u32 requester =
        build_requester(window, 0, runs, run_count, labels, label_count, pos_flags | neg_flags,
                        width, height);
    if (requester == 0) {
        return false;
    }

    const u32 mask = pos_flags | neg_flags;
    u32 mask_at = 0;
    if (mask != 0) {
        mask_at = exec_->alloc_mem(4, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (mask_at != 0) {
            Bus out(*machine_);
            out.w32(mask_at, mask);
        }
    }
    bool result = false;
    i32 answer = -2;
    while (answer == -2 && machine_->cpu.exit == m68k::ExitReason::None) {
        answer = sys_req_handler(requester, mask_at, true);
        if (answer >= 0) {
            result = label_count == 2 ? answer != 0 : pos_text != 0;
        } else if (answer == -1 && mask_at != 0) {
            result = (b.r32(mask_at) & pos_flags) != 0;
        }
    }
    free_sys_request(requester);
    if (mask_at != 0) {
        exec_->free_mem(mask_at, 4);
    }
    return result;
}

void Intuition::set_menu_strip(u32 window, u32 menu) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::SetMenuStrip)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kSetMenuStrip, base_, args_of<kSetMenuStrip>(window, menu)).state !=
            CallState::Refused) {
        return;
    }
    set_menu_strip_body(window, menu);
}

// body of: SetMenuStrip set_menu_strip
void Intuition::set_menu_strip_body(u32 window, u32 menu) {
    change_menu_strip(window, menu);
}

void Intuition::clear_menu_strip(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ClearMenuStrip)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kClearMenuStrip, base_, args_of<kClearMenuStrip>(window)).state !=
            CallState::Refused) {
        return;
    }
    clear_menu_strip_body(window);
}

// body of: ClearMenuStrip clear_menu_strip
void Intuition::clear_menu_strip_body(u32 window) {
    change_menu_strip(window, 0);
}

// As on AmigaOS, SetMenuStrip, ResetMenuStrip and ClearMenuStrip wait while
// the user has any window's menus open, so that nothing reads the old strip
// once one has returned. A caller that cannot wait for the user, such as the
// holder of IntuitionBase's lock, which input needs, or the input task
// itself, closes the menus of the window it changes instead.
void Intuition::change_menu_strip(u32 window, u32 menu) {
    if (window == 0 || machine_ == nullptr || exec_ == nullptr) {
        return;
    }
    const bool was_open = window_open(window);
    LockSet lock(*exec_);
    lock.add(menu_lock_);
    if (!exec_->holds_semaphore(ibase_lock_)) {
        (void)lock.acquire();
    }
    // The window may have closed while this task waited.
    if (was_open && !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    b.w32(window + kWdMenuStrip, menu);
    if (b.ok() && menu_.active && menu_.window == window) {
        leave_menu_mode();
    }
}

bool Intuition::lock_menus() {
    if (menu_locked_ || !on_input_task()) {
        return true;
    }
    LockSet lock(*exec_);
    lock.add(menu_lock_);
    if (!lock.acquire()) {
        return false;
    }
    lock.keep();
    menu_locked_ = true;
    return true;
}

// Only the task that holds a semaphore gives it back: menus that another one
// closed leave it to the input task, which is woken for it.
void Intuition::unlock_menus() {
    if (!menu_locked_ || menu_.active) {
        return;
    }
    if (!on_input_task()) {
        wake_input();
        return;
    }
    menu_locked_ = false;
    exec_->release_semaphore(menu_lock_);
}

LockWait Intuition::input_wait(LockWait wait) const {
    return wait == LockWait::Block && menu_locked_ && on_input_task() ? LockWait::Attempt : wait;
}

bool Intuition::modify_idcmp(u32 window, u32 flags) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ModifyIDCMP)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kModifyIDCMP, base_,
                                                 args_of<kModifyIDCMP>(window, flags));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return modify_idcmp_body(window, flags);
}

// body of: ModifyIDCMP modify_idcmp
bool Intuition::modify_idcmp_body(u32 window, u32 flags) {
    if (!window_open(window)) {
        return false;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return false;
    }
    Bus b(*machine_);
    const u32 guest_port = b.r32(window + ndk::wd_UserPort);
    if (!b.ok()) {
        return false;
    }
    if (guest_port != 0 && !(rec->user_port_owned && guest_port == rec->user_port)) {
        if (rec->user_port != 0 && rec->user_port != guest_port) {
            if (rec->user_port_owned) {
                flush_window_messages(rec->user_port);
                exec_->delete_port(rec->user_port);
            } else {
                remove_window_messages(rec->user_port, window);
            }
        }
        rec = find_window_record(window);
        if (rec == nullptr) {
            return false;
        }
        rec->user_port = guest_port;
        rec->user_port_owned = false;
    } else if (guest_port == 0 && !rec->user_port_owned && rec->user_port != 0) {
        remove_window_messages(rec->user_port, window);
        rec = find_window_record(window);
        if (rec == nullptr) {
            return false;
        }
        rec->user_port = 0;
    }
    if (flags == 0) {
        if (rec->user_port != 0) {
            if (rec->user_port_owned) {
                flush_window_messages(rec->user_port);
                exec_->delete_port(rec->user_port);
                b.w32(window + ndk::wd_UserPort, 0);
            } else {
                remove_window_messages(rec->user_port, window);
            }
            rec = find_window_record(window);
            if (rec == nullptr) {
                return false;
            }
            rec->user_port = 0;
            rec->user_port_owned = false;
        }
        b.w32(window + ndk::wd_IDCMPFlags, 0);
        return b.ok();
    }
    if (rec->user_port == 0) {
        const u32 port = exec_->create_port();
        if (port == 0) {
            return false;
        }
        rec = find_window_record(window);
        if (rec == nullptr) {
            exec_->delete_port(port);
            return false;
        }
        rec->user_port = port;
        rec->user_port_owned = true;
        b.w32(window + ndk::wd_UserPort, port);
    }
    b.w32(window + ndk::wd_IDCMPFlags, flags);
    return b.ok();
}

void Intuition::set_window_titles(u32 window, u32 title, u32 screen_title, bool copy_title) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::SetWindowTitles)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kSetWindowTitles, base_,
            args_of<kSetWindowTitles>(window, title, screen_title));
        if (c.state != CallState::Refused) {
            if (copy_title) {
                keep_title_copy(window, title);
                keep_screen_title_copy(window, screen_title);
            }
            return;
        }
    }
    set_window_titles_body(window, title, screen_title, copy_title);
}

// The copy a Hombre caller needs of a title the window still shows as given.
void Intuition::keep_title_copy(u32 window, u32 given) {
    WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr || rec->title_bytes != 0 || exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 shown = b.r32(window + ndk::wd_Title);
    if (!b.ok() || shown == 0 || (given != 0 && shown != given)) {
        return;
    }
    u32 bytes = 0;
    const u32 copy = hombre::copy_title(b, *exec_, shown, bytes);
    if (copy == 0) {
        return;
    }
    rec = find_window_record(window);
    if (rec == nullptr) {
        exec_->free_mem(copy, bytes);
        return;
    }
    const u32 old = rec->title;
    const u32 old_bytes = rec->title_bytes;
    rec->title = copy;
    rec->title_bytes = bytes;
    b.w32(window + ndk::wd_Title, copy);
    if (old_bytes != 0) {
        exec_->free_mem(old, old_bytes);
    }
}

// The same for the screen's title, which the window's screen shows.
void Intuition::keep_screen_title_copy(u32 window, u32 given) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (srec == nullptr || srec->title_bytes != 0 || exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 shown = b.r32(srec->addr + ndk::sc_Title);
    if (!b.ok() || shown == 0 || (given != 0 && shown != given)) {
        return;
    }
    u32 bytes = 0;
    const u32 copy = hombre::copy_title(b, *exec_, shown, bytes);
    if (copy == 0) {
        return;
    }
    rec = find_window_record(window);
    srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (srec == nullptr) {
        exec_->free_mem(copy, bytes);
        return;
    }
    const u32 old = srec->title;
    const u32 old_bytes = srec->title_bytes;
    srec->title = copy;
    srec->title_bytes = bytes;
    b.w32(srec->addr + ndk::sc_Title, copy);
    b.w32(srec->addr + ndk::sc_DefaultTitle, copy);
    if (old_bytes != 0) {
        exec_->free_mem(old, old_bytes);
    }
}

// body of: SetWindowTitles set_window_titles
void Intuition::set_window_titles_body(u32 window, u32 title, u32 screen_title, bool copy_title) {
    if (!window_open(window)) {
        return;
    }
    // The titles change under the window's locks, which drawing them takes.
    // Where they cannot be waited for, the titles change at once and the bar
    // is drawn later.
    LockSet locks(*exec_);
    const bool drawable = take_window(locks, window);
    WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        return;
    }
    Bus b(*machine_);
    bool redraw = false;
    if (title != 0xFFFFFFFF) {
        u32 copy = title;
        u32 bytes = 0;
        if (title != 0 && copy_title) {
            copy = hombre::copy_title(b, *exec_, title, bytes);
            if (copy == 0) {
                return;
            }
            rec = find_window_record(window);
            if (rec == nullptr) {
                exec_->free_mem(copy, bytes);
                return;
            }
        }
        const u32 old = rec->title;
        const u32 old_bytes = rec->title_bytes;
        rec->title = copy;
        rec->title_bytes = bytes;
        b.w32(window + ndk::wd_Title, copy);
        if (old_bytes != 0) {
            exec_->free_mem(old, old_bytes);
        }
        rec = find_window_record(window);
        if (rec == nullptr) {
            return;
        }
        redraw = true;
    }
    if (screen_title != 0xFFFFFFFF) {
        ScreenRecord* srec = find_screen_record(rec->screen);
        if (srec != nullptr) {
            u32 copy = screen_title;
            u32 bytes = 0;
            if (screen_title != 0 && copy_title) {
                copy = hombre::copy_title(b, *exec_, screen_title, bytes);
                if (copy == 0) {
                    return;
                }
                rec = find_window_record(window);
                srec = rec == nullptr ? nullptr : find_screen_record(rec->screen);
                if (srec == nullptr) {
                    exec_->free_mem(copy, bytes);
                    return;
                }
            }
            const u32 old = srec->title;
            const u32 old_bytes = srec->title_bytes;
            srec->title = copy;
            srec->title_bytes = bytes;
            b.w32(rec->screen + ndk::sc_Title, copy);
            b.w32(rec->screen + ndk::sc_DefaultTitle, copy);
            begin_batch();
            if (!srec->quiet) {
                chrome::draw_screen_bar(
                    *graphics_, b, srec->backdrop_rp, srec->width, srec->title,
                    screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth)), srec->metrics,
                    screen_depth_held(srec->addr));
            }
            end_batch();
            if (old_bytes != 0) {
                exec_->free_mem(old, old_bytes);
            }
        }
    }
    if (redraw) {
        rec = window_open(window) ? find_window_record(window) : nullptr;
        if (rec == nullptr) {
            return;
        }
        const ScreenRecord* srec = find_screen_record(rec->screen);
        WindowView w = load_window(b, window);
        w.rp = rec->rp;
        if (!drawable) {
            ask_later(Change{Change::Kind::RefreshFrame, window});
        } else if (srec != nullptr && (w.flags & ndk::WFLG_BORDERLESS) == 0) {
            begin_batch();
            {
                const FrameClip frame(b, rec->rp, [&] { return window_open(window); });
                chrome::draw_window_bar(
                    *graphics_, b, rec->rp,
                    to_chrome(w, active_window_ == window, held_bar_button(window),
                              window_metrics(window),
                              screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth))));
            }
            end_batch();
        }
    }
}

void Intuition::refresh_window_frame(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::RefreshWindowFrame)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kRefreshWindowFrame, base_,
                            args_of<kRefreshWindowFrame>(window)).state != CallState::Refused) {
        return;
    }
    refresh_window_frame_body(window);
}

// body of: RefreshWindowFrame refresh_window_frame
void Intuition::refresh_window_frame_body(u32 window) { refresh_window_frame_now(window); }

void Intuition::refresh_window_frame_now(u32 window) {
    if (machine_ == nullptr || graphics_ == nullptr || !window_open(window)) {
        return;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::RefreshFrame, window});
        return;
    }
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    Bus b(*machine_);
    WindowView w = load_window(b, window);
    if (srec == nullptr || !w.ok || (w.flags & ndk::WFLG_BORDERLESS) != 0) {
        return;
    }
    w.rp = rec->rp;
    const u32 screen = rec->screen;
    const Rect damage = window_damage_rect(srec->depth, rec->left, rec->top, rec->width,
                                           rec->height, rec->flags);
    const Rect inside{static_cast<i32>(w.border_left), static_cast<i32>(w.border_top),
                      rec->width - static_cast<i32>(w.border_right) - 1,
                      rec->height - static_cast<i32>(w.border_bottom) - 1};
    begin_batch();
    {
        const FrameClip frame(b, rec->rp, [&] { return window_open(window); });
        chrome::draw_window_chrome(
            *graphics_, b, rec->rp,
            to_chrome(w, active_window_ == window, held_bar_button(window), window_metrics(window),
                      screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth))),
            &inside);
    }
    // A patch run by the drawing may have closed the window and its screen.
    if (find_screen_record(screen) != nullptr) {
        compose(screen, damage);
    }
    end_batch();
}

u32 Intuition::last_normal_window(const ScreenRecord& srec, u32 skip_window) const {
    u32 last_normal = 0;
    u32 cur = srec.first_window;
    for (u32 step = 0; step <= window_records_.size() && cur != 0; ++step) {
        const WindowRecord* wrec = find_window_record(cur);
        if (wrec == nullptr) {
            break;
        }
        if (cur != skip_window && (wrec->flags & ndk::WFLG_BACKDROP) == 0) {
            last_normal = cur;
        }
        cur = wrec->next_window;
    }
    return last_normal;
}

u32 Intuition::last_window(const ScreenRecord& srec, u32 skip_window) const {
    u32 last = 0;
    u32 cur = srec.first_window;
    for (u32 step = 0; step <= window_records_.size() && cur != 0; ++step) {
        const WindowRecord* wrec = find_window_record(cur);
        if (wrec == nullptr) {
            break;
        }
        if (cur != skip_window) {
            last = cur;
        }
        cur = wrec->next_window;
    }
    return last;
}

void Intuition::insert_window_after(ScreenRecord& srec, WindowRecord& rec, u32 after) {
    if (after == 0) {
        rec.next_window = srec.first_window;
        srec.first_window = rec.addr;
        return;
    }
    WindowRecord* arec = find_window_record(after);
    if (arec == nullptr) {
        rec.next_window = srec.first_window;
        srec.first_window = rec.addr;
        return;
    }
    rec.next_window = arec->next_window;
    arec->next_window = rec.addr;
}

bool Intuition::move_window_after(ScreenRecord& srec, WindowRecord& rec, u32 after) {
    u32 cur_prev = 0;
    if (srec.first_window != rec.addr) {
        u32 p = srec.first_window;
        for (u32 step = 0; step <= window_records_.size() && p != 0; ++step) {
            const WindowRecord* prec = find_window_record(p);
            if (prec == nullptr) {
                return false;
            }
            if (prec->next_window == rec.addr) {
                cur_prev = p;
                break;
            }
            p = prec->next_window;
        }
        if (cur_prev == 0) {
            return false;
        }
    }
    if (cur_prev == after) {
        return false;
    }
    if (cur_prev == 0) {
        srec.first_window = rec.next_window;
    } else {
        WindowRecord* prec = find_window_record(cur_prev);
        if (prec == nullptr) {
            return false;
        }
        prec->next_window = rec.next_window;
    }
    insert_window_after(srec, rec, after);
    return true;
}

void Intuition::window_to_front(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::WindowToFront)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kWindowToFront, base_, args_of<kWindowToFront>(window)).state !=
            CallState::Refused) {
        return;
    }
    window_to_front_body(window);
}

// body of: WindowToFront window_to_front
void Intuition::window_to_front_body(u32 window) {
    ask_change(Change{Change::Kind::WindowToFront, window});
}

void Intuition::window_to_front_now(u32 window) {
    if (!window_open(window)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    ScreenRecord* srec = find_screen_record(rec->screen);
    if (srec == nullptr) {
        return;
    }
    const bool backdrop = (rec->flags & ndk::WFLG_BACKDROP) != 0;
    const u32 after = backdrop ? last_normal_window(*srec, window) : 0;
    if (!move_window_after(*srec, *rec, after)) {
        return;
    }
    write_window_links(rec->screen);
    compose(rec->screen, window_damage_rect(srec->depth, rec->left, rec->top, rec->width,
                                            rec->height, rec->flags));
}

void Intuition::window_to_back(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::WindowToBack)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kWindowToBack, base_, args_of<kWindowToBack>(window)).state !=
            CallState::Refused) {
        return;
    }
    window_to_back_body(window);
}

// body of: WindowToBack window_to_back
void Intuition::window_to_back_body(u32 window) {
    ask_change(Change{Change::Kind::WindowToBack, window});
}

void Intuition::window_to_back_now(u32 window) {
    if (!window_open(window)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    ScreenRecord* srec = find_screen_record(rec->screen);
    if (srec == nullptr || srec->first_window == 0) {
        return;
    }
    const bool backdrop = (rec->flags & ndk::WFLG_BACKDROP) != 0;
    const u32 after =
        backdrop ? last_window(*srec, window) : last_normal_window(*srec, window);
    if (!move_window_after(*srec, *rec, after)) {
        return;
    }
    write_window_links(rec->screen);
    compose(rec->screen, window_damage_rect(srec->depth, rec->left, rec->top, rec->width,
                                            rec->height, rec->flags));
}

// WindowLimits: 0 leaves a limit alone, a limit the window already breaks
// is left out, and the ones set are kept inside the screen.
bool Intuition::window_limits(u32 window, i32 width_min, i32 height_min, u32 width_max,
                              u32 height_max) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::WindowLimits)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kWindowLimits, base_,
            args_of<kWindowLimits>(window, width_min, height_min, width_max, height_max));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return window_limits_body(window, width_min, height_min, width_max, height_max);
}

// body of: WindowLimits window_limits
bool Intuition::window_limits_body(u32 window, i32 width_min, i32 height_min, u32 width_max,
                                   u32 height_max) {
    WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    const ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (srec == nullptr) {
        return false;
    }
    const i32 screen_w = static_cast<i32>(srec->width);
    const i32 screen_h = static_cast<i32>(srec->height);
    bool applied = true;
    if (width_min != 0) {
        if (width_min > rec->width) {
            applied = false;
        } else {
            rec->min_w = width_min < 0 ? 0 : width_min > screen_w ? screen_w : width_min;
        }
    }
    if (height_min != 0) {
        if (height_min > rec->height) {
            applied = false;
        } else {
            rec->min_h = height_min < 0 ? 0 : height_min > screen_h ? screen_h : height_min;
        }
    }
    if (width_max != 0) {
        if (static_cast<i32>(width_max) < rec->width) {
            applied = false;
        } else {
            rec->lim_w = width_max >= 0xFFFF ? screen_w
                         : static_cast<i32>(width_max) > screen_w ? screen_w
                                                                  : static_cast<i32>(width_max);
        }
    }
    if (height_max != 0) {
        if (static_cast<i32>(height_max) < rec->height) {
            applied = false;
        } else {
            rec->lim_h = height_max >= 0xFFFF ? screen_h
                         : static_cast<i32>(height_max) > screen_h ? screen_h
                                                                   : static_cast<i32>(height_max);
        }
    }
    Bus b(*machine_);
    b.w16(window + ndk::wd_MinWidth, static_cast<u32>(rec->min_w));
    b.w16(window + ndk::wd_MinHeight, static_cast<u32>(rec->min_h));
    b.w16(window + ndk::wd_MaxWidth, static_cast<u32>(rec->lim_w));
    b.w16(window + ndk::wd_MaxHeight, static_cast<u32>(rec->lim_h));
    return applied;
}

void Intuition::set_size_hook(u32 window, WindowHook hook, void* ctx) {
    if (!window_open(window)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    rec->size_hook = hook;
    rec->size_ctx = ctx;
}

void Intuition::set_close_hook(u32 window, WindowHook hook, void* ctx) {
    if (!window_open(window)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    rec->close_hook = hook;
    rec->close_ctx = ctx;
}

bool Intuition::menu_strip_ready(Bus& b) const {
    if (active_window_ == 0) {
        return false;
    }
    const WindowRecord* rec = find_window_record(active_window_);
    if (rec == nullptr || rec->screen != input_screen_) {
        return false;
    }
    if ((b.r32(active_window_ + ndk::wd_Flags) & ndk::WFLG_RMBTRAP) != 0) {
        return false;
    }
    return b.r32(active_window_ + kWdMenuStrip) != 0 && b.ok();
}

void Intuition::reload_menu(Bus& b) {
    MenuMode& m = menu_;
    m.title_count = read_menu_titles(b, m.strip, m.titles, menu_layout::kMaxTitles);
    m.item_count = 0;
    m.sub_count = 0;
    if (m.title < m.title_count) {
        m.item_count =
            read_menu_items(b, m.titles[m.title].first, m.items, menu_layout::kMaxItems);
        if (m.item >= 0 && static_cast<u32>(m.item) < m.item_count &&
            m.items[m.item].sub != 0) {
            m.sub_count =
                read_menu_items(b, m.items[m.item].sub, m.subs, menu_layout::kMaxSubItems);
        }
    }
    if (m.item >= static_cast<i32>(m.item_count)) {
        m.item = -1;
    }
    if (m.sub >= static_cast<i32>(m.sub_count)) {
        m.sub = -1;
    }
    const ScreenRecord* srec = find_screen_record(m.screen);
    const i32 screen_width = srec != nullptr ? static_cast<i32>(srec->width) : 0;
    const i32 bar_height =
        srec != nullptr ? srec->metrics.bar_height() : chrome::Metrics{}.bar_height();
    m.geometry = menu_layout::compute(
        m.titles, m.title_count, m.items, m.item_count, m.subs, m.sub_count, bar_height + 1,
        m.title, m.item, screen_width);
}

Rect Intuition::menu_overlay(const ScreenRecord& srec) const {
    Rect r{0, 0, static_cast<i32>(srec.width) - 1, srec.metrics.bar_height()};
    Rect box = menu_.item_count != 0 ? menu_.geometry.box : menu_layout::empty_rect();
    Rect sub = menu_.sub_count != 0 ? menu_.geometry.sub_box : menu_layout::empty_rect();
    if (chrome::skin_for_depth(srec.depth) != chrome::Skin::Classic) {
        if (menu_layout::valid(box)) {
            box.x1 += kShadowSize;
            box.y1 += kShadowSize;
        }
        if (menu_layout::valid(sub)) {
            sub.x1 += kShadowSize;
            sub.y1 += kShadowSize;
        }
    }
    if (menu_layout::valid(box)) {
        r = unite_rect(r, box);
    }
    if (menu_layout::valid(sub)) {
        r = unite_rect(r, sub);
    }
    return r;
}

bool Intuition::enter_menu_mode(Bus& b, i32 x, i32 y) {
    if (!menu_strip_ready(b)) {
        return false;
    }
    const u32 window = active_window_;
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return false;
    }
    // Menus wait until no task holds a layer of the screen, as on AmigaOS;
    // they hold none of them while they are open.
    {
        LockSet locks(*exec_);
        if (!take_screen(locks, rec->screen, LockWait::Block)) {
            return false;
        }
    }
    // A program that is changing a strip finishes first.
    if (!lock_menus()) {
        return false;
    }
    rec = find_window_record(window);
    if (active_window_ != window || rec == nullptr || !menu_strip_ready(b)) {
        unlock_menus();
        return false;
    }
    MenuMode& m = menu_;
    m.active = true;
    m.screen = rec->screen;
    m.window = active_window_;
    m.strip = b.r32(active_window_ + kWdMenuStrip);
    m.title = menu_layout::kNoTitle;
    m.item = -1;
    m.sub = -1;
    m.sub_hover = false;
    m.overlay = Rect{0, 0, -1, -1};
    b.w32(window + ndk::wd_Flags, b.r32(window + ndk::wd_Flags) | ndk::WFLG_MENUSTATE);
    reload_menu(b);
    hover_menu(b, x, y);
    return true;
}

void Intuition::leave_menu_mode() {
    if (!menu_.active) {
        return;
    }
    const Rect old = menu_.overlay;
    menu_.active = false;
    menu_.overlay = Rect{0, 0, -1, -1};
    if (window_open(menu_.window)) {
        Bus b(*machine_);
        const u32 flags = menu_.window + ndk::wd_Flags;
        b.w32(flags, b.r32(flags) & ~ndk::WFLG_MENUSTATE);
    }
    if (old.x1 >= old.x0 && old.y1 >= old.y0) {
        compose(menu_.screen, old);
    }
    unlock_menus();
}

void Intuition::hover_menu(Bus& b, i32 x, i32 y) {
    MenuMode& m = menu_;
    if (!m.active) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(m.screen);
    if (srec == nullptr) {
        leave_menu_mode();
        return;
    }
    const Rect old_overlay = m.overlay;
    const u32 old_title = m.title;
    const i32 old_item = m.item;
    const i32 old_sub = m.sub;

    const i32 title_hit = menu_layout::hit(m.geometry.title, m.title_count, x, y);
    const bool title_on = title_hit >= 0 && m.titles[title_hit].enabled();
    if (title_on && static_cast<u32>(title_hit) != m.title) {
        m.title = static_cast<u32>(title_hit);
        m.item = -1;
        m.sub = -1;
        reload_menu(b);
    }

    m.sub_hover = false;
    if (m.title < m.title_count) {
        if (m.sub_count != 0 && in_rect(m.geometry.sub_box, x, y)) {
            m.sub_hover = true;
            const i32 hit = menu_layout::hit(m.geometry.sub_item, m.sub_count, x, y);
            m.sub = hit >= 0 && m.subs[hit].enabled() ? hit : -1;
        } else if (in_rect(m.geometry.box, x, y)) {
            const i32 hit = menu_layout::hit(m.geometry.item, m.item_count, x, y);
            const i32 item = hit >= 0 && m.items[hit].enabled() ? hit : -1;
            if (item != m.item) {
                m.item = item;
                m.sub = -1;
                reload_menu(b);
            }
            m.sub = -1;
        } else {
            if (m.item != -1 || m.sub != -1) {
                m.item = -1;
                m.sub = -1;
                reload_menu(b);
            }
        }
    } else {
        m.item = -1;
        m.sub = -1;
    }

    const Rect new_overlay = menu_overlay(*srec);
    if (m.title != old_title || m.item != old_item ||
        m.sub != old_sub || new_overlay.x0 != old_overlay.x0 ||
        new_overlay.y0 != old_overlay.y0 || new_overlay.x1 != old_overlay.x1 ||
        new_overlay.y1 != old_overlay.y1) {
        compose(m.screen, unite_rect(old_overlay, new_overlay));
        m.overlay = new_overlay;
    }
}

void Intuition::clear_menu_checked(Bus& b, const menu_layout::Item* items, u32 count, u32 mask) {
    for (u32 i = 0; i < count && i < 32; ++i) {
        if ((mask & (1u << i)) == 0 || items[i].addr == 0 ||
            (items[i].flags & menu_layout::kItemCheckIt) == 0) {
            continue;
        }
        const u16 flags = static_cast<u16>(b.r16(items[i].addr + kMiFlags));
        if ((flags & menu_layout::kItemChecked) != 0) {
            b.w16(items[i].addr + kMiFlags,
                  static_cast<u16>(flags & ~menu_layout::kItemChecked));
        }
    }
}

void Intuition::release_menu(Bus& b, i32 x, i32 y) {
    MenuMode& m = menu_;
    if (!m.active) {
        return;
    }
    hover_menu(b, x, y);
    u32 item_addr = 0;
    u16 code = kMenuNull;
    const menu_layout::Item* level = m.items;
    u32 level_count = m.item_count;
    if (m.sub_hover && m.sub >= 0 && static_cast<u32>(m.sub) < m.sub_count) {
        item_addr = m.subs[m.sub].addr;
        code = static_cast<u16>(m.title | (static_cast<u32>(m.item) << 5) |
                                (static_cast<u32>(m.sub) << 11));
        level = m.subs;
        level_count = m.sub_count;
    } else if (!m.sub_hover && m.item >= 0 && static_cast<u32>(m.item) < m.item_count) {
        item_addr = m.items[m.item].addr;
        code = static_cast<u16>(m.title | (static_cast<u32>(m.item) << 5) | (31u << 11));
    }
    const bool picked =
        item_addr != 0 && m.title < m.title_count && m.titles[m.title].enabled();
    if (picked) {
        pick_item(b, m.window, MenuPick{item_addr, level, level_count, code}, 0);
    } else {
        post_intuimessage(m.window, kIdcmpMenuPick, kMenuNull);
    }
    leave_menu_mode();
}

// The item's checkmark changes as its flags ask, it unchecks the items of its
// level that it excludes, and the window hears its menu number.
void Intuition::pick_item(Bus& b, u32 window, const MenuPick& pick, u16 qualifier) {
    u16 flags = static_cast<u16>(b.r16(pick.item + kMiFlags));
    if ((flags & menu_layout::kItemCheckIt) != 0) {
        if ((flags & menu_layout::kItemMenuToggle) != 0) {
            flags ^= menu_layout::kItemChecked;
        } else {
            flags |= menu_layout::kItemChecked;
        }
        b.w16(pick.item + kMiFlags, flags);
    }
    clear_menu_checked(b, pick.level, pick.level_count, b.r32(pick.item + kMiMutualExclude));
    b.w16(pick.item + kMiNextSelect, kMenuNull);
    post_intuimessage(window, kIdcmpMenuPick, pick.code, 0, 0, qualifier);
}

// The strip is read into the room of the open menus, which none are.
bool Intuition::find_command(u16 code, u16 qualifier, MenuPick& pick) {
    if ((qualifier & IEQUALIFIER_RCOMMAND) == 0 || menu_.active || string_.gadget != 0 ||
        custom_.gadget != 0 || keymaps_ == nullptr || !window_open(active_window_)) {
        return false;
    }
    Bus b(*machine_);
    if ((b.r32(active_window_ + ndk::wd_Flags) & ndk::WFLG_RMBTRAP) != 0) {
        return false;
    }
    const u32 strip = b.r32(active_window_ + kWdMenuStrip);
    if (!b.ok() || strip == 0) {
        return false;
    }
    constexpr u16 kNotTyped = IEQUALIFIER_LCOMMAND | IEQUALIFIER_RCOMMAND | IEQUALIFIER_LALT |
                              IEQUALIFIER_RALT | IEQUALIFIER_REPEAT;
    const u8 key = lower_case(keymaps_->key_character(
        static_cast<u16>(code & ~IECODE_UP_PREFIX), static_cast<u16>(qualifier & ~kNotTyped)));
    if (key == 0) {
        return false;
    }
    const auto has_key = [key](const menu_layout::Item& item) {
        return item.enabled() && item.commseq() && lower_case(item.command) == key;
    };
    MenuMode& m = menu_;
    const u32 titles = read_menu_titles(b, strip, m.titles, menu_layout::kMaxTitles);
    for (u32 t = 0; t < titles; ++t) {
        if (!m.titles[t].enabled()) {
            continue;
        }
        const u32 items =
            read_menu_items(b, m.titles[t].first, m.items, menu_layout::kMaxItems);
        for (u32 i = 0; i < items; ++i) {
            const u32 number = t | (i << 5);
            if (!m.items[i].enabled()) {
                continue;
            }
            if (m.items[i].sub == 0) {
                if (has_key(m.items[i])) {
                    pick = MenuPick{m.items[i].addr, m.items, items,
                                    static_cast<u16>(number | (31u << 11))};
                    return true;
                }
                continue;
            }
            const u32 subs =
                read_menu_items(b, m.items[i].sub, m.subs, menu_layout::kMaxSubItems);
            for (u32 s = 0; s < subs; ++s) {
                if (has_key(m.subs[s])) {
                    pick = MenuPick{m.subs[s].addr, m.subs, subs,
                                    static_cast<u16>(number | (s << 11))};
                    return true;
                }
            }
        }
    }
    return false;
}

// Left Amiga with M or N: the keys that change the screen in front, which
// are Intuition's, whatever window is active.
bool Intuition::is_screen_key(u16 code, u16 qualifier) {
    constexpr u16 kKeyN = 0x36;
    constexpr u16 kKeyM = 0x37;
    const u16 key = static_cast<u16>(code & ~IECODE_UP_PREFIX);
    return (qualifier & IEQUALIFIER_LCOMMAND) != 0 && (key == kKeyM || key == kKeyN);
}

bool Intuition::is_command_key(u16 code, u16 qualifier) {
    MenuPick pick;
    return is_screen_key(code, qualifier) || find_command(code, qualifier, pick);
}

// Whether the key event is the menus': a command key's press, which picks its
// item, the repeats of that press, which pick nothing, and its release.
bool Intuition::take_command_key(u16 code, u16 qualifier) {
    const u16 key = static_cast<u16>(code & ~IECODE_UP_PREFIX);
    const bool repeat = (qualifier & IEQUALIFIER_REPEAT) != 0;
    if (is_screen_key(code, qualifier)) {
        if ((code & IECODE_UP_PREFIX) == 0 && !repeat) {
            constexpr u16 kKeyM = 0x37;
            // M sends the screen in front to the back, N brings the
            // Workbench screen forward.
            if (key == kKeyM) {
                screen_to_back_now(front_);
            } else if (default_screen_ != 0) {
                screen_to_front_now(default_screen_);
            }
        }
        return true;
    }
    if ((code & IECODE_UP_PREFIX) != 0 || (repeat && key == command_down_)) {
        const bool ours = key == command_down_;
        if (!repeat && ours) {
            command_down_ = kNoCommandKey;
        }
        return ours;
    }
    MenuPick pick;
    if (!find_command(code, qualifier, pick)) {
        if (key == command_down_) {
            command_down_ = kNoCommandKey;
        }
        return false;
    }
    command_down_ = key;
    if (!repeat) {
        Bus b(*machine_);
        pick_item(b, active_window_, pick, qualifier);
    }
    return true;
}

void Intuition::draw_menu_overlay(Bus& b, raster::Bitmap& bitmap, const Rect& clip) {
    const ScreenRecord* srec = find_screen_record(menu_.screen);
    if (srec == nullptr) {
        return;
    }
    chrome::MenuChrome m{};
    m.width = static_cast<i32>(srec->width);
    m.titles = menu_.titles;
    m.title_rects = menu_.geometry.title;
    m.title_count = menu_.title_count;
    m.selected_title = menu_.title < menu_.title_count ? static_cast<i32>(menu_.title) : -1;
    m.box = menu_.item_count != 0 ? menu_.geometry.box : menu_layout::empty_rect();
    m.items = menu_.items;
    m.item_rects = menu_.geometry.item;
    m.item_count = menu_.item_count;
    m.selected_item = menu_.item;
    m.sub_box = menu_.sub_count != 0 ? menu_.geometry.sub_box : menu_layout::empty_rect();
    m.sub_items = menu_.subs;
    m.sub_item_rects = menu_.geometry.sub_item;
    m.sub_item_count = menu_.sub_count;
    m.selected_sub = menu_.sub;
    m.depth = srec->depth;
    if (chrome::skin_for_depth(srec->depth) != chrome::Skin::Classic) {
        m.strong_shade = srec->strong_shade;
        m.light_shade = srec->light_shade;
    }
    m.bar_height = srec->metrics.bar_height();
    m.metrics = window_metrics(menu_.window);
    m.bitmap_addr = srec->shown;
    m.pens = screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth));
    chrome::draw_menu(*graphics_, b, bitmap, clip, m);
}

void Intuition::pointer_event(i32 x, i32 y, u8 buttons, u8 pressed, u8 released, bool moved) {
    InputItem item;
    item.kind = InputItem::Kind::Pointer;
    item.x = x;
    item.y = y;
    item.buttons = buttons;
    item.pressed = pressed;
    item.released = released;
    item.moved = moved;
    item.qualifier = qualifier_;
    queue_input(item);
}

void Intuition::raw_key(u16 code, u16 qualifier) {
    InputItem item;
    item.kind = InputItem::Kind::RawKey;
    item.code = code;
    item.qualifier = qualifier;
    queue_input(item);
}

void Intuition::string_key(u8 byte) {
    InputItem item;
    item.kind = InputItem::Kind::StringKey;
    item.code = byte;
    queue_input(item);
}

void Intuition::wheel_event(i32 steps) {
    InputItem item;
    item.kind = InputItem::Kind::Wheel;
    item.steps = steps;
    queue_input(item);
}

// A move that only moves takes the place of one queued before it with the
// same buttons: the pointer's place is what counts. A tick waits for none
// while the input is busy or one is queued already.
void Intuition::queue_input(const InputItem& item) {
    using Kind = InputItem::Kind;
    const bool only_moves = item.kind == Kind::Pointer && item.pressed == 0 && item.released == 0;
    if (item.kind == Kind::Tick) {
        if (input_depth_ != 0) {
            return;
        }
        for (u32 i = 0; i < input_count_; ++i) {
            if (input_queue_[(input_head_ + i) % kInputQueue].kind == Kind::Tick) {
                return;
            }
        }
    }
    InputItem* last =
        input_count_ != 0 ? &input_queue_[(input_head_ + input_count_ - 1) % kInputQueue] : nullptr;
    if (only_moves && last != nullptr && last->kind == Kind::Pointer && last->pressed == 0 &&
        last->released == 0 && last->buttons == item.buttons) {
        *last = item;
    } else if (input_count_ == kInputQueue) {
        if (!input_lost_logged_) {
            input_lost_logged_ = true;
            LogLine().text("intuition: input lost, the queue is full").send();
        }
        return;
    } else {
        input_queue_[(input_head_ + input_count_) % kInputQueue] = item;
        ++input_count_;
    }
    if (input_task_ != 0) {
        exec_->signal_task(input_task_, 1u << kInputSignal);
        return;
    }
    run_input();
}

void Intuition::run_input() {
    if (input_depth_ != 0) {
        return;
    }
    ++input_depth_;
    for (;;) {
        // Menus that another task closed are let go of before the changes
        // that waited for them to close.
        unlock_menus();
        run_changes();
        if (input_count_ == 0 || !ready_for_input(input_queue_[input_head_])) {
            break;
        }
        const InputItem item = input_queue_[input_head_];
        input_head_ = (input_head_ + 1) % kInputQueue;
        --input_count_;
        if (on_input_task()) {
            // Nothing of an event before stays on the task's stack.
            machine_->cpu.a[7] = input_stack_top_;
        }
        take_input(item);
    }
    flush_held();
    arm_release_wake();
    --input_depth_;
}

bool Intuition::on_input_task() const {
    return input_task_ != 0 && exec_ != nullptr && exec_->this_task() == input_task_;
}

// Where it may wait, input waits for IntuitionBase's lock alone, which
// LockIBase holds it up with, and then for what each event needs. Code that
// cannot wait, such as a poll, which runs on whatever task it interrupted,
// takes an event only while nobody holds any lock its screen's input may
// need: for the pointer the screen it goes to, for the rest the screen
// that has the input.
bool Intuition::ready_for_input(const InputItem& item) {
    if (exec_ == nullptr || ibase_lock_ == 0) {
        return true;
    }
    LockSet locks(*exec_);
    if (exec_->may_wait()) {
        locks.add(ibase_lock_);
        return locks.acquire();
    }
    const u32 screen = item.kind == InputItem::Kind::Pointer ? pointer_screen(item.y)
                       : has_screen(input_screen_)            ? input_screen_
                                                              : front_;
    screen_locks(locks, screen);
    return locks.all_free();
}

void Intuition::screen_locks(LockSet& locks, u32 screen) const {
    locks.add(ibase_lock_);
    const ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr) {
        return;
    }
    locks.add(screen + ndk::sc_LayerInfo + ndk::li_Lock);
    locks.add(graphics_->bitmap_lock(screen + ndk::sc_BitMap));
    u32 window = srec->first_window;
    for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
        const WindowRecord* rec = find_window_record(window);
        if (rec == nullptr) {
            return;
        }
        window_locks(locks, window);
        window = rec->next_window;
    }
}

void Intuition::window_locks(LockSet& locks, u32 window) const {
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    for (const u32 layer : {rec->layer, rec->inner_layer}) {
        if (layer != 0) {
            locks.add(layer + ndk::ly_Lock);
        }
    }
    locks.add(graphics_->bitmap_lock(rec->bitmap));
}

void Intuition::opening_locks(LockSet& locks, u32 screen, u32 flags) const {
    screen_locks(locks, screen);
    if ((flags & ndk::WFLG_ACTIVATE) != 0) {
        window_locks(locks, active_window_);
    }
}

void Intuition::closing_locks(LockSet& locks, u32 screen) const {
    screen_locks(locks, screen);
    if (screen == public_screen()) {
        locks.add(pub_list_lock_);
    }
}

bool Intuition::take_screen(LockSet& locks, u32 screen, LockWait wait) {
    return take_locks(*exec_, locks, input_wait(wait),
                      [&](LockSet& set) { screen_locks(set, screen); });
}

bool Intuition::take_window(LockSet& locks, u32 window) {
    return take_locks(*exec_, locks, input_wait(LockWait::Block),
                      [&](LockSet& set) { window_locks(set, window); });
}

bool Intuition::must_follow(const Change& later, const Change& earlier) const {
    if (later.target == earlier.target) {
        return true;
    }
    const auto screen_depth = [](const Change& c) {
        return c.kind == Change::Kind::ScreenToFront || c.kind == Change::Kind::ScreenToBack ||
               c.kind == Change::Kind::ScreenMove || c.kind == Change::Kind::ScreenMoveBy;
    };
    if (screen_depth(later)) {
        return screen_depth(earlier);
    }
    const auto window_depth = [](const Change& c) {
        return c.kind == Change::Kind::WindowToFront || c.kind == Change::Kind::WindowToBack;
    };
    if (!window_depth(later) || !window_depth(earlier)) {
        return false;
    }
    const WindowRecord* one = find_window_record(later.target);
    const WindowRecord* other = find_window_record(earlier.target);
    return one != nullptr && other != nullptr && one->screen == other->screen;
}

bool Intuition::follows_one_being_made(const Change& change) const {
    const u32 task = exec_->this_task();
    return std::any_of(making_.begin(), making_.end(), [&](const Making& m) {
        return m.task != task && must_follow(change, m.change);
    });
}

void Intuition::ask_change(const Change& change) {
    // One a change makes for its own target goes at once, as part of it.
    const u32 task = exec_->this_task();
    const bool within = change.target == running_change_ && running_change_ != 0 &&
                        task == running_task_;
    const bool in_turn =
        within || (std::none_of(changes_.begin(), changes_.end(),
                                [&](const Change& c) { return must_follow(change, c); }) &&
                   !follows_one_being_made(change));
    if (in_turn) {
        making_.push_back(Making{change, task});
        const bool made = make_change(
            change, input_wait(on_input_task() ? LockWait::Block : LockWait::Attempt));
        // What making it had made in turn is done: the task's last is this one.
        const auto own = std::find_if(making_.rbegin(), making_.rend(),
                                      [task](const Making& m) { return m.task == task; });
        if (own != making_.rend()) {
            making_.erase(std::next(own).base());
        }
        if (made) {
            return;
        }
    }
    ask_later(change);
}

void Intuition::ask_later(const Change& change) {
    if (change.kind == Change::Kind::PaletteMoved &&
        std::any_of(changes_.begin(), changes_.end(), [&](const Change& c) {
            return c.kind == Change::Kind::PaletteMoved && c.target == change.target;
        })) {
        return;
    }
    changes_.push_back(change);
    changes_.back().serial = ++change_serial_;
    wake_input();
}

void Intuition::drop_changes(u32 target) {
    std::erase_if(changes_, [target](const Change& c) { return c.target == target; });
}

void Intuition::wake_input() {
    arm_release_wake();
    if (input_task_ != 0 && !on_input_task()) {
        exec_->signal_task(input_task_, 1u << kInputSignal);
    }
}

void Intuition::arm_release_wake() {
    if (input_task_ == 0) {
        return;
    }
    const bool waiting =
        !changes_.empty() || screen_records_.find_if([](const ScreenRecord& srec) {
                                 return srec.held.x1 >= srec.held.x0;
                             }) != nullptr;
    exec_->wake_on_release(waiting ? input_task_ : 0, 1u << kInputSignal);
}

// The changes left for later, each after those it must follow. The input task
// waits for their locks; elsewhere a change is made only while nobody holds
// any of them, as the holder may be working on what it would change.
void Intuition::run_changes() {
    if (running_changes_ || changes_.empty()) {
        return;
    }
    running_changes_ = true;
    const LockWait wait =
        on_input_task() && !menu_locked_ ? LockWait::Block : LockWait::WhenFree;
    std::vector<Change> held_back;
    u32 tried = 0;
    for (;;) {
        // Making a change may leave others and drop some, so the next one is
        // looked for each time.
        const auto next = std::find_if(changes_.begin(), changes_.end(),
                                       [tried](const Change& c) { return c.serial > tried; });
        if (next == changes_.end()) {
            break;
        }
        const Change change = *next;
        tried = change.serial;
        if (std::any_of(held_back.begin(), held_back.end(),
                        [&](const Change& c) { return must_follow(change, c); }) ||
            follows_one_being_made(change)) {
            held_back.push_back(change);
            continue;
        }
        const u32 outer_change = running_change_;
        const u32 outer_task = running_task_;
        running_change_ = change.target;
        running_task_ = exec_->this_task();
        const bool made = make_change(change, wait);
        running_change_ = outer_change;
        running_task_ = outer_task;
        if (made) {
            std::erase_if(changes_,
                          [&](const Change& c) { return c.serial == change.serial; });
        } else {
            held_back.push_back(change);
        }
    }
    running_changes_ = false;
}

bool Intuition::make_change(const Change& change, LockWait wait) {
    LockSet locks(*exec_);
    const u32 target = change.target;
    switch (change.kind) {
    case Change::Kind::MoveBy:
    case Change::Kind::MoveTo:
    case Change::Kind::SizeBy:
    case Change::Kind::SizeTo:
    case Change::Kind::Box:
    case Change::Kind::Zip:
    case Change::Kind::WindowToFront:
    case Change::Kind::WindowToBack: {
        const WindowRecord* rec = window_open(target) ? find_window_record(target) : nullptr;
        if (rec == nullptr) {
            return true;
        }
        if (!take_screen(locks, rec->screen, wait)) {
            return false;
        }
        break;
    }
    case Change::Kind::ScreenToFront:
    case Change::Kind::ScreenToBack:
    case Change::Kind::ScreenMove:
    case Change::Kind::ScreenMoveBy:
        if (!take_locks(*exec_, locks, wait,
                        [&](LockSet& set) { set.add(ibase_lock_); })) {
            return false;
        }
        break;
    case Change::Kind::Activate:
        // ActiveWindow changes under IntuitionBase's lock, the two title bars
        // under their windows'.
        if (!take_locks(*exec_, locks, wait, [&](LockSet& set) {
                set.add(ibase_lock_);
                window_locks(set, active_window_);
                window_locks(set, target);
            })) {
            return false;
        }
        // A newer one may have been asked for while this one waited.
        if (change.activation != activations_) {
            return true;
        }
        break;
    case Change::Kind::CloseWindow: {
        const WindowRecord* rec = find_window_record(target);
        if (rec == nullptr || !rec->closing) {
            return true;
        }
        if (!take_screen(locks, rec->screen, wait)) {
            return false;
        }
        break;
    }
    case Change::Kind::CloseScreen:
        // All that the close takes, at once: it waits for none while it
        // holds the others for good, and stays queued without them.
        if (has_screen(target) &&
            !take_locks(*exec_, locks, wait,
                        [&](LockSet& set) { closing_locks(set, target); })) {
            return false;
        }
        break;
    case Change::Kind::RefreshFrame:
    case Change::Kind::RefreshGadgets:
    case Change::Kind::EndRequest:
        if (!take_locks(*exec_, locks, wait,
                        [&](LockSet& set) { window_locks(set, target); })) {
            return false;
        }
        break;
    case Change::Kind::PublicList:
        if (!take_locks(*exec_, locks, wait,
                        [&](LockSet& set) { set.add(pub_list_lock_); })) {
            return false;
        }
        break;
    case Change::Kind::RedrawScreen:
        if (!take_locks(*exec_, locks, input_wait(wait), [&](LockSet& set) {
                screen_locks(set, target);
                const ScreenRecord* srec = find_screen_record(target);
                if (srec != nullptr && graphics_ != nullptr) {
                    set.add(graphics_->bitmap_lock(srec->backdrop_bitmap));
                }
            })) {
            return false;
        }
        break;
    case Change::Kind::Retheme:
        if (!take_locks(*exec_, locks, input_wait(wait), [&](LockSet& set) {
                set.add(ibase_lock_);
                for (const ScreenRecord& srec : screen_records_) {
                    screen_locks(set, srec.addr);
                    if (graphics_ != nullptr && srec.backdrop_bitmap != 0) {
                        set.add(graphics_->bitmap_lock(srec.backdrop_bitmap));
                    }
                }
            })) {
            return false;
        }
        break;
    case Change::Kind::PaletteMoved:
        if (!take_locks(*exec_, locks, input_wait(wait),
                        [&](LockSet& set) { screen_locks(set, target); })) {
            return false;
        }
        break;
    }
    // What a program wrote into the screen's bitmap stays with the window
    // it shows in, wherever that goes.
    switch (change.kind) {
    case Change::Kind::MoveBy:
    case Change::Kind::MoveTo:
    case Change::Kind::SizeBy:
    case Change::Kind::SizeTo:
    case Change::Kind::Box:
    case Change::Kind::Zip:
    case Change::Kind::WindowToFront:
    case Change::Kind::WindowToBack:
    case Change::Kind::CloseWindow: {
        const WindowRecord* rec = find_window_record(target);
        if (rec != nullptr) {
            adopt_screen_writes(rec->screen);
        }
        break;
    }
    default:
        break;
    }
    switch (change.kind) {
    case Change::Kind::MoveBy:
        offset_window_box_now(target, change.left, change.top, 0, 0);
        break;
    case Change::Kind::MoveTo:
        move_window_now(target, change.left, change.top);
        break;
    case Change::Kind::SizeBy:
        offset_window_box_now(target, 0, 0, change.width, change.height);
        break;
    case Change::Kind::SizeTo:
        resize_window(target, change.width, change.height, true);
        break;
    case Change::Kind::Box:
        change_window_box_now(target, change.left, change.top, change.width, change.height);
        break;
    case Change::Kind::Zip:
        zip_window_now(target);
        break;
    case Change::Kind::WindowToFront:
        window_to_front_now(target);
        break;
    case Change::Kind::WindowToBack:
        window_to_back_now(target);
        break;
    case Change::Kind::ScreenToFront:
        screen_to_front_now(target);
        break;
    case Change::Kind::ScreenToBack:
        screen_to_back_now(target);
        break;
    case Change::Kind::ScreenMove:
    case Change::Kind::ScreenMoveBy:
        move_screen_now(target, change.top, change.kind == Change::Kind::ScreenMoveBy);
        break;
    case Change::Kind::Activate:
        activate_window_now(target);
        break;
    case Change::Kind::CloseWindow:
        destroy_window(target);
        break;
    case Change::Kind::CloseScreen: {
        // It stays while windows closed before it are still on it.
        const bool closing = window_records_.find_if([target](const WindowRecord& w) {
                                 return w.screen == target && w.closing;
                             }) != nullptr;
        if (has_screen(target) && !close_screen(target) && closing) {
            return false;
        }
        break;
    }
    case Change::Kind::RefreshFrame:
        refresh_window_frame_now(target);
        redraw_window_bar(target);
        break;
    case Change::Kind::Retheme:
        retheme_now(static_cast<chrome::Theme>(change.theme));
        break;
    case Change::Kind::PaletteMoved:
        palette_moved_now(target);
        break;
    case Change::Kind::RefreshGadgets: {
        Bus b(*machine_);
        const u32 first = window_open(target) ? b.r32(target + ndk::wd_FirstGadget) : 0;
        if (first != 0) {
            begin_batch();
            draw_gadget_list(b, target, first, kMaxGadgets);
            end_batch();
        }
        break;
    }
    case Change::Kind::EndRequest:
        end_request(change.requester, target);
        break;
    case Change::Kind::PublicList:
        visits_changed(target);
        break;
    case Change::Kind::RedrawScreen:
        redraw_workbench_screen_now(target);
        break;
    }
    return true;
}

void Intuition::flush_held() {
    if (batching()) {
        return;
    }
    // Composing may open or close screens: a patch can run on the way.
    std::vector<u32> held;
    for (const ScreenRecord& srec : screen_records_) {
        if (srec.held.x1 >= srec.held.x0) {
            held.push_back(srec.addr);
        }
    }
    for (const u32 screen : held) {
        const ScreenRecord* srec = find_screen_record(screen);
        if (srec != nullptr) {
            compose(screen, srec->held);
        }
    }
}

void Intuition::take_input(const InputItem& item) {
    switch (item.kind) {
    case InputItem::Kind::Pointer:
        qualifier_ = item.qualifier;
        begin_batch();
        route_pointer(item.x, item.y, item.buttons, item.pressed, item.released, item.moved);
        end_batch();
        break;
    case InputItem::Kind::RawKey:
        raw_key_now(item.code, item.qualifier);
        break;
    case InputItem::Kind::StringKey:
        string_key_now(static_cast<u8>(item.code));
        break;
    case InputItem::Kind::Wheel:
        wheel_now(item.steps);
        break;
    case InputItem::Kind::Tick:
        do_tick();
        break;
    }
}

void Intuition::input_task_body(void* ctx) {
    Intuition& in = *static_cast<Intuition*>(ctx);
    for (;;) {
        in.run_input();
        in.exec_->wait_for(1u << kInputSignal, ~u64(0));
        in.machine_->cpu.exit = m68k::ExitReason::None;
    }
}

bool Intuition::start_input_task() {
    if (input_task_ != 0) {
        return true;
    }
    if (exec_ == nullptr || machine_ == nullptr) {
        return false;
    }
    static constexpr char kName[] = "Intuition";
    const u32 block = ndk::TC_SIZE + sizeof kName;
    const u32 task = exec_->alloc_mem(block, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 stack = exec_->alloc_mem(kInputStackBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    Bus b(*machine_);
    bool ok = task != 0 && stack != 0;
    for (u32 i = 0; ok && i < sizeof kName; ++i) {
        b.w8(task + ndk::TC_SIZE + i, static_cast<u8>(kName[i]));
    }
    if (ok) {
        b.w8(task + ndk::LN_TYPE, ndk::NT_TASK);
        b.w8(task + ndk::LN_PRI, static_cast<u8>(kInputPriority));
        b.w32(task + ndk::LN_NAME, task + ndk::TC_SIZE);
        b.w32(task + ndk::TC_SIGALLOC, 0x0000FFFF | (1u << kInputSignal));
        b.w32(task + ndk::TC_SPLOWER, stack);
        b.w32(task + ndk::TC_SPUPPER, stack + kInputStackBytes);
        b.w32(task + ndk::TC_SPREG, stack + kInputStackBytes);
        ok = b.ok();
    }
    if (ok && exec_->spawn_native(task, input_task_body, this, kInputPriority, true) != 0) {
        input_task_ = task;
        input_stack_top_ = stack + kInputStackBytes - 4;
        return true;
    }
    LogLine().text("intuition: cannot start the input task").send();
    if (task != 0) {
        exec_->free_mem(task, block);
    }
    if (stack != 0) {
        exec_->free_mem(stack, kInputStackBytes);
    }
    return false;
}

Intuition::ScreenPoint Intuition::pointer_on(u32 screen) const {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || display_ == nullptr || display_->mode_width == 0 ||
        display_->mode_height == 0) {
        return ScreenPoint{view_x_, view_y_};
    }
    const ViewSize view = view_of(*rec);
    const i32 x = static_cast<i32>(static_cast<i64>(view_x_) * view.width / display_->mode_width);
    const i32 y =
        static_cast<i32>(static_cast<i64>(view_y_) * view.height / display_->mode_height);
    return ScreenPoint{x - rec->left, y - rec->top};
}

// The screen a pointer event at row view_y of the view goes to: the one
// under it, except while something begun on a screen goes on.
u32 Intuition::pointer_screen(i32 view_y) const {
    const bool busy = buttons_ != 0 || menu_.active || drag_ != Drag::None ||
                      custom_.gadget != 0 || pressed_gadget_ != GadgetKind::None;
    return busy && has_screen(input_screen_) ? input_screen_ : screen_at_row(view_y);
}

u32 Intuition::screen_at_row(i32 view_y) const {
    if (display_ == nullptr || view_y < 0) {
        return front_;
    }
    const u32 count = std::min<u32>(display_->shown_count, DisplayState::kMaxShownScreens);
    screen_stack::Stacked stacked[DisplayState::kMaxShownScreens]{};
    for (u32 i = 0; i < count; ++i) {
        stacked[i] = screen_stack::Stacked{display_->shown[i].top,
                                           std::max<u32>(display_->shown[i].view_height, 1)};
    }
    const u32 at = screen_stack::screen_at(stacked, count, static_cast<u32>(view_y),
                                           std::max<u32>(display_->mode_height, 1));
    return at < count ? display_->shown[at].screen : front_;
}

bool Intuition::screen_in_use(u32 screen) const {
    const auto on = [&](u32 window) {
        const WindowRecord* rec = window != 0 ? find_window_record(window) : nullptr;
        return rec != nullptr && rec->screen == screen;
    };
    return (menu_.active && menu_.screen == screen) ||
           (drag_ != Drag::None && (drag_screen_ == screen || on(drag_window_))) ||
           (pressed_gadget_ != GadgetKind::None &&
            (pressed_gadget_screen_ == screen || on(pressed_gadget_window_))) ||
           (custom_.gadget != 0 && on(custom_.window)) || icon_drag_.screen == screen ||
           drag_box_.screen == screen;
}

// A buffer of the screen's own bitmap with SB_SCREEN_BITMAP; of the bitmap
// given, for a screen whose bitmap the program made; otherwise of a new
// bitmap like the shown one, a copy of it with SB_COPY_BITMAP.
u32 Intuition::alloc_screen_buffer(u32 screen, u32 bitmap, u32 flags) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || machine_ == nullptr ||
        rec->buffer_count == ScreenRecord::kMaxBuffers) {
        return 0;
    }
    const raster::AccelGuard accel;
    ScreenRecord::Buffer buffer{};
    if ((flags & ndk::SB_SCREEN_BITMAP) != 0) {
        buffer.bitmap = rec->shown;
    } else if (bitmap != 0) {
        buffer.bitmap = bitmap;
    } else {
        buffer.bitmap = graphics_->alloc_bitmap(rec->width, rec->height, rec->depth,
                                                ndk::BMF_CLEAR | ndk::BMF_DISPLAYABLE,
                                                rec->shown);
        buffer.owned = true;
        // Patched guest code may have closed the screen meanwhile.
        rec = find_screen_record(screen);
        if (rec == nullptr) {
            if (buffer.bitmap != 0) {
                graphics_->free_bitmap(buffer.bitmap);
            }
            return 0;
        }
    }
    if (buffer.bitmap == 0) {
        return 0;
    }
    Bus b(*machine_);
    // The copy goes into a bitmap the program gave too, never into the
    // shown one itself.
    if ((flags & (ndk::SB_SCREEN_BITMAP | ndk::SB_COPY_BITMAP)) == ndk::SB_COPY_BITMAP &&
        buffer.bitmap != rec->shown) {
        raster::Bitmap from{};
        raster::Bitmap to{};
        if (raster::load_bitmap(b, rec->shown, from) &&
            raster::load_bitmap(b, buffer.bitmap, to)) {
            raster::copy_rect(b, from, 0, 0, to, 0, 0, static_cast<i32>(rec->width),
                              static_cast<i32>(rec->height));
            raster::cpu_access(to);
        }
    }
    buffer.dbi = graphics_->alloc_dbuf_info(screen + ndk::sc_ViewPort);
    buffer.sb = buffer.dbi != 0 ? exec_->alloc_mem(ndk::ScreenBuffer_SIZEOF,
                                                   ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR)
                                : 0;
    // The calls above may have run patched guest code: the screen may be
    // closed or full by now, so it is looked up again before the buffer is
    // kept.
    rec = buffer.sb != 0 ? find_screen_record(screen) : nullptr;
    if (rec == nullptr || rec->buffer_count == ScreenRecord::kMaxBuffers) {
        if (buffer.sb != 0) {
            exec_->free_mem(buffer.sb, ndk::ScreenBuffer_SIZEOF);
        }
        graphics_->free_dbuf_info(buffer.dbi);
        if (buffer.owned) {
            graphics_->free_bitmap(buffer.bitmap);
        }
        return 0;
    }
    if ((flags & ndk::SB_SCREEN_BITMAP) != 0) {
        // The bitmap shown now. One a freed buffer left shown becomes this
        // buffer's, so that showing another does not free it.
        buffer.bitmap = rec->shown;
        if (rec->orphan == buffer.bitmap) {
            buffer.owned = true;
            rec->orphan = 0;
        }
    }
    b.w32(buffer.sb + ndk::sb_BitMap, buffer.bitmap);
    b.w32(buffer.sb + ndk::sb_DBufInfo, buffer.dbi);
    rec->buffers[rec->buffer_count++] = buffer;
    return buffer.sb;
}

// What becomes of the bitmap is decided before the calls that free: they
// may run patched guest code, after which rec is not to be trusted. A
// bitmap another buffer of the screen still names becomes that buffer's.
void Intuition::release_buffer(ScreenRecord& rec, const ScreenRecord::Buffer& buffer) {
    u32 to_free = 0;
    if (buffer.owned) {
        ScreenRecord::Buffer* heir = nullptr;
        for (u32 i = 0; i < rec.buffer_count && heir == nullptr; ++i) {
            if (rec.buffers[i].bitmap == buffer.bitmap) {
                heir = &rec.buffers[i];
            }
        }
        if (heir != nullptr) {
            heir->owned = true;
        } else if (buffer.bitmap == rec.shown) {
            rec.orphan = buffer.bitmap;
        } else {
            to_free = buffer.bitmap;
        }
    }
    graphics_->free_dbuf_info(buffer.dbi);
    exec_->free_mem(buffer.sb, ndk::ScreenBuffer_SIZEOF);
    if (to_free != 0) {
        graphics_->free_bitmap(to_free);
    }
}

void Intuition::free_screen_buffer(u32 screen, u32 sb) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || sb == 0) {
        return;
    }
    for (u32 i = 0; i < rec->buffer_count; ++i) {
        if (rec->buffers[i].sb == sb) {
            const ScreenRecord::Buffer buffer = rec->buffers[i];
            rec->buffers[i] = rec->buffers[--rec->buffer_count];
            release_buffer(*rec, buffer);
            return;
        }
    }
}

// Fails while the user works with the screen's menus or gadgets: they are
// drawn into the bitmap shown.
bool Intuition::change_screen_buffer(u32 screen, u32 sb) {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || sb == 0 || screen_in_use(screen)) {
        return false;
    }
    for (u32 i = 0; i < rec->buffer_count; ++i) {
        if (rec->buffers[i].sb == sb) {
            const u32 bitmap = rec->buffers[i].bitmap;
            const u32 dbi = rec->buffers[i].dbi;
            graphics_->change_vp_bitmap(screen + ndk::sc_ViewPort, bitmap, dbi);
            return true;
        }
    }
    return false;
}

// A screen's ViewPort shows another bitmap: the display shows it at once,
// and compose takes it as it finds it.
void Intuition::on_vp_bitmap(void* ctx, u32 vp, u32 bitmap) {
    Intuition& self = *static_cast<Intuition*>(ctx);
    ScreenRecord* rec = self.screen_records_.find_if(
        [vp](const ScreenRecord& r) { return r.addr + ndk::sc_ViewPort == vp; });
    if (rec == nullptr || bitmap == rec->shown) {
        return;
    }
    rec->shown = bitmap;
    rec->retake = true;
    // The orphan no longer shown leaves the record before anything else
    // runs.
    const u32 orphan = rec->orphan != bitmap ? rec->orphan : 0;
    if (orphan != 0) {
        rec->orphan = 0;
    }
    self.publish_view();
    self.refresh_screen(rec->addr);
    if (orphan != 0) {
        self.graphics_->free_bitmap(orphan);
    }
}

void Intuition::route_pointer(i32 view_x, i32 view_y, u8 buttons, u8 pressed, u8 released,
                              bool moved) {
    view_x_ = view_x;
    view_y_ = view_y;
    // The screen under the pointer takes it, except while something begun
    // on a screen goes on: a button held, a menu, a drag or a gadget.
    input_screen_ = pointer_screen(view_y);
    const ScreenPoint at = pointer_on(input_screen_);
    const i32 x = at.x;
    const i32 y = at.y;
    mouse_x_ = x;
    mouse_y_ = y;
    buttons_ = buttons;
    if (input_screen_ == 0) {
        return;
    }
    write_mouse_position();
    Bus b(*machine_);
    // An active BOOPSI gadget owns the pointer until it lets go.
    if (custom_.gadget != 0) {
        if (!window_open(custom_.window)) {
            drop_custom_gadget();
        } else {
            // A move while the left button is down, or in the report that
            // lets it go, carries the button in its qualifier.
            if (moved) {
                const bool held = ((buttons | released) & kMouseLeft) != 0;
                custom_input(b, x, y, IECODE_NOBUTTON, held ? IEQUALIFIER_LEFTBUTTON : 0,
                             IECLASS_RAWMOUSE);
            }
            // The right button goes to it as well: pressed, it takes back
            // what the left one began.
            const u32 held = ((buttons & kMouseLeft) != 0 ? IEQUALIFIER_LEFTBUTTON : 0) |
                             ((buttons & kMouseRight) != 0 ? IEQUALIFIER_RBUTTON : 0);
            // A gadget that stays active once the button is up, as a string
            // gadget does, gets the next press too. Ending with GMR_REUSE,
            // it leaves the press to do what it does without it: the right
            // one opens the menus.
            bool reuse = false;
            if (custom_.gadget != 0 && (pressed & kMouseRight) != 0) {
                const u32 result = custom_input(b, x, y, IECODE_RBUTTON, held, IECLASS_RAWMOUSE);
                reuse = (result & ndk::GMR_REUSE) != 0 && custom_.gadget == 0;
            }
            if (custom_.gadget != 0 && (released & kMouseRight) != 0) {
                custom_input(b, x, y, IECODE_RBUTTON | IECODE_UP_PREFIX, held,
                             IECLASS_RAWMOUSE);
            }
            if (custom_.gadget != 0 && (pressed & kMouseLeft) != 0) {
                const u32 result = custom_input(b, x, y, IECODE_LBUTTON,
                                                held | IEQUALIFIER_LEFTBUTTON, IECLASS_RAWMOUSE);
                reuse = (result & ndk::GMR_REUSE) != 0 && custom_.gadget == 0;
            }
            if (!reuse) {
                if (custom_.gadget != 0 && (released & kMouseLeft) != 0) {
                    custom_input(b, x, y, IECODE_LBUTTON | IECODE_UP_PREFIX, 0,
                                 IECLASS_RAWMOUSE);
                }
                return;
            }
        }
    }
    // A drag owns the pointer: the window follows it and gets no mouse
    // messages until the left button is released.
    const bool dragging = drag_ != Drag::None;
    if (dragging && moved) {
        drag_to(x, y);
    }
    const u32 hit = window_at(x, y);
    bool left_press_consumed = false;
    bool left_release_consumed = false;
    if (dragging && (released & kMouseLeft) != 0) {
        end_drag();
        left_release_consumed = true;
    }

    if ((pressed & kMouseLeft) != 0) {
        // A press that follows a lost release leaves no bar button down.
        light_bar_button(false);
        pressed_gadget_screen_ = 0;
        // A press anywhere but on it ends the editing of a string gadget.
        if (string_.gadget != 0) {
            const u32 editing = string_.gadget;
            const WindowView sw = load_window(b, string_.window);
            if (!sw.ok || hit != string_.window ||
                !in_rect(resolve_gadget_box(b, sw, editing), x - sw.left, y - sw.top)) {
                end_string(false, 0);
            }
        }
        if (hit != 0) {
            activate_window(hit);
            const WindowView w = load_window(b, hit);
            if (w.ok) {
                const bool bordered = (w.flags & ndk::WFLG_BORDERLESS) == 0;
                const chrome::Metrics& bar = window_metrics(hit);
                if (bordered && (w.flags & ndk::WFLG_CLOSEGADGET) != 0 &&
                    in_rect(close_box_rect(w.left, w.top, bar), x, y)) {
                    pressed_gadget_window_ = hit;
                    pressed_gadget_ = GadgetKind::Close;
                    light_bar_button(true);
                    left_press_consumed = true;
                } else if (bordered && (w.flags & ndk::WFLG_DEPTHGADGET) != 0 &&
                           in_rect(depth_box_rect(w.left, w.top, w.width, bar), x, y)) {
                    pressed_gadget_window_ = hit;
                    pressed_gadget_ = GadgetKind::Depth;
                    light_bar_button(true);
                    left_press_consumed = true;
                } else if (bordered && (w.flags & ndk::WFLG_HASZOOM) != 0 &&
                           in_rect(zoom_box_rect(w.left, w.top, w.width, w.flags, bar), x, y)) {
                    pressed_gadget_window_ = hit;
                    pressed_gadget_ = GadgetKind::Zoom;
                    light_bar_button(true);
                    left_press_consumed = true;
                } else if (!dragging && blocked(hit)) {
                    hit_requester_gadget(b, hit, x, y);
                    left_press_consumed = true;
                } else if (!dragging && hit_string_gadget(b, hit, x, y)) {
                    left_press_consumed = true;
                } else if (!dragging && hit_custom_gadget(b, hit, x, y)) {
                    left_press_consumed = true;
                } else if (!dragging && hit_bool_gadget(b, hit, x, y)) {
                    left_press_consumed = true;
                } else if (!dragging && hit_prop_gadget(b, hit, x, y)) {
                    left_press_consumed = true;
                } else if (bordered && !dragging && start_drag(hit, x, y)) {
                    left_press_consumed = true;
                }
            }
        } else {
            const ScreenRecord* srec = find_screen_record(input_screen_);
            if (srec != nullptr && !srec->quiet &&
                in_rect(screen_depth_box_rect(static_cast<i32>(srec->width), srec->metrics), x,
                        y)) {
                pressed_gadget_window_ = 0;
                pressed_gadget_screen_ = input_screen_;
                pressed_gadget_ = GadgetKind::ScreenDepth;
                light_bar_button(true);
                left_press_consumed = true;
            } else if (srec != nullptr && srec->draggable && !srec->quiet && !dragging && y >= 0 &&
                       y <= srec->metrics.bar_height()) {
                drag_ = Drag::Screen;
                drag_screen_ = input_screen_;
                grab_y_ = y;
                left_press_consumed = true;
            }
        }
        if (!left_press_consumed) {
            pressed_gadget_window_ = 0;
            pressed_gadget_ = GadgetKind::None;
        }
    }

    // A held bar button shows pressed only while the pointer is over it.
    if (pressed_gadget_ == GadgetKind::ScreenDepth) {
        const ScreenRecord* srec = find_screen_record(pressed_gadget_screen_);
        const bool over =
            srec != nullptr && pressed_gadget_screen_ == input_screen_ && hit == 0 &&
            in_rect(screen_depth_box_rect(static_cast<i32>(srec->width), srec->metrics), x, y);
        light_bar_button(over && (released & kMouseLeft) == 0);
    } else if (pressed_gadget_ == GadgetKind::Close || pressed_gadget_ == GadgetKind::Depth ||
               pressed_gadget_ == GadgetKind::Zoom) {
        bool over = false;
        if (hit == pressed_gadget_window_) {
            const WindowView w = load_window(b, hit);
            const chrome::Metrics& bar = window_metrics(hit);
            const Rect box = pressed_gadget_ == GadgetKind::Close
                                 ? close_box_rect(w.left, w.top, bar)
                             : pressed_gadget_ == GadgetKind::Zoom
                                 ? zoom_box_rect(w.left, w.top, w.width, w.flags, bar)
                                 : depth_box_rect(w.left, w.top, w.width, bar);
            over = w.ok && in_rect(box, x, y);
        }
        light_bar_button(over && (released & kMouseLeft) == 0);
    }

    if ((released & kMouseLeft) != 0 && pressed_gadget_ != GadgetKind::None) {
        const u32 gad_window = pressed_gadget_window_;
        const u32 gad_screen = pressed_gadget_screen_;
        const GadgetKind gad_kind = pressed_gadget_;
        pressed_gadget_window_ = 0;
        pressed_gadget_screen_ = 0;
        pressed_gadget_ = GadgetKind::None;
        left_release_consumed = true;
        if (gad_kind == GadgetKind::ScreenDepth) {
            const ScreenRecord* srec = find_screen_record(gad_screen);
            if (srec != nullptr && gad_screen == input_screen_ && hit == 0 &&
                in_rect(screen_depth_box_rect(static_cast<i32>(srec->width), srec->metrics), x,
                        y)) {
                if (gad_screen == front_) {
                    screen_to_back_now(gad_screen);
                } else {
                    screen_to_front_now(gad_screen);
                }
            }
        } else if (gad_kind == GadgetKind::Bool) {
            release_bool_gadget(b, gad_window, x, y);
        } else if (gad_kind == GadgetKind::Requester) {
            release_requester_gadget(b, gad_window, x, y);
        } else if (gad_window != 0 && hit == gad_window && gad_kind != GadgetKind::Prop) {
            const WindowView w = load_window(b, gad_window);
            if (w.ok && (w.flags & ndk::WFLG_BORDERLESS) == 0) {
                const chrome::Metrics& bar = window_metrics(gad_window);
                if (gad_kind == GadgetKind::Close && (w.flags & ndk::WFLG_CLOSEGADGET) != 0 &&
                    in_rect(close_box_rect(w.left, w.top, bar), x, y)) {
                    post_intuimessage(gad_window, ndk::IDCMP_CLOSEWINDOW, 0);
                    const WindowRecord* rec = find_window_record(gad_window);
                    if (rec != nullptr && rec->close_hook != nullptr) {
                        rec->close_hook(rec->close_ctx, gad_window);
                    }
                } else if (gad_kind == GadgetKind::Depth &&
                           (w.flags & ndk::WFLG_DEPTHGADGET) != 0 &&
                           in_rect(depth_box_rect(w.left, w.top, w.width, bar), x, y)) {
                    const WindowRecord* wrec = find_window_record(gad_window);
                    const ScreenRecord* srec =
                        wrec != nullptr ? find_screen_record(wrec->screen) : nullptr;
                    if (srec != nullptr && srec->first_window == gad_window) {
                        window_to_back(gad_window);
                    } else {
                        window_to_front(gad_window);
                    }
                } else if (gad_kind == GadgetKind::Zoom && (w.flags & ndk::WFLG_HASZOOM) != 0 &&
                           in_rect(zoom_box_rect(w.left, w.top, w.width, w.flags, bar), x, y)) {
                    zip_window(gad_window);
                }
            }
        }
    }

    bool menu_right = false;
    if ((pressed & kMouseRight) != 0 && !menu_.active && menu_strip_ready(b)) {
        menu_right = enter_menu_mode(b, x, y);
    }
    if (menu_.active) {
        menu_right = true;
        if ((released & kMouseRight) != 0) {
            release_menu(b, x, y);
        } else if (moved) {
            hover_menu(b, x, y);
        }
    }

    if (active_window_ != 0) {
        if ((pressed & kMouseLeft) != 0 && !left_press_consumed) {
            post_mouse_button(ndk::SELECTDOWN);
        }
        if ((released & kMouseLeft) != 0 && !left_release_consumed) {
            post_mouse_button(ndk::SELECTUP);
        }
        if ((pressed & kMouseRight) != 0 && !menu_right) {
            post_mouse_button(ndk::MENUDOWN);
        }
        if ((released & kMouseRight) != 0 && !menu_right) {
            post_mouse_button(ndk::MENUUP);
        }
        if ((pressed & kMouseMiddle) != 0) {
            post_mouse_button(ndk::MIDDLEDOWN);
        }
        if ((released & kMouseMiddle) != 0) {
            post_mouse_button(ndk::MIDDLEUP);
        }
    }

    if (moved && !dragging && !menu_right && active_window_ != 0) {
        const WindowView w = load_window(b, active_window_);
        if (w.ok && (w.flags & ndk::WFLG_REPORTMOUSE) != 0) {
            post_intuimessage(active_window_, ndk::IDCMP_MOUSEMOVE, 0);
        }
    }
}

void Intuition::place_layers(Bus& b, const WindowRecord& rec) {
    const auto put = [&](u32 at, i32 value) { b.w16(at, static_cast<u32>(value)); };
    put(rec.layer + ndk::ly_MinX, rec.left);
    put(rec.layer + ndk::ly_MinY, rec.top);
    put(rec.layer + ndk::ly_MaxX, rec.left + rec.width - 1);
    put(rec.layer + ndk::ly_MaxY, rec.top + rec.height - 1);
    const i32 border_left = b.r8(rec.addr + ndk::wd_BorderLeft);
    const i32 border_top = b.r8(rec.addr + ndk::wd_BorderTop);
    const i32 border_right = b.r8(rec.addr + ndk::wd_BorderRight);
    const i32 border_bottom = b.r8(rec.addr + ndk::wd_BorderBottom);
    const i32 inner_w = std::max(0, rec.width - border_left - border_right);
    const i32 inner_h = std::max(0, rec.height - border_top - border_bottom);
    put(rec.addr + ndk::wd_GZZWidth, inner_w);
    put(rec.addr + ndk::wd_GZZHeight, inner_h);
    if (rec.inner_layer != 0) {
        put(rec.inner_layer + ndk::ly_MinX, rec.left + border_left);
        put(rec.inner_layer + ndk::ly_MinY, rec.top + border_top);
        put(rec.inner_layer + ndk::ly_MaxX, rec.left + border_left + inner_w - 1);
        put(rec.inner_layer + ndk::ly_MaxY, rec.top + border_top + inner_h - 1);
    }
}

void Intuition::write_mouse_position() {
    if (machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    if (base_ != 0) {
        b.w16(base_ + kMouseYAt, static_cast<u32>(view_y_));
        b.w16(base_ + kMouseXAt, static_cast<u32>(view_x_));
    }
    for (const ScreenRecord& srec : screen_records_) {
        const ScreenPoint at = pointer_on(srec.addr);
        b.w16(srec.addr + ndk::sc_MouseY, static_cast<u32>(at.y));
        b.w16(srec.addr + ndk::sc_MouseX, static_cast<u32>(at.x));
        // Every window follows the pointer, active or not, as programs
        // that watch it from a window in the back expect.
        u32 window = srec.first_window;
        for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
            const WindowRecord* rec = find_window_record(window);
            if (rec == nullptr) {
                break;
            }
            const i32 x = at.x - rec->left;
            const i32 y = at.y - rec->top;
            const bool gzz = rec->inner_layer != 0;
            b.w16(window + ndk::wd_MouseY, static_cast<u32>(y));
            b.w16(window + ndk::wd_MouseX, static_cast<u32>(x));
            b.w16(window + ndk::wd_GZZMouseX,
                  static_cast<u32>(gzz ? x - b.r8(window + ndk::wd_BorderLeft) : x));
            b.w16(window + ndk::wd_GZZMouseY,
                  static_cast<u32>(gzz ? y - b.r8(window + ndk::wd_BorderTop) : y));
            window = rec->next_window;
        }
    }
}

void Intuition::move_window_to(u32 window, i32 left, i32 top) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::MoveWindow)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
        if (rec != nullptr) {
            const CallResult c = exec_->call_patched(
                s, kMoveWindow, base_,
                args_of<kMoveWindow>(window, left - rec->left, top - rec->top));
            if (c.state != CallState::Refused) {
                return;
            }
        }
    }
    move_window_to_body(window, left, top);
}

// body of: MoveWindow move_window_to
void Intuition::move_window_to_body(u32 window, i32 left, i32 top) {
    ask_change(Change{Change::Kind::MoveTo, window, left, top});
}

void Intuition::move_window_now(u32 window, i32 left, i32 top) {
    if (window == 0) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || !window_open(window)) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    if (srec == nullptr) {
        return;
    }
    const i32 max_left = static_cast<i32>(srec->width) - rec->width;
    const i32 max_top = static_cast<i32>(srec->height) - rec->height;
    left = left > max_left ? max_left : left;
    top = top > max_top ? max_top : top;
    left = left < 0 ? 0 : left;
    top = top < 0 ? 0 : top;
    if (left == rec->left && top == rec->top) {
        return;
    }
    const Rect old = window_damage_rect(srec->depth, rec->left, rec->top, rec->width, rec->height,
                                          rec->flags);
    rec->left = left;
    rec->top = top;
    Bus b(*machine_);
    b.w16(window + ndk::wd_LeftEdge, static_cast<u32>(left));
    b.w16(window + ndk::wd_TopEdge, static_cast<u32>(top));
    place_layers(b, *rec);
    write_mouse_position();
    begin_batch();
    compose(rec->screen, old);
    compose(rec->screen,
            window_damage_rect(srec->depth, left, top, rec->width, rec->height, rec->flags));
    end_batch();
}

void Intuition::size_window_to(u32 window, i32 width, i32 height) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::SizeWindow)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
        if (rec != nullptr) {
            const CallResult c = exec_->call_patched(
                s, kSizeWindow, base_,
                args_of<kSizeWindow>(window, width - rec->width, height - rec->height));
            if (c.state != CallState::Refused) {
                return;
            }
        }
    }
    size_window_to_body(window, width, height);
}

// body of: SizeWindow size_window_to
void Intuition::size_window_to_body(u32 window, i32 width, i32 height) {
    ask_change(Change{Change::Kind::SizeTo, window, 0, 0, width, height});
}

// The window's gadgets laid out again for the size it has now and drawn,
// once a resize that drew them as they were is over.
void Intuition::relayout_window(u32 window) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    const ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (srec == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 first = b.r32(window + ndk::wd_FirstGadget);
    if (!b.ok() || first == 0) {
        return;
    }
    begin_batch();
    layout_gadgets(b, window, first, kMaxGadgets, false);
    draw_gadget_list(b, window, first, kMaxGadgets);
    rec = window_open(window) ? find_window_record(window) : nullptr;
    const ScreenRecord* now = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (rec != nullptr && now != nullptr) {
        compose(rec->screen, window_damage_rect(now->depth, rec->left, rec->top, rec->width,
                                                rec->height, rec->flags));
    }
    end_batch();
}

void Intuition::resize_window(u32 window, i32 width, i32 height, bool layout) {
    if (window == 0) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || !window_open(window)) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    if (srec == nullptr) {
        return;
    }
    const i32 room_w = static_cast<i32>(srec->width) - rec->left;
    const i32 room_h = static_cast<i32>(srec->height) - rec->top;
    const i32 max_w = rec->lim_w < room_w ? rec->lim_w : room_w;
    const i32 max_h = rec->lim_h < room_h ? rec->lim_h : room_h;
    width = width > max_w ? max_w : width;
    height = height > max_h ? max_h : height;
    width = width < rec->min_w ? rec->min_w : width;
    height = height < rec->min_h ? rec->min_h : height;
    if (width == rec->width && height == rec->height) {
        return;
    }
    Bus b(*machine_);
    WindowView w = load_window(b, window);
    if (!w.ok) {
        return;
    }
    const i32 ix0 = static_cast<i32>(w.border_left);
    const i32 iy0 = static_cast<i32>(w.border_top);
    const i32 old_ix1 = rec->width - static_cast<i32>(w.border_right) - 1;
    const i32 old_iy1 = rec->height - static_cast<i32>(w.border_bottom) - 1;
    const i32 new_ix1 = width - static_cast<i32>(w.border_right) - 1;
    const i32 new_iy1 = height - static_cast<i32>(w.border_bottom) - 1;
    const Rect keep{ix0, iy0, old_ix1 < new_ix1 ? old_ix1 : new_ix1,
                    old_iy1 < new_iy1 ? old_iy1 : new_iy1};
    const Rect old = window_damage_rect(srec->depth, rec->left, rec->top, rec->width, rec->height,
                                          rec->flags);

    begin_batch();
    // A super bitmap keeps what the layer showed and shows it again in the
    // new size, past the borders of a GimmeZeroZero window or under the
    // borders of any other.
    const u32 inner_layer = rec->inner_layer;
    const u32 program_layer = inner_layer != 0 ? inner_layer : rec->layer;
    graphics_->sync_super_bitmap(program_layer);
    // The patch on SyncSBitMap may have closed the window.
    rec = window_open(window) ? find_window_record(window) : nullptr;
    srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (rec == nullptr || srec == nullptr) {
        end_batch();
        return;
    }
    rec->width = width;
    rec->height = height;
    b.w16(window + ndk::wd_Width, static_cast<u32>(width));
    b.w16(window + ndk::wd_Height, static_cast<u32>(height));
    place_layers(b, *rec);
    if (inner_layer == 0) {
        graphics_->copy_super_bitmap(program_layer);
    }
    w.width = width;
    w.height = height;
    w.rp = rec->rp;
    {
        const FrameClip frame(b, rec->rp, [&] { return window_open(window); });
        chrome::draw_window_chrome(
            *graphics_, b, rec->rp,
            to_chrome(w, active_window_ == window, held_bar_button(window), window_metrics(window),
                      screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth))),
            &keep);
    }
    if (inner_layer != 0) {
        graphics_->copy_super_bitmap(program_layer);
    }
    if (w.first_gadget != 0) {
        if (layout) {
            layout_gadgets(b, window, w.first_gadget, kMaxGadgets, false);
        }
        draw_gadget_list(b, window, w.first_gadget, kMaxGadgets, false, !layout);
    }
    // A gadget's own drawing code may close the window, and the hook too.
    rec = find_window_record(window);
    if (rec != nullptr && rec->size_hook != nullptr) {
        rec->size_hook(rec->size_ctx, window);
        rec = find_window_record(window);
    }
    if (rec != nullptr && window_open(window)) {
        const ScreenRecord* now = find_screen_record(rec->screen);
        if (now != nullptr) {
            post_newsize(*rec);
            compose(rec->screen, old);
            compose(rec->screen,
                    window_damage_rect(now->depth, rec->left, rec->top, width, height,
                                       rec->flags));
        }
    }
    end_batch();
}

void Intuition::change_window_box(u32 window, i32 left, i32 top, i32 width, i32 height) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ChangeWindowBox)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kChangeWindowBox, base_,
            args_of<kChangeWindowBox>(window, left, top, width, height));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    change_window_box_body(window, left, top, width, height);
}

// body of: ChangeWindowBox change_window_box
void Intuition::change_window_box_body(u32 window, i32 left, i32 top, i32 width, i32 height) {
    ask_change(Change{Change::Kind::Box, window, left, top, width, height});
}

void Intuition::change_window_box_now(u32 window, i32 left, i32 top, i32 width, i32 height) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    const ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (srec == nullptr) {
        return;
    }
    const WindowBox before{rec->left, rec->top, rec->width, rec->height};
    // The box is worked out whole first: move_window_to and size_window_to
    // each keep the window on the screen as it is, so a box that moves and
    // grows at once could be clamped by whichever of them runs first.
    const i32 screen_w = static_cast<i32>(srec->width);
    const i32 screen_h = static_cast<i32>(srec->height);
    width = std::max(rec->min_w, std::min(width, std::min(rec->lim_w, screen_w)));
    height = std::max(rec->min_h, std::min(height, std::min(rec->lim_h, screen_h)));
    left = std::max(0, std::min(left, screen_w - width));
    top = std::max(0, std::min(top, screen_h - height));
    begin_batch();
    // Shrinking before the move and growing after it keeps the window on
    // the screen at every step; the gadgets are laid out once, at the end.
    resize_window(window, std::min(width, before.width), std::min(height, before.height), false);
    move_window_now(window, left, top);
    resize_window(window, width, height, false);
    rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec != nullptr && (rec->width != before.width || rec->height != before.height)) {
        relayout_window(window);
        rec = window_open(window) ? find_window_record(window) : nullptr;
    }
    if (rec != nullptr && (rec->left != before.left || rec->top != before.top ||
                           rec->width != before.width || rec->height != before.height)) {
        post_intuimessage(window, ndk::IDCMP_CHANGEWINDOW, 0);
    }
    end_batch();
}

void Intuition::zip_window(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ZipWindow)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kZipWindow, base_, args_of<kZipWindow>(window)).state !=
            CallState::Refused) {
        return;
    }
    zip_window_body(window);
}

// body of: ZipWindow zip_window
void Intuition::zip_window_body(u32 window) {
    ask_change(Change{Change::Kind::Zip, window});
}

void Intuition::zip_window_now(u32 window) {
    WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr || (rec->flags & ndk::WFLG_HASZOOM) == 0) {
        return;
    }
    const WindowBox here{rec->left, rec->top, rec->width, rec->height};
    const WindowBox there = rec->zoom_box;
    rec->zoom_box = here;
    const bool keeps_place = there.left == -1 && there.top == -1;
    change_window_box(window, keeps_place ? here.left : there.left,
                      keeps_place ? here.top : there.top, there.width, there.height);
}

// body of: MoveWindow move_window
void Intuition::move_window_body(u32 window, i32 dleft, i32 dtop) {
    ask_change(Change{Change::Kind::MoveBy, window, dleft, dtop});
}

// body of: SizeWindow size_window
void Intuition::size_window_body(u32 window, i32 dwidth, i32 dheight) {
    ask_change(Change{Change::Kind::SizeBy, window, 0, 0, dwidth, dheight});
}

// MoveWindow and SizeWindow: the window's box, each of its four values
// changed by the delta.
void Intuition::offset_window_box_now(u32 window, i32 dleft, i32 dtop, i32 dwidth,
                                      i32 dheight) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec != nullptr) {
        change_window_box_now(window, rec->left + dleft, rec->top + dtop, rec->width + dwidth,
                              rec->height + dheight);
    }
}

void Intuition::post_newsize(WindowRecord& rec) {
    if (rec.newsize_pending ||
        (rec.newsize_w == rec.width && rec.newsize_h == rec.height)) {
        return;
    }
    if (post_intuimessage(rec.addr, ndk::IDCMP_NEWSIZE, 0)) {
        rec.newsize_pending = true;
        rec.newsize_w = rec.width;
        rec.newsize_h = rec.height;
    }
}

bool Intuition::start_drag(u32 window, i32 x, i32 y) {
    if (window == 0) {
        return false;
    }
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return false;
    }
    Bus b(*machine_);
    const u32 flags = b.r32(window + ndk::wd_Flags);
    if (!b.ok() || (flags & ndk::WFLG_BORDERLESS) != 0) {
        return false;
    }
    const i32 right = rec->left + rec->width - 1;
    const i32 bottom = rec->top + rec->height - 1;
    if ((flags & ndk::WFLG_SIZEGADGET) != 0 &&
        in_rect(size_box_rect(rec->left, rec->top, rec->width, rec->height, flags), x, y)) {
        drag_ = Drag::Size;
        drag_resized_ = false;
        grab_x_ = right - x;
        grab_y_ = bottom - y;
    } else if ((flags & ndk::WFLG_DRAGBAR) != 0 && x >= rec->left && x <= right &&
               y >= rec->top && y <= rec->top + rec->metrics.bar_height()) {
        drag_ = Drag::Move;
        grab_x_ = x - rec->left;
        grab_y_ = y - rec->top;
    } else {
        return false;
    }
    drag_window_ = window;
    return true;
}

void Intuition::drag_to(i32 x, i32 y) {
    if (drag_ == Drag::Screen) {
        const ScreenRecord* srec = find_screen_record(drag_screen_);
        if (srec == nullptr || display_ == nullptr) {
            drag_ = Drag::None;
            drag_screen_ = 0;
            return;
        }
        const i32 row = static_cast<i32>(static_cast<i64>(view_y_) * view_of(*srec).height /
                                         std::max<u32>(display_->mode_height, 1));
        move_screen(drag_screen_, 0, row - grab_y_ - srec->top);
        return;
    }
    if (drag_ == Drag::Prop) {
        drag_prop(x, y);
        return;
    }
    const WindowRecord* rec = drag_window_ != 0 ? find_window_record(drag_window_) : nullptr;
    if (rec == nullptr) {
        drag_ = Drag::None;
        drag_window_ = 0;
        drag_gadget_ = 0;
        return;
    }
    if (drag_ == Drag::Move) {
        move_window_to(drag_window_, x - grab_x_, y - grab_y_);
    } else if (drag_ == Drag::Size) {
        LockSet locks(*exec_);
        if (!take_screen(locks, rec->screen, LockWait::Block)) {
            return;
        }
        rec = drag_window_ != 0 ? find_window_record(drag_window_) : nullptr;
        if (rec == nullptr || drag_ != Drag::Size) {
            return;
        }
        // Drawn as it goes; laid out once the drag ends.
        const i32 width = rec->width;
        const i32 height = rec->height;
        resize_window(drag_window_, x + grab_x_ - rec->left + 1, y + grab_y_ - rec->top + 1,
                      false);
        const WindowRecord* after = find_window_record(drag_window_);
        drag_resized_ = drag_resized_ || (after != nullptr && (after->width != width ||
                                                               after->height != height));
    }
}

void Intuition::end_drag() {
    if (drag_ == Drag::Screen) {
        drag_ = Drag::None;
        drag_screen_ = 0;
        return;
    }
    if (drag_ == Drag::Prop) {
        end_prop_drag();
        return;
    }
    const u32 window = drag_window_;
    const Drag kind = drag_;
    drag_ = Drag::None;
    drag_window_ = 0;
    drag_gadget_ = 0;
    if (window == 0) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || !window_open(window)) {
        return;
    }
    if (kind == Drag::Size && drag_resized_) {
        drag_resized_ = false;
        relayout_window(window);
        rec = window_open(window) ? find_window_record(window) : nullptr;
        if (rec == nullptr) {
            return;
        }
    }
    if (kind == Drag::Size) {
        post_newsize(*rec);
    }
    post_intuimessage(window, ndk::IDCMP_CHANGEWINDOW, 0);
}

void Intuition::reclaim_owned_by(u32 task, u32 keep_window, u32 keep_screen) {
    reclaim_owned_by(task, &keep_window, keep_window != 0 ? 1u : 0u, keep_screen);
}

void Intuition::reclaim_owned_by(u32 task, const u32* keep_windows, u32 count,
                                 u32 keep_screen) {
    // Run where nothing may wait, as when exec ends a task, windows and
    // screens go only once nobody holds any of their locks.
    const u32 removal = exec_ != nullptr && !exec_->may_wait() ? 1 : 0;
    removing_ += removal;
    std::vector<u32> win_to_close;
    for (u32 window : windows_) {
        const WindowRecord* rec = find_window_record(window);
        if (rec == nullptr || rec->owner != task) {
            continue;
        }
        bool keep = false;
        for (u32 i = 0; i < count && !keep; ++i) {
            keep = keep_windows[i] == window;
        }
        if (!keep) {
            win_to_close.push_back(window);
        }
    }
    for (u32 window : win_to_close) {
        close_window(window);
    }

    std::vector<u32> scr_to_close;
    for (u32 screen : screens_) {
        if (screen == keep_screen) {
            continue;
        }
        const ScreenRecord* rec = find_screen_record(screen);
        if (rec != nullptr && rec->owner == task) {
            scr_to_close.push_back(screen);
        }
    }
    for (u32 screen : scr_to_close) {
        if (close_screen(screen)) {
            continue;
        }
        if (ScreenRecord* rec = find_screen_record(screen); rec != nullptr) {
            // It closes once its visitors, or the windows closing on it and
            // the holders of its locks, are done with it.
            rec->orphaned = true;
            const bool others = window_records_.find_if([screen](const WindowRecord& w) {
                                    return w.screen == screen && !w.closing;
                                }) != nullptr;
            if (!others && visitors(screen) == 0) {
                ask_later(Change{Change::Kind::CloseScreen, screen});
            }
        }
    }
    // A task that opened no screen leaves the screens in the order they are:
    // a program's helper processes end while its own screen is in front.
    if (!scr_to_close.empty() && front_ != keep_screen && has_screen(keep_screen)) {
        screen_to_front(keep_screen);
    }

    for (u32 i = 0; i < count; ++i) {
        if (keep_windows[i] != 0) {
            if (const WindowRecord* krec = find_window_record(keep_windows[i]);
                krec != nullptr && krec->owner == task && krec->user_port != 0) {
                remove_window_messages(krec->user_port, keep_windows[i]);
            }
        }
    }
    // The messages leave the list before they are freed: a patch on FreeMem
    // may send more.
    std::vector<TrackedMessage> owned;
    for (const TrackedMessage& tracked : messages_) {
        if (tracked.owner == task) {
            owned.push_back(tracked);
        }
    }
    std::erase_if(messages_, [&](const TrackedMessage& tracked) { return tracked.owner == task; });
    if (exec_ != nullptr) {
        for (const TrackedMessage& tracked : owned) {
            free_message_update(tracked);
            exec_->free_mem(tracked.message, ndk::IntuiMessage_SIZEOF);
        }
    }

    if (!window_open(active_window_)) {
        active_window_ = 0;
        show_pointer();
    }
    pressed_gadget_window_ = 0;
    pressed_gadget_screen_ = 0;
    pressed_gadget_ = GadgetKind::None;
    bar_button_lit_ = false;
    removing_ -= removal;
}

// As layers.library's rules have it, the layers are taken only together with
// the Layer_Info, all of them or none, and it goes again once they are had.
void Intuition::begin_refresh(u32 window) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        return;
    }
    const u32 info = rec->screen + ndk::sc_LayerInfo + ndk::li_Lock;
    Refresh held{window, exec_->this_task(), {}};
    LockSet locks(*exec_);
    locks.add(info);
    for (const u32 layer : {rec->layer, rec->inner_layer}) {
        if (layer != 0) {
            locks.add(layer + ndk::ly_Lock);
            held.locks.push_back(layer + ndk::ly_Lock);
        }
    }
    if (!locks.obtain() || !window_open(window)) {
        return;
    }
    locks.keep();
    exec_->release_semaphore(info);
    refreshes_.push_back(std::move(held));
}

void Intuition::end_refresh(u32 window) {
    const u32 task = exec_->this_task();
    const auto held =
        std::find_if(refreshes_.rbegin(), refreshes_.rend(), [&](const Refresh& r) {
            return r.window == window && r.task == task;
        });
    if (held == refreshes_.rend()) {
        return;
    }
    const std::vector<u32> locks = held->locks;
    refreshes_.erase(std::next(held).base());
    for (const u32 lock : locks) {
        exec_->release_semaphore(lock);
    }
}

u32 Intuition::public_screen() const {
    return default_screen_ != 0 ? default_screen_ : front_;
}

u32 Intuition::visitors(u32 screen) const {
    u32 count = 0;
    for (const Visit& visit : visits_) {
        count += visit.screen == screen ? visit.count : 0;
    }
    return count;
}

bool Intuition::has_windows(u32 screen) const {
    return window_records_.find_if(
               [screen](const WindowRecord& w) { return w.screen == screen; }) != nullptr;
}

void Intuition::add_visit(u32 screen) {
    const u32 task = exec_->this_task();
    const u32 program = exec_->program_of(task);
    const auto visit = std::find_if(visits_.begin(), visits_.end(), [&](const Visit& v) {
        return v.screen == screen && v.task == task && v.program == program;
    });
    if (visit != visits_.end()) {
        ++visit->count;
    } else {
        visits_.push_back(Visit{screen, task, program, 1});
    }
    visits_changed(screen);
}

// A visit is a count: the caller's own goes first, then any of the screen's,
// as one task may end the visit another began.
void Intuition::drop_visit(u32 screen) {
    const u32 task = exec_->this_task();
    const u32 program = exec_->program_of(task);
    const auto find = [&](auto matches) {
        return std::find_if(visits_.begin(), visits_.end(), [&](const Visit& v) {
            return v.screen == screen && matches(v);
        });
    };
    auto visit = find([&](const Visit& v) { return v.task == task && v.program == program; });
    if (visit == visits_.end()) {
        visit = find([&](const Visit& v) { return v.task == task; });
    }
    if (visit == visits_.end()) {
        visit = find([](const Visit&) { return true; });
    }
    if (visit == visits_.end()) {
        return;
    }
    if (--visit->count == 0) {
        visits_.erase(visit);
    }
    visits_changed(screen);
}

template <typename Match>
void Intuition::drop_visits(Match matches) {
    std::vector<u32> screens;
    std::erase_if(visits_, [&](const Visit& v) {
        if (!matches(v)) {
            return false;
        }
        screens.push_back(v.screen);
        return true;
    });
    for (const u32 screen : screens) {
        visits_changed(screen);
    }
}

void Intuition::visits_changed(u32 screen) {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    if (pub_screen_list_ != 0 && screen == public_screen()) {
        // The list changes under its lock alone.
        if (!exec_->semaphore_free(pub_list_lock_) &&
            !exec_->holds_semaphore(pub_list_lock_)) {
            ask_later(Change{Change::Kind::PublicList, screen});
        } else {
            Bus b(*machine_);
            const u32 node = pub_screen_list_ + kPubListBytes;
            b.w32(node + psn_Screen, screen);
            b.w16(node + psn_Flags, rec->pub_private ? PSNF_PRIVATE : 0);
            b.w16(node + psn_VisitorCount, visitors(screen));
        }
    }
    const bool closing = std::any_of(changes_.begin(), changes_.end(), [&](const Change& c) {
        return c.kind == Change::Kind::CloseScreen && c.target == screen;
    });
    if (rec->orphaned && visitors(screen) == 0 && !closing) {
        ask_later(Change{Change::Kind::CloseScreen, screen});
    }
}

// A task that goes takes its batch and the record of what it holds along;
// exec releases the locks. One removed gives up its visits as well, which one
// that ends on its own keeps, as on AmigaOS.
void Intuition::task_ended(void* ctx, u32 task, bool self) {
    Intuition& in = *static_cast<Intuition*>(ctx);
    if (task == in.input_task_) {
        // Input is taken as it comes again.
        in.input_task_ = 0;
        in.input_depth_ = 0;
        in.running_changes_ = false;
        in.menu_locked_ = false;
    }
    if (task == in.workbench_hook_caller_) {
        in.workbench_hook_caller_ = 0;
    }
    std::erase_if(in.making_, [task](const Making& m) { return m.task == task; });
    std::erase_if(in.batches_, [task](const Batch& b) { return b.task == task; });
    std::erase_if(in.refreshes_, [task](const Refresh& r) { return r.task == task; });
    if (!self) {
        in.drop_visits([task](const Visit& v) { return v.task == task; });
    }
}

// A program that was ended gives up the visits its code made.
void Intuition::program_ended(void* ctx, u32 program) {
    static_cast<Intuition*>(ctx)->drop_visits(
        [program](const Visit& v) { return v.program == program; });
}

u32 Intuition::window_owner(u32 window) const {
    if (window == 0) {
        return 0;
    }
    const WindowRecord* rec = find_window_record(window);
    return rec != nullptr ? rec->owner : 0;
}

u32 Intuition::window_screen(u32 window) const {
    const WindowRecord* rec = find_window_record(window);
    return rec != nullptr ? rec->screen : 0;
}

bool Intuition::window_open(u32 window) const {
    return std::find(windows_.begin(), windows_.end(), window) != windows_.end();
}

void Intuition::log_unhandled_gadget_type(u32 gtype) {
    const u32 idx = gtype & ndk::GTYP_GTYPEMASK;
    if (!unhandled_gadget_types_[idx]) {
        unhandled_gadget_types_[idx] = true;
        LogLine().text("intuition: gadget type ").dec(idx).text(" not handled").send();
    }
}

u32 Intuition::find_gadget_window(u32 gadget) const {
    if (gadget == 0 || machine_ == nullptr) {
        return 0;
    }
    const u32 target = native::guest_address(*machine_, gadget);
    Bus b(*machine_);
    for (u32 window : windows_) {
        u32 cur = b.r32(window + ndk::wd_FirstGadget);
        for (u32 step = 0; step < kMaxGadgets && cur != 0; ++step) {
            if (native::guest_address(*machine_, cur) == target) {
                return window;
            }
            cur = b.r32(cur + ndk::gg_NextGadget);
            if (!b.ok()) {
                break;
            }
        }
    }
    return 0;
}

void Intuition::clear_gadget_hook(u32 gadget) {
    if (gadget == 0 || machine_ == nullptr) {
        return;
    }
    const u32 target = native::guest_address(*machine_, gadget);
    std::erase_if(gadget_hooks_, [&](const GadgetHookEntry& entry) {
        return native::guest_address(*machine_, entry.gadget) == target;
    });
}

void Intuition::clear_window_gadget_hooks(u32 window) {
    if (window == 0 || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    u32 gadget = b.r32(window + ndk::wd_FirstGadget);
    for (u32 step = 0; step < kMaxGadgets && gadget != 0; ++step) {
        clear_gadget_hook(gadget);
        gadget = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            break;
        }
    }
    std::erase_if(gadget_hooks_,
                  [&](const GadgetHookEntry& entry) { return entry.window == window; });
}

void Intuition::call_gadget_hook(u32 gadget, u32 vert_pot) {
    if (gadget == 0 || machine_ == nullptr) {
        return;
    }
    const u32 target = native::guest_address(*machine_, gadget);
    const auto entry = std::find_if(gadget_hooks_.begin(), gadget_hooks_.end(),
                                    [&](const GadgetHookEntry& hooked) {
                                        return native::guest_address(*machine_, hooked.gadget) ==
                                                   target &&
                                               hooked.hook != nullptr;
                                    });
    if (entry != gadget_hooks_.end()) {
        entry->hook(entry->ctx, gadget, vert_pot);
    }
}

void Intuition::set_gadget_hook(u32 gadget, GadgetHook hook, void* ctx) {
    if (gadget == 0 || machine_ == nullptr) {
        return;
    }
    const u32 target = native::guest_address(*machine_, gadget);
    const auto slot = std::find_if(gadget_hooks_.begin(), gadget_hooks_.end(),
                                   [&](const GadgetHookEntry& entry) {
                                       return native::guest_address(*machine_, entry.gadget) ==
                                              target;
                                   });
    if (hook == nullptr) {
        if (slot != gadget_hooks_.end()) {
            gadget_hooks_.erase(slot);
        }
        return;
    }
    const GadgetHookEntry entry{gadget, find_gadget_window(gadget), hook, ctx};
    if (slot != gadget_hooks_.end()) {
        *slot = entry;
    } else if (gadget_hooks_.size() < kMaxGadgetHooks) {
        gadget_hooks_.push_back(entry);
    }
}

void Intuition::report_image_damage(const raster::RastPortView& view, const Rect& rect) {
    if (display_ == nullptr || rect.x1 < rect.x0 || rect.y1 < rect.y0) {
        return;
    }
    const u32 shown = screen_showing(*display_, view.bitmap_addr);
    if (shown != 0) {
        raster::cpu_access(view.bitmap);
        if (display_->sink.refresh != nullptr) {
            display_->sink.refresh(display_->sink.ctx, *machine_, shown, rect);
        }
        return;
    }
    if (display_->damage.damaged != nullptr) {
        display_->damage.damaged(display_->damage.ctx, *machine_, view.bitmap_addr, rect);
    }
}

// A DrawInfo per screen, made on first use and freed with the screen: the
// pens IPrefs sent for the default screen (the 3.1 default pens before
// they arrive or on another screen), the screen's font, its depth and a
// 1:1 resolution. FreeScreenDrawInfo leaves it in place.
u32 Intuition::screen_draw_info(u32 screen) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::GetScreenDrawInfo)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kGetScreenDrawInfo, base_, args_of<kGetScreenDrawInfo>(screen));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return screen_draw_info_body(screen);
}

// body of: GetScreenDrawInfo screen_draw_info get_screen_draw_info
u32 Intuition::screen_draw_info_body(u32 screen) {
    ScreenRecord* found = screen != 0 ? find_screen_record(screen) : nullptr;
    if (found == nullptr) {
        return 0;
    }
    ScreenRecord& rec = *found;
    if (rec.draw_info == 0) {
        const u32 di = exec_->alloc_mem(kDrawInfoBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (di == 0) {
            return 0;
        }
        Bus b(*machine_);
        const u16* source = kDefaultDriPens;
        if (default_candidate(screen)) {
            const u16* prefs = pen_prefs_for(rec.depth);
            if (prefs != nullptr) {
                source = prefs;
            }
        }
        const u32 pens = di + kDrawInfoPensAt;
        for (u32 i = 0; i < kDriPenCount; ++i) {
            b.w16(pens + i * 2, source[i]);
        }
        b.w16(pens + kDriPenCount * 2, 0xFFFF);
        b.w16(di + kDriVersion, 2);
        b.w16(di + kDriNumPens, kDriPenCount);
        b.w32(di + kDriPens, pens);
        b.w32(di + kDriFont, rec.font);
        b.w16(di + kDriDepth, static_cast<u16>(rec.depth));
        b.w16(di + kDriResolutionX, 44);
        b.w16(di + kDriResolutionY, 44);
        b.w32(di + kDriFlags, kDriNewLook);
        if (!b.ok()) {
            exec_->free_mem(di, kDrawInfoBytes);
            return 0;
        }
        rec.draw_info = di;
    }
    return rec.draw_info;
}

u32 Intuition::make_gadget_info(u32 window) {
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || exec_ == nullptr) {
        return 0;
    }
    const u32 info = exec_->alloc_mem(ndk::GadgetInfo_SIZEOF + 2, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (info == 0) {
        return 0;
    }
    rec = find_window_record(window);
    if (rec == nullptr) {
        exec_->free_mem(info, ndk::GadgetInfo_SIZEOF + 2);
        return 0;
    }
    Bus b(*machine_);
    const u32 screen = b.r32(window + ndk::wd_WScreen);
    b.w32(info + ndk::gi_Screen, screen);
    b.w32(info + ndk::gi_Window, window);
    b.w32(info + ndk::gi_RastPort, rec->rp);
    b.w32(info + ndk::gi_Layer, rec->layer);
    b.w16(info + ndk::gi_Domain, 0);
    b.w16(info + ndk::gi_Domain + 2, 0);
    b.w16(info + ndk::gi_Domain + 4, b.r16(window + ndk::wd_Width));
    b.w16(info + ndk::gi_Domain + 6, b.r16(window + ndk::wd_Height));
    b.w8(info + ndk::gi_Pens, b.r8(window + ndk::wd_DetailPen));
    b.w8(info + ndk::gi_Pens + 1, b.r8(window + ndk::wd_BlockPen));
    b.w32(info + ndk::gi_DrInfo, screen_draw_info(screen));
    if (!b.ok()) {
        exec_->free_mem(info, ndk::GadgetInfo_SIZEOF + 2);
        return 0;
    }
    return info;
}

void Intuition::free_gadget_info(u32 info) {
    if (info != 0 && exec_ != nullptr) {
        exec_->free_mem(info, ndk::GadgetInfo_SIZEOF + 2);
    }
}

void Intuition::draw_image(u32 rp, u32 image, i32 left, i32 top) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::DrawImage)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kDrawImage, base_, args_of<kDrawImage>(rp, image, left, top));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    draw_image_body(rp, image, left, top);
}

// body of: DrawImage draw_image
void Intuition::draw_image_body(u32 rp, u32 image, i32 left, i32 top) {
    draw_image_mode(rp, image, left, top, ndk::IDS_NORMAL, 0);
}

// A selected icon without an image of its own: its image with the pens
// complemented in the image's planes, as the Workbench shows it.
void Intuition::draw_image_complemented(u32 rp, u32 image, i32 left, i32 top) {
    if (machine_ == nullptr || rp == 0 || image == 0) {
        return;
    }
    Bus b(*machine_);
    if (static_cast<u16>(b.r16(image + image::Depth)) == ndk::CUSTOMIMAGEDEPTH &&
        boopsi_.is_object(image)) {
        draw_image_mode(rp, image, left, top, ndk::IDS_SELECTED, 0);
        return;
    }
    const DrawLock lock(*graphics_, rp);
    if (!lock) {
        return;
    }
    const raster::RastPortView view = raster::load_rastport(b, rp);
    if (view.ok) {
        draw_image_view(b, view, image, left, top, Complement::ImagePlanes, true);
    }
}

void Intuition::draw_image_state(u32 rp, u32 image, i32 left, i32 top, u32 state,
                                 u32 draw_info) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::DrawImageState)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kDrawImageState, base_,
            args_of<kDrawImageState>(rp, image, left, top, state, draw_info));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    draw_image_state_body(rp, image, left, top, state, draw_info);
}

// body of: DrawImageState draw_image_state
void Intuition::draw_image_state_body(u32 rp, u32 image, i32 left, i32 top, u32 state,
                                      u32 draw_info) {
    draw_image_mode(rp, image, left, top, state, draw_info);
}

void Intuition::report_mouse(u32 window, bool on) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ReportMouse)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kReportMouse, base_,
                            args_of<kReportMouse>(on ? 1u : 0u, window))
                .state != CallState::Refused) {
        return;
    }
    report_mouse_body(window, on);
}

// body of: ReportMouse report_mouse
void Intuition::report_mouse_body(u32 window, bool on) {
    if (machine_ == nullptr || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    const u32 flags = b.r32(window + ndk::wd_Flags);
    b.w32(window + ndk::wd_Flags,
          on ? flags | ndk::WFLG_REPORTMOUSE : flags & ~ndk::WFLG_REPORTMOUSE);
}

// The place on its screen of a dragged image and the images chained to it;
// empty for one that shows nothing.
Rect Intuition::drag_icon_rect(Bus& b, const DragIcon& icon) const {
    Rect all{0, 0, -1, -1};
    u32 current = icon.image;
    for (u32 step = 0; current != 0 && step < kMaxImageChain; ++step) {
        const i32 left = icon.x + static_cast<i16>(b.r16(current + image::LeftEdge));
        const i32 top = icon.y + static_cast<i16>(b.r16(current + image::TopEdge));
        const i32 width = static_cast<i16>(b.r16(current + image::Width));
        const i32 height = static_cast<i16>(b.r16(current + image::Height));
        const u32 next = b.r32(current + image::NextImage);
        if (!b.ok()) {
            break;
        }
        if (width > 0 && height > 0) {
            all = unite_rect(all, Rect{left, top, left + width - 1, top + height - 1});
        }
        current = next;
    }
    return all;
}

void Intuition::set_drag_images(u32 screen, const std::vector<DragIcon>& icons) {
    if (machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    IconDrag old = std::move(icon_drag_);
    icon_drag_ = IconDrag{};
    if (screen != 0 && !icons.empty()) {
        icon_drag_.screen = screen;
        icon_drag_.icons = icons;
        icon_drag_.rects.reserve(icons.size());
        for (const DragIcon& icon : icons) {
            icon_drag_.rects.push_back(drag_icon_rect(b, icon));
        }
    }
    // An image that overlaps the place it had is composed with that place
    // in one go; every other place, left or taken, on its own.
    std::vector<Rect> taken = icon_drag_.rects;
    if (old.screen == icon_drag_.screen) {
        for (usize i = 0; i < old.rects.size() && i < taken.size(); ++i) {
            if (!empty_rect(intersect_rect(old.rects[i], taken[i]))) {
                taken[i] = unite_rect(taken[i], old.rects[i]);
                old.rects[i] = Rect{0, 0, -1, -1};
            }
        }
    }
    for (const Rect& vacated : old.rects) {
        compose(old.screen, vacated);
    }
    for (const Rect& place : taken) {
        compose(icon_drag_.screen, place);
    }
}

void Intuition::clear_drag_images() {
    set_drag_images(0, {});
}

void Intuition::set_drag_box(u32 screen, const Rect& box) {
    if (machine_ == nullptr) {
        return;
    }
    const DragBox old = drag_box_;
    drag_box_ = screen != 0 && !empty_rect(box) ? DragBox{screen, box} : DragBox{};
    // A strip's dashes depend on its place in the outline and on the
    // screen column or row alone, so where an edge only grew or shrank
    // along its line the pixels both boxes have keep their look, and the
    // ends that came or went are all there is to compose. Any other edge is
    // composed where it was and where it is, both of its rings in one go.
    const BoxOutline was = box_outline(old.box);
    const BoxOutline is = box_outline(drag_box_.box);
    for (u32 side = 0; side < 4; ++side) {
        bool ends_only = old.screen == drag_box_.screen;
        Rect heads{0, 0, -1, -1};
        Rect tails{0, 0, -1, -1};
        Rect gone{0, 0, -1, -1};
        Rect come{0, 0, -1, -1};
        for (u32 ring = 0; ring < kDragBoxRings; ++ring) {
            const Rect& before = was.strip[ring * 4 + side];
            const Rect& after = is.strip[ring * 4 + side];
            Rect head{};
            Rect tail{};
            if (empty_rect(before) && empty_rect(after)) {
                continue;
            }
            if (ends_only && strip_ends(before, after, head, tail)) {
                heads = unite_rect(heads, head);
                tails = unite_rect(tails, tail);
            } else {
                ends_only = false;
            }
            gone = unite_rect(gone, before);
            come = unite_rect(come, after);
        }
        if (ends_only) {
            compose(drag_box_.screen, heads);
            compose(drag_box_.screen, tails);
        } else {
            compose(old.screen, gone);
            compose(drag_box_.screen, come);
        }
    }
}

void Intuition::clear_drag_box() {
    set_drag_box(0, Rect{0, 0, -1, -1});
}

void Intuition::draw_drag_box(Bus& b, const raster::Bitmap& bitmap, const ScreenRecord& srec,
                              const Rect& clip) {
    if (empty_rect(intersect_rect(drag_box_.box, clip))) {
        return;
    }
    // The dark and the light edge of a window's frame: the frame pens of
    // the modern look, which follow the DrawInfo's SHADOWPEN and SHINEPEN,
    // and those two pens themselves on a screen of the classic look.
    u32 dark = chrome::physical_pen(chrome::kFrameDark, srec.depth);
    u32 light = chrome::physical_pen(chrome::kFrameLight, srec.depth);
    if (chrome::skin_for_depth(srec.depth) == chrome::Skin::Classic) {
        const chrome::DrawInfoPens pens =
            screen_pens(b, srec.draw_info, pen_prefs_for(srec.depth));
        dark = pens.pen[sysimage::ShadowPen];
        light = pens.pen[sysimage::ShinePen];
    }
    // Two pens that are one on a screen of few planes still have to differ.
    const u32 pen_mask = srec.depth >= 8 ? 0xFFu : (1u << srec.depth) - 1;
    dark &= pen_mask;
    light &= pen_mask;
    if (light == dark) {
        light = dark ^ 1u;
    }
    const raster::Clip all{clip.x0, clip.y0, clip.x1, clip.y1};
    const BoxOutline outline = box_outline(drag_box_.box);
    for (u32 i = 0; i < kDragBoxStrips; ++i) {
        const Rect part = intersect_rect(outline.strip[i], clip);
        if (empty_rect(part)) {
            continue;
        }
        // Along the strip, a run of one pen at a time: a row's dashes
        // change with the screen column and a column's with the screen
        // row, the inner ring's the other way round from the outer one's.
        const bool across = i % 4 < 2;
        const bool inner = i / 4 != 0;
        const i32 end = across ? part.x1 : part.y1;
        const i32 other = across ? part.y0 : part.x0;
        i32 at = across ? part.x0 : part.y0;
        while (at <= end && b.ok()) {
            const i32 phase = at % (2 * kDragBoxDash);
            const i32 last = smaller(end, at + kDragBoxDash - phase % kDragBoxDash - 1);
            const Rect run = across ? Rect{at, other, last, other} : Rect{other, at, other, last};
            raster::fill_rect(b, bitmap, all, run,
                              (phase >= kDragBoxDash) != inner ? light : dark);
            at = last + 1;
        }
    }
}

void Intuition::draw_sys_image(void* ctx, u32 rp, u32 which, i32 left, i32 top, i32 width,
                               i32 height, u32 state, u32 draw_info) {
    Intuition& in = *static_cast<Intuition*>(ctx);
    if (in.machine_ == nullptr || in.graphics_ == nullptr) {
        return;
    }
    Bus b(*in.machine_);
    u16 pens[sysimage::kPenCount];
    sysimage::read_pens(b, draw_info, pens);
    // The caller's pens and draw mode stay as they were: programs draw their
    // text after an image without setting them again.
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    sysimage::draw(*in.graphics_, b, rp, which,
                   Rect{left, top, left + width - 1, top + height - 1}, state, pens,
                   in.gadget_skin(rp));
    if (b.ok()) {
        in.graphics_->set_pens(rp, fg, bg, mode);
    }
}

void Intuition::draw_image_mode(u32 rp, u32 image, i32 left, i32 top, u32 state,
                                u32 draw_info) {
    if (machine_ == nullptr || rp == 0 || image == 0) {
        return;
    }
    Bus b(*machine_);
    const bool complement = state == ndk::IDS_SELECTED || state == ndk::IDS_INACTIVESELECTED;
    // A BOOPSI image draws itself.
    if (static_cast<u16>(b.r16(image + image::Depth)) == ndk::CUSTOMIMAGEDEPTH &&
        boopsi_.is_object(image)) {
        const u32 screen = display_ != nullptr ? display_->front_screen : 0;
        const u32 info = draw_info != 0
                             ? draw_info
                             : (screen != 0 ? screen_draw_info(screen) : 0);
        const u32 msg[] = {ndk::IM_DRAW, rp, pack_point(left, top), state, info};
        boopsi_.send(boopsi_.class_of(image), image, msg, 5);
        return;
    }
    const DrawLock lock(*graphics_, rp);
    if (!lock) {
        return;
    }
    const raster::RastPortView view = raster::load_rastport(b, rp);
    if (!view.ok) {
        return;
    }
    draw_image_view(b, view, image, left, top,
                    complement ? Complement::Bitmap : Complement::None, true);
}

void Intuition::draw_image_view(Bus& b, const raster::RastPortView& view, u32 image, i32 left,
                                i32 top, Complement complement, bool damage) {
    const raster::AccelGuard accel;
    const i64 origin_x = static_cast<i64>(left) + view.origin_x;
    const i64 origin_y = static_cast<i64>(top) + view.origin_y;
    u32 current = image;
    for (u32 step = 0; current != 0 && step < kMaxImageChain; ++step) {
        const i32 img_left = static_cast<i16>(b.r16(current + image::LeftEdge));
        const i32 img_top = static_cast<i16>(b.r16(current + image::TopEdge));
        const i32 width = static_cast<i16>(b.r16(current + image::Width));
        const i32 height = static_cast<i16>(b.r16(current + image::Height));
        const i32 depth = static_cast<i16>(b.r16(current + image::Depth));
        const u32 data = b.r32(current + image::ImageData);
        const u32 plane_pick = b.r8(current + image::PlanePick);
        const u32 plane_on_off = b.r8(current + image::PlaneOnOff);
        const u32 next = b.r32(current + image::NextImage);
        if (!b.ok()) {
            return;
        }
        Rect area{0, 0, -1, -1};
        if (width > 0 && height > 0 && depth >= 0 && depth <= 8 &&
            clip_image_rect(view, origin_x + img_left, origin_y + img_top, width, height, area)) {
            // A complemented image has every pen of its box turned over in
            // the two low planes, as Intuition's highlights are.
            const u32 pen_mask =
                view.bitmap.depth >= 8 ? 0xFFu : (1u << view.bitmap.depth) - 1;
            if (data == 0 || depth == 0) {
                const Rect filled = raster::fill_rect(
                    b, view.bitmap, view.clip, area,
                    complement != Complement::None ? (plane_on_off ^ kHighlightPlanes) & pen_mask
                                                   : plane_on_off);
                if (b.ok() && damage) {
                    report_image_damage(view, filled);
                }
            } else {
                const u32 row_bytes = ((static_cast<u32>(width) + 15) / 16) * 2;
                const u32 plane_bytes = row_bytes * static_cast<u32>(height);
                const u64 all_bytes = static_cast<u64>(plane_bytes) * static_cast<u32>(depth);
                if (all_bytes <= 0xFFFFFFFFu &&
                    b.bytes_at(data, static_cast<u32>(all_bytes)) != nullptr) {
                    i32 plane_of_bit[8]{};
                    u32 fixed = 0;
                    u32 used = 0;
                    for (u32 bit = 0; bit < 8; ++bit) {
                        if ((plane_pick & (1u << bit)) != 0) {
                            plane_of_bit[bit] = static_cast<i32>(used++);
                        } else {
                            plane_of_bit[bit] = -1;
                            if ((plane_on_off & (1u << bit)) != 0) {
                                fixed |= 1u << bit;
                            }
                        }
                    }
                    // The image's own planes, and at least the two of the
                    // four colours icons are drawn in; a complement in only
                    // those keeps an image's pens among its own, so a
                    // selected icon of four colours looks the same on every
                    // depth.
                    u32 flip = kHighlightPlanes & pen_mask;
                    if (complement == Complement::ImagePlanes) {
                        flip = 3;
                        for (u32 bit = 0; bit < 8; ++bit) {
                            if (plane_of_bit[bit] >= 0 && plane_of_bit[bit] < depth) {
                                flip |= 1u << bit;
                            }
                        }
                        flip &= pen_mask;
                    }
                    const i64 image_x = origin_x + img_left;
                    const i64 image_y = origin_y + img_top;
                    for (i64 y = area.y0; y <= area.y1; ++y) {
                        const u32 row = static_cast<u32>(y - image_y);
                        const u8* planes[8]{};
                        for (u32 plane = 0; plane < static_cast<u32>(depth); ++plane) {
                            planes[plane] = b.bytes_at(
                                data + plane * plane_bytes + row * row_bytes, row_bytes);
                        }
                        if (!b.ok()) {
                            return;
                        }
                        for (i64 x = area.x0; x <= area.x1; ++x) {
                            const u32 column = static_cast<u32>(x - image_x);
                            const u8 mask = static_cast<u8>(0x80u >> (column & 7));
                            u32 pen = fixed;
                            for (u32 bit = 0; bit < 8; ++bit) {
                                const i32 plane = plane_of_bit[bit];
                                if (plane >= 0 && static_cast<u32>(plane) < static_cast<u32>(depth) &&
                                    (planes[plane][column >> 3] & mask) != 0) {
                                    pen |= 1u << bit;
                                }
                            }
                            if (view.clip.region != 0 &&
                                !raster::in_clip(b, view.clip, static_cast<i32>(x),
                                                 static_cast<i32>(y))) {
                                continue;
                            }
                            if (complement != Complement::None) {
                                pen = (pen ^ flip) & pen_mask;
                            }
                            raster::write_pixel(b, view.bitmap, static_cast<i32>(x),
                                                static_cast<i32>(y), pen);
                        }
                    }
                    if (b.ok() && damage) {
                        report_image_damage(view, area);
                    }
                }
            }
        }
        current = next;
    }
}

void Intuition::erase_image(u32 rp, u32 image, i32 left, i32 top) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::EraseImage)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kEraseImage, base_, args_of<kEraseImage>(rp, image, left, top));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    erase_image_body(rp, image, left, top);
}

// body of: EraseImage erase_image
void Intuition::erase_image_body(u32 rp, u32 image, i32 left, i32 top) {
    const raster::AccelGuard accel;
    if (machine_ == nullptr || rp == 0 || image == 0) {
        return;
    }
    Bus b(*machine_);
    const DrawLock lock(*graphics_, rp);
    if (!lock) {
        return;
    }
    const raster::RastPortView view = raster::load_rastport(b, rp);
    if (!view.ok) {
        return;
    }
    // Erasing clears, as EraseRect does where no backfill hook draws.
    const u32 pen = 0;
    const i64 origin_x = static_cast<i64>(left) + view.origin_x;
    const i64 origin_y = static_cast<i64>(top) + view.origin_y;
    u32 current = image;
    for (u32 step = 0; current != 0 && step < kMaxImageChain; ++step) {
        const i32 img_left = static_cast<i16>(b.r16(current + image::LeftEdge));
        const i32 img_top = static_cast<i16>(b.r16(current + image::TopEdge));
        const i32 width = static_cast<i16>(b.r16(current + image::Width));
        const i32 height = static_cast<i16>(b.r16(current + image::Height));
        const u32 next = b.r32(current + image::NextImage);
        if (!b.ok()) {
            return;
        }
        Rect area{0, 0, -1, -1};
        if (width > 0 && height > 0 &&
            clip_image_rect(view, origin_x + img_left, origin_y + img_top, width, height, area)) {
            const Rect filled = raster::fill_rect(b, view.bitmap, view.clip, area, pen);
            if (b.ok()) {
                report_image_damage(view, filled);
            }
        }
        current = next;
    }
}

namespace {

// The pens, draw mode and pen position of a RastPort, put back when it goes
// out of scope: what Intuition draws with the program's RastPort is not to
// change what the program draws with it next.
class RastPortKeeper {
public:
    RastPortKeeper(Bus& b, Graphics& graphics, u32 rp)
        : b_(b), graphics_(graphics), rp_(rp), fg_(b.r8(rp + ndk::rp_FgPen)),
          bg_(b.r8(rp + ndk::rp_BgPen)), mode_(b.r8(rp + ndk::rp_DrawMode)),
          x_(b.r16(rp + ndk::rp_cp_x)), y_(b.r16(rp + ndk::rp_cp_y)) {}

    ~RastPortKeeper() {
        graphics_.set_pens(rp_, fg_, bg_, mode_);
        b_.w16(rp_ + ndk::rp_cp_x, x_);
        b_.w16(rp_ + ndk::rp_cp_y, y_);
    }

    RastPortKeeper(const RastPortKeeper&) = delete;
    RastPortKeeper& operator=(const RastPortKeeper&) = delete;

private:
    Bus& b_;
    Graphics& graphics_;
    u32 rp_;
    u32 fg_;
    u32 bg_;
    u32 mode_;
    u32 x_;
    u32 y_;
};

}

void Intuition::draw_gadget_list(Bus& b, u32 window, u32 first, u32 max_count,
                                 bool border_only, bool laid_out_only) {
    if (window == 0 || first == 0 || max_count == 0 || !window_open(window)) {
        return;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::RefreshGadgets, window});
        return;
    }
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || !window_open(window)) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    WindowView w = load_window(b, window);
    if (srec == nullptr || !w.ok) {
        return;
    }
    w.rp = rec->rp;
    const chrome::DrawInfoPens pens = screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth));
    const RastPortKeeper keeper(b, *graphics_, w.rp);
    const u32 limit = max_count < kMaxGadgets ? max_count : kMaxGadgets;
    u32 gadget = first;
    for (u32 step = 0; step < limit && gadget != 0; ++step) {
        u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        // A custom-typed gadget that is no object is a plain gadget of the
        // old kind, drawn from its borders and text.
        if (gtype == ndk::GTYP_CUSTOMGADGET && boopsi_.custom_dispatcher(gadget) == 0) {
            gtype = ndk::GTYP_BOOLGADGET;
        }
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        constexpr u32 kBorders = ndk::GACT_RIGHTBORDER | ndk::GACT_LEFTBORDER |
                                 ndk::GACT_TOPBORDER | ndk::GACT_BOTTOMBORDER;
        const bool in_border = (b.r16(gadget + ndk::gg_Activation) & kBorders) != 0;
        if (!b.ok()) {
            return;
        }
        constexpr u32 kRelative = ndk::GFLG_RELRIGHT | ndk::GFLG_RELBOTTOM |
                                  ndk::GFLG_RELWIDTH | ndk::GFLG_RELHEIGHT |
                                  ndk::GFLG_RELSPECIAL;
        const bool unplaced = laid_out_only && gtype == ndk::GTYP_CUSTOMGADGET &&
                              (b.r16(gadget + ndk::gg_Flags) & kRelative) != 0;
        if ((border_only && !in_border) || unplaced) {
            // Not in the borders, or not laid out for the window's size yet:
            // left as it is.
        } else if (gtype == ndk::GTYP_PROPGADGET) {
            draw_prop_gadget(*graphics_, b, w, gadget, pens);
        } else if (gtype == ndk::GTYP_BOOLGADGET) {
            draw_bool_gadget(b, window, w.rp, gadget);
        } else if (gtype == ndk::GTYP_CUSTOMGADGET) {
            draw_custom_gadget(b, window, w.rp, gadget);
        } else if (gtype == ndk::GTYP_STRGADGET) {
            draw_string_gadget(b, window, w.rp, gadget);
        } else {
            log_unhandled_gadget_type(gtype);
        }
        gadget = next;
    }
}

// --- BOOPSI gadgets --------------------------------------------------------


// GM_RENDER: the gadget draws itself whole through the window's RastPort.
void Intuition::draw_custom_gadget(Bus& b, u32 window, u32 rp, u32 gadget) {
    (void)b;
    const u32 info = make_gadget_info(window);
    if (info == 0) {
        return;
    }
    const u32 msg[] = {ndk::GM_RENDER, info, rp, ndk::GREDRAW_REDRAW};
    boopsi_.send(boopsi_.custom_dispatcher(gadget), gadget, msg, 4);
    free_gadget_info(info);
}

// A press on a BOOPSI gadget whose GM_HITTEST says it is hit: GM_GOACTIVE,
// and the gadget keeps the input while it answers GMR_MEACTIVE.
bool Intuition::hit_custom_gadget(Bus& b, u32 window, i32 x, i32 y) {
    const WindowView w = load_window(b, window);
    if (!w.ok || exec_ == nullptr) {
        return false;
    }
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    u32 gadget = w.first_gadget;
    for (u32 step = 0; step < kMaxGadgets && gadget != 0; ++step) {
        const u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const u32 gflags = b.r16(gadget + ndk::gg_Flags);
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return false;
        }
        const Rect box = gtype == ndk::GTYP_CUSTOMGADGET && (gflags & ndk::GFLG_DISABLED) == 0 &&
                                 boopsi_.custom_dispatcher(gadget) != 0
                             ? resolve_gadget_box(b, w, gadget)
                             : Rect{0, 0, -1, -1};
        if (!in_rect(box, wx, wy)) {
            gadget = next;
            continue;
        }
        const u32 info = make_gadget_info(window);
        const u32 point = pack_point(wx - box.x0, wy - box.y0);
        const u32 test[] = {ndk::GM_HITTEST, info, point};
        if (info == 0 ||
            boopsi_.send(boopsi_.custom_dispatcher(gadget), gadget, test, 3) != ndk::GMR_GADGETHIT) {
            free_gadget_info(info);
            gadget = next;
            continue;
        }
        const u32 event = exec_->alloc_mem(kEventBytes + 4, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (event == 0) {
            free_gadget_info(info);
            return false;
        }
        // The hit test, or a patch of the allocation, may have made another
        // gadget the active one meanwhile: it keeps the input.
        if (custom_.gadget != 0) {
            free_gadget_info(info);
            exec_->free_mem(event, kEventBytes + 4);
            return true;
        }
        custom_ = ActiveCustom{window, gadget, info, event};
        b.w8(event + ie_Class, IECLASS_RAWMOUSE);
        b.w16(event + ie_Code, IECODE_LBUTTON);
        b.w16(event + ie_Qualifier, IEQUALIFIER_LEFTBUTTON);
        if ((b.r16(gadget + ndk::gg_Activation) & ndk::GACT_IMMEDIATE) != 0) {
            post_intuimessage(window, ndk::IDCMP_GADGETDOWN, 0, gadget);
        }
        const u32 go[] = {ndk::GM_GOACTIVE, info, event, event + kTermination, point};
        const ActiveCustom active = custom_;
        custom_result(b, active, send_custom(active, go, 5));
        return true;
    }
    return false;
}

// GM_HANDLEINPUT for the active BOOPSI gadget, with the pointer relative
// to its box.
u32 Intuition::custom_input(Bus& b, i32 x, i32 y, u32 code, u32 qualifier, u32 event_class) {
    const ActiveCustom c = custom_;
    const WindowView w = load_window(b, c.window);
    if (!w.ok) {
        drop_custom_gadget();
        return ndk::GMR_NOREUSE;
    }
    const Rect box = resolve_gadget_box(b, w, c.gadget);
    b.w8(c.event + ie_Class, event_class);
    b.w16(c.event + ie_Code, code);
    b.w16(c.event + ie_Qualifier, qualifier);
    const u32 msg[] = {ndk::GM_HANDLEINPUT, c.info, c.event, c.event + kTermination,
                       pack_point(x - w.left - box.x0, y - w.top - box.y0)};
    const u32 result = send_custom(c, msg, 5);
    custom_result(b, c, result);
    return result;
}

// What the active gadget c answered: GMR_MEACTIVE keeps the input; any
// other answer ends it, with IDCMP_GADGETUP and the termination code for
// GMR_VERIFY on a GACT_RELVERIFY gadget, and GM_GOINACTIVE. A gadget let go
// while the method ran is done with.
void Intuition::custom_result(Bus& b, const ActiveCustom& c, u32 result) {
    if (c.gadget == 0 || custom_.gadget != c.gadget || custom_.info != c.info ||
        (result & (ndk::GMR_NOREUSE | ndk::GMR_REUSE | ndk::GMR_NEXTACTIVE |
                   ndk::GMR_PREVACTIVE)) == 0) {
        return;
    }
    if ((result & ndk::GMR_VERIFY) != 0 &&
        (b.r16(c.gadget + ndk::gg_Activation) & ndk::GACT_RELVERIFY) != 0) {
        const u32 code = b.r32(c.event + kTermination);
        post_intuimessage(c.window, ndk::IDCMP_GADGETUP, static_cast<u16>(code), c.gadget);
    }
    const u32 msg[] = {ndk::GM_GOINACTIVE, c.info, 0};
    send_custom(c, msg, 3);
    if (custom_.gadget == c.gadget && custom_.info == c.info) {
        drop_custom_gadget();
    }
    if ((result & (ndk::GMR_NEXTACTIVE | ndk::GMR_PREVACTIVE)) != 0 && custom_.gadget == 0) {
        cycle_tab(b, c.window, c.gadget, (result & ndk::GMR_PREVACTIVE) != 0);
    }
}

bool Intuition::activate_custom(Bus& b, u32 window, u32 gadget) {
    if (exec_ == nullptr || !window_open(window) || boopsi_.custom_dispatcher(gadget) == 0 ||
        (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_DISABLED) != 0) {
        return false;
    }
    // Another active gadget ends first, unless a method to it runs or the
    // user holds it with the button.
    if (custom_.gadget != 0 && custom_.gadget != gadget && custom_calls_ == 0 &&
        (buttons_ & kMouseLeft) == 0) {
        abort_custom_gadget();
        if (!window_open(window)) {
            return false;
        }
    }
    if (custom_.gadget != 0) {
        return custom_.gadget == gadget;
    }
    if (string_.gadget != 0) {
        end_string(false, 0);
    }
    const u32 info = make_gadget_info(window);
    if (info == 0) {
        return false;
    }
    const u32 event = exec_->alloc_mem(kEventBytes + 4, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (event == 0) {
        free_gadget_info(info);
        return false;
    }
    // A patch of the allocation may have made a gadget the active one.
    if (custom_.gadget != 0) {
        free_gadget_info(info);
        exec_->free_mem(event, kEventBytes + 4);
        return custom_.gadget == gadget;
    }
    custom_ = ActiveCustom{window, gadget, info, event};
    const u32 go[] = {ndk::GM_GOACTIVE, info, 0, event + kTermination, 0};
    const ActiveCustom active = custom_;
    custom_result(b, active, send_custom(active, go, 5));
    return custom_.gadget == gadget;
}

// A gadget made active here that passes the input on at once asks again
// while this runs: its request is taken by the same loop, not nested, and
// no gadget is tried twice, so that gadgets passing the input round
// among themselves end.
void Intuition::cycle_tab(Bus& b, u32 window, u32 from, bool back) {
    if (tab_cycling_) {
        tab_next_ = TabRequest{window, from, back, true};
        return;
    }
    tab_cycling_ = true;
    std::vector<u32> tried;
    for (TabRequest request{window, from, back, true}; request.pending;) {
        tab_next_ = TabRequest{};
        const u32 to = tab_target(b, request.window, request.from, request.back);
        if (to == 0 || std::find(tried.begin(), tried.end(), to) != tried.end()) {
            break;
        }
        tried.push_back(to);
        if ((b.r16(to + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK) == ndk::GTYP_STRGADGET) {
            activate_string(to, request.window);
        } else {
            activate_custom(b, request.window, to);
        }
        request = tab_next_;
    }
    tab_next_ = TabRequest{};
    tab_cycling_ = false;
}

// The gadgets of the tab cycle are those with GFLG_TABCYCLE that are not
// disabled, string gadgets and BOOPSI ones, in the order of the window's
// list, the first following the last.
u32 Intuition::tab_target(Bus& b, u32 window, u32 from, bool back) {
    const WindowView w = load_window(b, window);
    if (!w.ok || !window_open(window)) {
        return 0;
    }
    std::vector<u32> cycle;
    usize from_at = 0;
    bool from_in = false;
    u32 gadget = w.first_gadget;
    for (u32 step = 0; step < kMaxGadgets && gadget != 0; ++step) {
        const u32 flags = b.r16(gadget + ndk::gg_Flags);
        const u32 type = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return 0;
        }
        if (gadget == from) {
            from_at = cycle.size();
        }
        const bool takes = (flags & ndk::GFLG_TABCYCLE) != 0 &&
                           (flags & ndk::GFLG_DISABLED) == 0 &&
                           ((type == ndk::GTYP_STRGADGET &&
                             b.r32(gadget + ndk::gg_SpecialInfo) != 0) ||
                            (type == ndk::GTYP_CUSTOMGADGET &&
                             boopsi_.custom_dispatcher(gadget) != 0));
        if (takes) {
            from_in = from_in || gadget == from;
            cycle.push_back(gadget);
        }
        gadget = next;
    }
    if (cycle.empty()) {
        return 0;
    }
    const usize n = cycle.size();
    const usize to = back ? (from_at + n - 1) % n : (from_at + (from_in ? 1 : 0)) % n;
    return cycle[to] != from ? cycle[to] : 0;
}

void Intuition::layout_gadgets(Bus& b, u32 window, u32 first, u32 max_count, bool initial) {
    constexpr u32 kRelative = ndk::GFLG_RELRIGHT | ndk::GFLG_RELBOTTOM | ndk::GFLG_RELWIDTH |
                              ndk::GFLG_RELHEIGHT | ndk::GFLG_RELSPECIAL;
    const u32 limit = max_count < kMaxGadgets ? max_count : kMaxGadgets;
    u32 gadget = first;
    for (u32 step = 0; step < limit && gadget != 0 && window_open(window); ++step) {
        const u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const u32 flags = b.r16(gadget + ndk::gg_Flags);
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return;
        }
        const u32 dispatcher =
            gtype == ndk::GTYP_CUSTOMGADGET && (flags & kRelative) != 0
                ? boopsi_.custom_dispatcher(gadget)
                : 0;
        if (dispatcher != 0) {
            const u32 info = make_gadget_info(window);
            if (info != 0) {
                const u32 msg[] = {ndk::GM_LAYOUT, info, initial ? 1u : 0u};
                boopsi_.send(dispatcher, gadget, msg, 3);
                free_gadget_info(info);
            }
        }
        gadget = next;
    }
}

void Intuition::render_gadget(Bus& b, u32 gadget, u32 info, u32 redraw) {
    const u32 rp = info != 0 ? b.r32(info + ndk::gi_RastPort) : 0;
    if (!b.ok() || rp == 0) {
        return;
    }
    const u32 msg[] = {ndk::GM_RENDER, info, rp, redraw};
    boopsi_.send(boopsi_.class_of(gadget), gadget, msg, 4);
}

namespace {

// struct gpInput's fields past the GadgetInfo, and the InputEvent's.
constexpr u32 gpi_IEvent = 8;
constexpr u32 gpi_Termination = 12;
constexpr u32 gpi_Mouse = 16;

// propgclass's instance data: the PropInfo the gadget's SpecialInfo
// points at, then PGA_Total, PGA_Visible and PGA_Top, the knob's grab
// point while it is dragged, and what the gadget is doing.
constexpr u32 prop_Info = 0;
constexpr u32 prop_Total = 24;
constexpr u32 prop_Visible = 28;
constexpr u32 prop_Top = 32;
constexpr u32 prop_GrabX = 36;
constexpr u32 prop_GrabY = 38;
constexpr u32 prop_State = 40;
static_assert(prop_State + 4 == kPropClassBytes);
// prop_State: PGA_Total was given, so PGA_Top tells where the knob is;
// the knob is dragged; the container is held beside it.
constexpr u32 kPropCounts = 1;
constexpr u32 kPropDragging = 2;
constexpr u32 kPropPaging = 4;

// The body and pot PGA_Total, PGA_Visible and PGA_Top give.
u32 prop_body(u32 total, u32 visible) {
    if (total == 0 || visible >= total) {
        return ndk::MAXBODY;
    }
    return static_cast<u32>(static_cast<u64>(visible) * ndk::MAXBODY / total);
}

u32 prop_pot(u32 total, u32 visible, u32 top) {
    if (total <= visible) {
        return 0;
    }
    const u32 range = total - visible;
    const u32 at = top < range ? top : range;
    return static_cast<u32>(static_cast<u64>(at) * ndk::MAXPOT / range);
}

u32 prop_top(u32 total, u32 visible, u32 pot) {
    if (total <= visible) {
        return 0;
    }
    const u64 range = total - visible;
    return static_cast<u32>((static_cast<u64>(pot) * range + ndk::MAXPOT / 2) / ndk::MAXPOT);
}

// gpi_Mouse, relative to the gadget's box.
void input_point(Bus& b, u32 msg, i32& x, i32& y) {
    x = static_cast<i16>(b.r16(msg + gpi_Mouse));
    y = static_cast<i16>(b.r16(msg + gpi_Mouse + 2));
}

}

u32 Intuition::button_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->button_dispatch(cl, object, msg);
}

u32 Intuition::prop_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->prop_dispatch(cl, object, msg);
}

u32 Intuition::strg_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->strg_dispatch(cl, object, msg);
}

// buttongclass: a button drawn as its GA_Image, selected while the left
// button holds it with the pointer over it. It tells its targets its GA_ID
// when pressed and again with every timer event while held, each time as
// an interim change, and once more, finally, when let go over it.
u32 Intuition::button_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    const auto notify_id = [&](u32 info, u32 flags) {
        const u32 pairs[] = {ndk::GA_ID, b.r16(object + ndk::gg_GadgetID)};
        boopsi_.notify_attrs(object, pairs, 1, info, flags);
    };
    const auto select = [&](u32 info, bool on) {
        const u32 flags = b.r16(object + ndk::gg_Flags);
        const bool was = (flags & ndk::GFLG_SELECTED) != 0;
        if (was == on) {
            return;
        }
        b.w16(object + ndk::gg_Flags,
              on ? flags | ndk::GFLG_SELECTED : flags & ~ndk::GFLG_SELECTED);
        render_gadget(b, object, info, ndk::GREDRAW_REDRAW);
    };
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        // Without a size of its own the button takes its image's.
        const u32 image = b.r32(made + ndk::gg_GadgetRender);
        if ((b.r16(made + ndk::gg_Flags) & ndk::GFLG_GADGIMAGE) != 0 && image != 0) {
            if (b.r16(made + ndk::gg_Width) == 0) {
                b.w16(made + ndk::gg_Width, b.r16(image + image::Width));
            }
            if (b.r16(made + ndk::gg_Height) == 0) {
                b.w16(made + ndk::gg_Height, b.r16(image + image::Height));
            }
        }
        return b.ok() ? made : 0;
    }
    case ndk::GM_RENDER: {
        const u32 info = b.r32(msg + 4);
        const u32 rp = b.r32(msg + 8);
        const u32 window = info != 0 ? b.r32(info + ndk::gi_Window) : 0;
        const u32 flags = b.r16(object + ndk::gg_Flags);
        const u32 image = b.r32(object + ndk::gg_GadgetRender);
        const WindowView w = load_window(b, window);
        if (!w.ok || rp == 0 || image == 0 || (flags & ndk::GFLG_GADGIMAGE) == 0) {
            return 0;
        }
        const Rect box = resolve_gadget_box(b, w, object);
        const u32 state = (flags & ndk::GFLG_SELECTED) != 0 ? ndk::IDS_SELECTED : ndk::IDS_NORMAL;
        draw_image_state(rp, image, box.x0, box.y0, state, b.r32(info + ndk::gi_DrInfo));
        return 0;
    }
    case ndk::GM_GOACTIVE: {
        const u32 info = b.r32(msg + 4);
        if (b.r32(msg + gpi_IEvent) == 0) {
            return ndk::GMR_NOREUSE;
        }
        select(info, true);
        notify_id(info, ndk::OPUF_INTERIM);
        return ndk::GMR_MEACTIVE;
    }
    case ndk::GM_HANDLEINPUT: {
        const u32 info = b.r32(msg + 4);
        const u32 event = b.r32(msg + gpi_IEvent);
        const u32 kind = b.r8(event + ie_Class);
        const u32 code = b.r16(event + ie_Code);
        if (!b.ok()) {
            return ndk::GMR_NOREUSE;
        }
        if (kind == IECLASS_TIMER) {
            if ((b.r16(object + ndk::gg_Flags) & ndk::GFLG_SELECTED) != 0) {
                notify_id(info, ndk::OPUF_INTERIM);
            }
            return ndk::GMR_MEACTIVE;
        }
        if (kind != IECLASS_RAWMOUSE) {
            return ndk::GMR_MEACTIVE;
        }
        if (code == IECODE_RBUTTON) {
            select(info, false);
            return ndk::GMR_REUSE;
        }
        i32 x = 0;
        i32 y = 0;
        input_point(b, msg, x, y);
        const i32 width = static_cast<i16>(b.r16(object + ndk::gg_Width));
        const i32 height = static_cast<i16>(b.r16(object + ndk::gg_Height));
        const WindowView w = load_window(b, info != 0 ? b.r32(info + ndk::gi_Window) : 0);
        const Rect box = w.ok ? resolve_gadget_box(b, w, object) : Rect{0, 0, width - 1, height - 1};
        const bool over = x >= 0 && y >= 0 && x <= box.x1 - box.x0 && y <= box.y1 - box.y0;
        if (code == (IECODE_LBUTTON | IECODE_UP_PREFIX)) {
            select(info, false);
            if (!over) {
                return ndk::GMR_NOREUSE;
            }
            notify_id(info, 0);
            b.w32(b.r32(msg + gpi_Termination), b.r16(object + ndk::gg_GadgetID));
            return ndk::GMR_NOREUSE | ndk::GMR_VERIFY;
        }
        select(info, over);
        return ndk::GMR_MEACTIVE;
    }
    case ndk::GM_GOINACTIVE:
        select(b.r32(msg + 4), false);
        return 0;
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

namespace {

// The widths of a frame's sides and the heights of its top and bottom.
struct FrameEdges {
    i32 across;
    i32 down;
};

FrameEdges frame_edges(u32 type) {
    switch (type) {
    case ndk::FRAME_BUTTON:
        return {2, 1};
    case ndk::FRAME_RIDGE:
        return {2, 2};
    case ndk::FRAME_ICONDROPBOX:
        return {4, 2};
    default:
        return {1, 1};
    }
}

// IA_FrameType, IA_Recessed and IA_EdgesOnly into the instance data, and
// how many of them the tags gave.
u32 set_frame_attrs(Bus& b, u32 data, u32 tags) {
    u32 type = b.r16(data + frame_Type);
    u32 flags = b.r16(data + frame_Flags);
    u32 count = 0;
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0) {
            break;
        }
        const u32 value = b.r32(item + 4);
        switch (b.r32(item)) {
        case ndk::IA_FrameType:
            type = value;
            break;
        case ndk::IA_Recessed:
            flags = value != 0 ? flags | kFrameRecessed : flags & ~kFrameRecessed;
            break;
        case ndk::IA_EdgesOnly:
            flags = value != 0 ? flags | kFrameEdgesOnly : flags & ~kFrameEdgesOnly;
            break;
        default:
            continue;
        }
        ++count;
    }
    b.w16(data + frame_Type, type);
    b.w16(data + frame_Flags, flags);
    return count;
}

}

u32 Intuition::frame_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->frame_dispatch(cl, object, msg);
}

// frameiclass: a frame of imageclass, of the IA_FrameType's kind. Selected
// it looks pressed in, and IA_Recessed turns that round; its inside is
// filled in the background pen, or the fill pen when selected, unless
// IA_EdgesOnly. IM_FRAMEBOX gives the frame a box needs, with a pixel of
// space between them.
u32 Intuition::frame_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    const u32 offset = b.r16(cl + ndk::cl_InstOffset);
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        set_frame_attrs(b, made + offset, b.r32(msg + 4));
        return b.ok() ? made : 0;
    }
    case ndk::OM_SET:
    case ndk::OM_UPDATE:
        return boopsi_.call_super(cl, object, msg) +
               set_frame_attrs(b, object + offset, b.r32(msg + 4));
    case ndk::OM_GET:
        if (b.r32(msg + 4) == ndk::IA_FrameType) {
            b.w32(b.r32(msg + 8), b.r16(object + offset + frame_Type));
            return b.ok() ? 1 : 0;
        }
        return boopsi_.call_super(cl, object, msg);
    case ndk::IM_DRAW:
    case ndk::IM_DRAWFRAME: {
        const u32 rp = b.r32(msg + 4);
        const i32 left = static_cast<i16>(b.r16(msg + 8)) +
                         static_cast<i16>(b.r16(object + image::LeftEdge));
        const i32 top = static_cast<i16>(b.r16(msg + 10)) +
                        static_cast<i16>(b.r16(object + image::TopEdge));
        i32 width = static_cast<i16>(b.r16(object + image::Width));
        i32 height = static_cast<i16>(b.r16(object + image::Height));
        if (method == ndk::IM_DRAWFRAME) {
            const i32 frame_width = static_cast<i16>(b.r16(msg + 20));
            const i32 frame_height = static_cast<i16>(b.r16(msg + 22));
            if (frame_width > 0 && frame_height > 0) {
                width = frame_width;
                height = frame_height;
            }
        }
        const u32 type = b.r16(object + offset + frame_Type);
        const u32 flags = b.r16(object + offset + frame_Flags);
        if (b.ok() && rp != 0 && width > 0 && height > 0) {
            draw_frame(b, rp, Rect{left, top, left + width - 1, top + height - 1}, type, flags,
                       b.r32(msg + 12), b.r32(msg + 16));
        }
        return 0;
    }
    case ndk::IM_FRAMEBOX: {
        const u32 contents = b.r32(msg + 4);
        const u32 frame = b.r32(msg + 8);
        const u32 frame_flags = b.r32(msg + 16);
        const i32 left = static_cast<i16>(b.r16(contents));
        const i32 top = static_cast<i16>(b.r16(contents + 2));
        const i32 width = static_cast<i16>(b.r16(contents + 4));
        const i32 height = static_cast<i16>(b.r16(contents + 6));
        i32 frame_width = 0;
        i32 frame_height = 0;
        if ((frame_flags & ndk::FRAMEF_SPECIFY) != 0) {
            frame_width = static_cast<i16>(b.r16(frame + 4));
            frame_height = static_cast<i16>(b.r16(frame + 6));
        } else {
            const FrameEdges edges = frame_edges(b.r16(object + offset + frame_Type));
            frame_width = width + 2 * (edges.across + 1);
            frame_height = height + 2 * (edges.down + 1);
        }
        b.w16(frame, static_cast<u32>(left - (frame_width - width) / 2));
        b.w16(frame + 2, static_cast<u32>(top - (frame_height - height) / 2));
        b.w16(frame + 4, static_cast<u32>(frame_width));
        b.w16(frame + 6, static_cast<u32>(frame_height));
        return b.ok() ? 1 : 0;
    }
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

void Intuition::draw_frame(Bus& b, u32 rp, const Rect& box, u32 type, u32 flags, u32 state,
                           u32 draw_info) {
    if (graphics_ == nullptr) {
        return;
    }
    u16 pens[sysimage::kPenCount];
    sysimage::read_pens(b, draw_info, pens);
    const bool selected = state == ndk::IDS_SELECTED || state == ndk::IDS_INACTIVESELECTED;
    const bool sunk = ((flags & kFrameRecessed) != 0) != selected;
    const u32 depth = chrome::rastport_depth(b, rp);
    const chrome::Skin skin = gadget_skin(rp);
    if (type == ndk::FRAME_BUTTON &&
        (skin == chrome::Skin::OS4 || skin == chrome::Skin::Elementary)) {
        const u32 fg_keep = b.r8(rp + ndk::rp_FgPen);
        const u32 bg_keep = b.r8(rp + ndk::rp_BgPen);
        const u32 mode_keep = b.r8(rp + ndk::rp_DrawMode);
        chrome::AmigaSurface state_surface{*graphics_, rp};
        const chrome::Surface surface = chrome::amiga_surface(state_surface, depth);
        const chrome::Look look{depth};
        const bool edges_only = (flags & kFrameEdgesOnly) != 0;
        if (skin == chrome::Skin::OS4) {
            chrome::os4_face(surface, look, box,
                             sunk ? chrome::Os4State::Pressed : chrome::Os4State::Normal,
                             !edges_only);
        } else if (sunk && !edges_only) {
            chrome::el_face(surface, look, box, chrome::ElState::Pressed, chrome::ElAa{false, 0},
                            chrome::kElAllCorners);
        } else {
            chrome::el_box(surface, look, box, chrome::kTrack, !edges_only,
                           chrome::ElFace{chrome::kInactiveBar0, chrome::kInactiveBar0, 0},
                           chrome::ElAa{false, 0}, chrome::kElAllCorners);
        }
        if (b.ok()) {
            graphics_->set_pens(rp, fg_keep, bg_keep, mode_keep);
        }
        return;
    }
    const u32 shine = pens[sunk ? sysimage::ShadowPen : sysimage::ShinePen];
    const u32 shadow = pens[sunk ? sysimage::ShinePen : sysimage::ShadowPen];
    // The caller's pens and draw mode stay as they were.
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    Graphics& gfx = *graphics_;
    // Light along the top and the left, dark along the bottom and the
    // right, the sides thick pixels wide.
    const auto bevel = [&](const Rect& r, u32 light, u32 dark, i32 thick) {
        if (r.x1 < r.x0 || r.y1 < r.y0) {
            return;
        }
        gfx.set_pens(rp, light, 0, ndk::JAM1);
        gfx.move(rp, r.x0, r.y1);
        gfx.draw_line(rp, r.x0, r.y0);
        gfx.draw_line(rp, r.x1, r.y0);
        if (thick > 1 && r.y1 > r.y0) {
            gfx.move(rp, r.x0 + 1, r.y1 - 1);
            gfx.draw_line(rp, r.x0 + 1, r.y0);
        }
        gfx.set_pens(rp, dark, 0, ndk::JAM1);
        if (r.y1 > r.y0) {
            gfx.move(rp, r.x1, r.y0 + 1);
            gfx.draw_line(rp, r.x1, r.y1);
            gfx.draw_line(rp, r.x0 + 1, r.y1);
            if (thick > 1) {
                gfx.move(rp, r.x1 - 1, r.y0 + 1);
                gfx.draw_line(rp, r.x1 - 1, r.y1);
            }
        }
    };
    const FrameEdges edges = frame_edges(type);
    if ((flags & kFrameEdgesOnly) == 0) {
        const Rect inside{box.x0 + edges.across, box.y0 + edges.down, box.x1 - edges.across,
                          box.y1 - edges.down};
        if (inside.x0 <= inside.x1 && inside.y0 <= inside.y1) {
            gfx.set_pens(rp, pens[selected ? sysimage::FillPen : sysimage::BackgroundPen], 0,
                         ndk::JAM1);
            gfx.rect_fill(rp, inside.x0, inside.y0, inside.x1, inside.y1);
        }
    }
    switch (type) {
    case ndk::FRAME_RIDGE:
        bevel(box, shine, shadow, 1);
        bevel(Rect{box.x0 + 1, box.y0 + 1, box.x1 - 1, box.y1 - 1}, shadow, shine, 1);
        break;
    case ndk::FRAME_ICONDROPBOX:
        bevel(box, shine, shadow, 2);
        bevel(Rect{box.x0 + 2, box.y0 + 1, box.x1 - 2, box.y1 - 1}, shadow, shine, 2);
        break;
    default:
        bevel(box, shine, shadow, frame_edges(type).across);
        break;
    }
    if (b.ok()) {
        gfx.set_pens(rp, fg, bg, mode);
    }
}

u32 Intuition::set_prop_attrs(Bus& b, u32 data, u32 tags) {
    const u32 info = data + prop_Info;
    u32 pflags = b.r16(info + ndk::pi_Flags);
    u32 state = b.r32(data + prop_State);
    // What the knob shows and counts, to tell what the tags changed.
    constexpr u32 kWatched[] = {ndk::pi_Flags, ndk::pi_HorizPot, ndk::pi_VertPot,
                                ndk::pi_HorizBody, ndk::pi_VertBody};
    u32 before[5];
    for (u32 i = 0; i < 5; ++i) {
        before[i] = b.r16(info + kWatched[i]);
    }
    const u32 before_top = b.r32(data + prop_Top);
    const u32 before_total = b.r32(data + prop_Total);
    const u32 before_visible = b.r32(data + prop_Visible);
    bool counts = false;
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0) {
            break;
        }
        const u32 value = b.r32(item + 4);
        switch (b.r32(item)) {
        case ndk::PGA_Freedom:
            pflags = (pflags & ~(ndk::FREEHORIZ | ndk::FREEVERT)) |
                     (value & (ndk::FREEHORIZ | ndk::FREEVERT));
            break;
        case ndk::PGA_Borderless:
            pflags = value != 0 ? pflags | ndk::PROPBORDERLESS : pflags & ~ndk::PROPBORDERLESS;
            break;
        case ndk::PGA_NewLook:
            pflags = value != 0 ? pflags | ndk::PROPNEWLOOK : pflags & ~ndk::PROPNEWLOOK;
            break;
        case ndk::PGA_HorizPot:
            b.w16(info + ndk::pi_HorizPot, value);
            break;
        case ndk::PGA_HorizBody:
            b.w16(info + ndk::pi_HorizBody, value);
            break;
        case ndk::PGA_VertPot:
            b.w16(info + ndk::pi_VertPot, value);
            break;
        case ndk::PGA_VertBody:
            b.w16(info + ndk::pi_VertBody, value);
            break;
        case ndk::PGA_Total:
            b.w32(data + prop_Total, value);
            counts = true;
            break;
        case ndk::PGA_Visible:
            b.w32(data + prop_Visible, value);
            counts = true;
            break;
        case ndk::PGA_Top:
            b.w32(data + prop_Top, value);
            counts = true;
            break;
        default:
            break;
        }
        if (!b.ok()) {
            return 0;
        }
    }
    b.w16(info + ndk::pi_Flags, pflags);
    if (counts) {
        state |= kPropCounts;
        const u32 total = b.r32(data + prop_Total);
        const u32 visible = b.r32(data + prop_Visible);
        const u32 range = total > visible ? total - visible : 0;
        // PGA_Top is a signed count: above the first line is the first.
        const i32 asked = static_cast<i32>(b.r32(data + prop_Top));
        const u32 top = asked < 0 ? 0 : std::min(static_cast<u32>(asked), range);
        b.w32(data + prop_Top, top);
        const bool horizontal = (pflags & ndk::FREEHORIZ) != 0;
        b.w16(info + (horizontal ? ndk::pi_HorizPot : ndk::pi_VertPot),
              prop_pot(total, visible, top));
        b.w16(info + (horizontal ? ndk::pi_HorizBody : ndk::pi_VertBody),
              prop_body(total, visible));
    }
    b.w32(data + prop_State, state);
    u32 changed = 0;
    for (u32 i = 0; i < 5; ++i) {
        changed += b.r16(info + kWatched[i]) != before[i] ? 1 : 0;
    }
    changed += b.r32(data + prop_Top) != before_top ? 1 : 0;
    changed += b.r32(data + prop_Total) != before_total ? 1 : 0;
    changed += b.r32(data + prop_Visible) != before_visible ? 1 : 0;
    return changed;
}

void Intuition::prop_top_from_pots(Bus& b, u32 data) {
    if ((b.r32(data + prop_State) & kPropCounts) == 0) {
        return;
    }
    const u32 info = data + prop_Info;
    const bool horizontal = (b.r16(info + ndk::pi_Flags) & ndk::FREEHORIZ) != 0;
    const u32 pot = b.r16(info + (horizontal ? ndk::pi_HorizPot : ndk::pi_VertPot));
    b.w32(data + prop_Top,
          prop_top(b.r32(data + prop_Total), b.r32(data + prop_Visible), pot));
}

// With PGA_Total given, the targets hear PGA_Top; otherwise the pot of
// the way the knob moves.
void Intuition::notify_prop(Bus& b, u32 gadget, u32 data, u32 info, bool interim) {
    const u32 pinfo = data + prop_Info;
    const bool horizontal = (b.r16(pinfo + ndk::pi_Flags) & ndk::FREEHORIZ) != 0;
    u32 pairs[2];
    if ((b.r32(data + prop_State) & kPropCounts) != 0) {
        pairs[0] = ndk::PGA_Top;
        pairs[1] = b.r32(data + prop_Top);
    } else {
        pairs[0] = horizontal ? ndk::PGA_HorizPot : ndk::PGA_VertPot;
        pairs[1] = b.r16(pinfo + (horizontal ? ndk::pi_HorizPot : ndk::pi_VertPot));
    }
    if (b.ok()) {
        boopsi_.notify_attrs(gadget, pairs, 1, info, interim ? ndk::OPUF_INTERIM : 0);
    }
}

bool Intuition::page_prop(Bus& b, u32 gadget, u32 data, u32 info, i32 wx, i32 wy) {
    const WindowView w = load_window(b, info != 0 ? b.r32(info + ndk::gi_Window) : 0);
    if (!w.ok) {
        return false;
    }
    const PropGeometry g = load_prop_geometry(b, w, gadget);
    if (!g.ok) {
        return false;
    }
    // Which way the point lies from the knob, along the way it moves.
    const bool horizontal = (g.pflags & ndk::FREEHORIZ) != 0;
    const bool has_knob = g.knob.x0 <= g.knob.x1 && g.knob.y0 <= g.knob.y1;
    const i32 at = horizontal ? wx : wy;
    const i32 low = horizontal ? g.knob.x0 : g.knob.y0;
    const i32 high = horizontal ? g.knob.x1 : g.knob.y1;
    const i32 step = !has_knob ? 0 : (at < low ? -1 : (at > high ? 1 : 0));
    if (step == 0 || (g.pflags & (ndk::FREEHORIZ | ndk::FREEVERT)) == 0) {
        return false;
    }
    const u32 pot_at = g.pi + (horizontal ? ndk::pi_HorizPot : ndk::pi_VertPot);
    const u32 pot = horizontal ? g.hpot : g.vpot;
    u32 moved = pot;
    if ((b.r32(data + prop_State) & kPropCounts) != 0) {
        // A page is PGA_Visible lines.
        const u32 total = b.r32(data + prop_Total);
        const u32 visible = b.r32(data + prop_Visible);
        const u32 range = total > visible ? total - visible : 0;
        const u32 top = b.r32(data + prop_Top);
        const u32 next = step < 0 ? (top > visible ? top - visible : 0)
                                  : std::min<u32>(top + visible, range);
        if (next == top) {
            return false;
        }
        b.w32(data + prop_Top, next);
        moved = prop_pot(total, visible, next);
    } else {
        const u32 body = horizontal ? g.hbody : g.vbody;
        moved = step < 0 ? (pot > body ? pot - body : 0)
                         : std::min<u32>(pot + body, ndk::MAXPOT);
        if (moved == pot) {
            return false;
        }
    }
    b.w16(pot_at, moved);
    render_gadget(b, gadget, info, ndk::GREDRAW_UPDATE);
    notify_prop(b, gadget, data, info, true);
    return true;
}

// propgclass: a prop gadget of Intuition's own kind, drawn and moved as
// one, whose PropInfo is its instance data. PGA_Total, PGA_Visible and
// PGA_Top set the knob as a count of lines; moving it tells the targets
// its new place, as interim changes while it moves and finally when let
// go. A press in the container beside the knob moves it a page, and again
// with each timer event while held.
u32 Intuition::prop_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    const u32 data = object + b.r16(cl + ndk::cl_InstOffset);
    const u32 pinfo = data + prop_Info;
    const auto window_of = [&](u32 info) {
        return load_window(b, info != 0 ? b.r32(info + ndk::gi_Window) : 0);
    };
    const auto finish = [&](u32 info) {
        const u32 state = b.r32(data + prop_State);
        b.w32(data + prop_State, state & kPropCounts);
        b.w16(pinfo + ndk::pi_Flags, b.r16(pinfo + ndk::pi_Flags) & ~ndk::KNOBHIT);
        b.w16(object + ndk::gg_Flags, b.r16(object + ndk::gg_Flags) & ~ndk::GFLG_SELECTED);
        if ((state & kPropDragging) != 0) {
            render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
        }
    };
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        const u32 made_data = made + b.r16(cl + ndk::cl_InstOffset);
        const u32 made_info = made_data + prop_Info;
        b.w32(made + ndk::gg_SpecialInfo, made_info);
        b.w16(made_info + ndk::pi_Flags, ndk::AUTOKNOB | ndk::FREEVERT);
        b.w16(made_info + ndk::pi_HorizBody, ndk::MAXBODY);
        b.w16(made_info + ndk::pi_VertBody, ndk::MAXBODY);
        b.w32(made_data + prop_Visible, 1);
        set_prop_attrs(b, made_data, b.r32(msg + 4));
        return b.ok() ? made : 0;
    }
    case ndk::OM_SET:
    case ndk::OM_UPDATE: {
        const u32 result = boopsi_.call_super(cl, object, msg);
        const u32 changed = set_prop_attrs(b, data, b.r32(msg + 4));
        const u32 info = b.r32(msg + 8);
        if (changed != 0 && info != 0) {
            render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
        }
        return result + changed;
    }
    case ndk::OM_GET: {
        const u32 attr = b.r32(msg + 4);
        const u32 storage = b.r32(msg + 8);
        u32 value = 0;
        switch (attr) {
        case ndk::PGA_Freedom:
            value = b.r16(pinfo + ndk::pi_Flags) & (ndk::FREEHORIZ | ndk::FREEVERT);
            break;
        case ndk::PGA_HorizPot:
            value = b.r16(pinfo + ndk::pi_HorizPot);
            break;
        case ndk::PGA_HorizBody:
            value = b.r16(pinfo + ndk::pi_HorizBody);
            break;
        case ndk::PGA_VertPot:
            value = b.r16(pinfo + ndk::pi_VertPot);
            break;
        case ndk::PGA_VertBody:
            value = b.r16(pinfo + ndk::pi_VertBody);
            break;
        case ndk::PGA_Total:
            value = b.r32(data + prop_Total);
            break;
        case ndk::PGA_Visible:
            value = b.r32(data + prop_Visible);
            break;
        case ndk::PGA_Top:
            value = b.r32(data + prop_Top);
            break;
        default:
            return boopsi_.call_super(cl, object, msg);
        }
        b.w32(storage, value);
        return b.ok() ? 1 : 0;
    }
    case ndk::GM_RENDER: {
        const u32 info = b.r32(msg + 4);
        WindowView w = window_of(info);
        const WindowRecord* rec = w.ok ? find_window_record(w.window) : nullptr;
        const ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
        w.rp = b.r32(msg + 8);
        if (srec == nullptr || w.rp == 0) {
            return 0;
        }
        draw_prop_gadget(*graphics_, b, w, object,
                         screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth)));
        return 0;
    }
    case ndk::GM_GOACTIVE: {
        const u32 info = b.r32(msg + 4);
        const WindowView w = window_of(info);
        if (b.r32(msg + gpi_IEvent) == 0 || !w.ok) {
            return ndk::GMR_NOREUSE;
        }
        const PropGeometry g = load_prop_geometry(b, w, object);
        if (!g.ok) {
            return ndk::GMR_NOREUSE;
        }
        i32 x = 0;
        i32 y = 0;
        input_point(b, msg, x, y);
        const i32 wx = g.box.x0 + x;
        const i32 wy = g.box.y0 + y;
        if (g.knob.x0 <= g.knob.x1 && g.knob.y0 <= g.knob.y1 && in_rect(g.knob, wx, wy)) {
            b.w16(pinfo + ndk::pi_Flags, g.pflags | ndk::KNOBHIT);
            b.w16(object + ndk::gg_Flags, b.r16(object + ndk::gg_Flags) | ndk::GFLG_SELECTED);
            b.w16(data + prop_GrabX, static_cast<u32>(wx - g.knob.x0));
            b.w16(data + prop_GrabY, static_cast<u32>(wy - g.knob.y0));
            b.w32(data + prop_State, (b.r32(data + prop_State) & kPropCounts) | kPropDragging);
            render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
            return ndk::GMR_MEACTIVE;
        }
        b.w32(data + prop_State, (b.r32(data + prop_State) & kPropCounts) | kPropPaging);
        page_prop(b, object, data, info, wx, wy);
        return ndk::GMR_MEACTIVE;
    }
    case ndk::GM_HANDLEINPUT: {
        const u32 info = b.r32(msg + 4);
        const u32 event = b.r32(msg + gpi_IEvent);
        const u32 kind = b.r8(event + ie_Class);
        const u32 code = b.r16(event + ie_Code);
        const u32 state = b.r32(data + prop_State);
        const WindowView w = window_of(info);
        if (!b.ok() || !w.ok) {
            finish(info);
            return ndk::GMR_NOREUSE;
        }
        const PropGeometry g = load_prop_geometry(b, w, object);
        i32 x = 0;
        i32 y = 0;
        input_point(b, msg, x, y);
        const i32 wx = g.box.x0 + x;
        const i32 wy = g.box.y0 + y;
        if (kind == IECLASS_TIMER) {
            if ((state & kPropPaging) != 0 && in_rect(g.box, wx, wy) && !in_rect(g.knob, wx, wy)) {
                page_prop(b, object, data, info, wx, wy);
            }
            return ndk::GMR_MEACTIVE;
        }
        if (kind != IECLASS_RAWMOUSE) {
            return ndk::GMR_MEACTIVE;
        }
        if (code == IECODE_RBUTTON) {
            finish(info);
            return ndk::GMR_REUSE;
        }
        if ((state & kPropDragging) != 0 && g.ok) {
            u32 hpot = g.hpot;
            u32 vpot = g.vpot;
            if ((g.pflags & ndk::FREEHORIZ) != 0 && g.travel_x > 0) {
                const i32 grab = static_cast<i16>(b.r16(data + prop_GrabX));
                hpot = pot_from_offset(wx - grab - g.inner.x0, g.travel_x);
            }
            if ((g.pflags & ndk::FREEVERT) != 0 && g.travel_y > 0) {
                const i32 grab = static_cast<i16>(b.r16(data + prop_GrabY));
                vpot = pot_from_offset(wy - grab - g.inner.y0, g.travel_y);
            }
            if (hpot != g.hpot || vpot != g.vpot) {
                const u32 top = b.r32(data + prop_Top);
                b.w16(pinfo + ndk::pi_HorizPot, hpot);
                b.w16(pinfo + ndk::pi_VertPot, vpot);
                prop_top_from_pots(b, data);
                render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
                // Counted in lines, the targets hear only of a new top line.
                if ((state & kPropCounts) == 0 || b.r32(data + prop_Top) != top) {
                    notify_prop(b, object, data, info, true);
                }
            }
        }
        if (code == (IECODE_LBUTTON | IECODE_UP_PREFIX)) {
            finish(info);
            notify_prop(b, object, data, info, false);
            b.w32(b.r32(msg + gpi_Termination), b.r32(data + prop_Top));
            return ndk::GMR_NOREUSE | ndk::GMR_VERIFY;
        }
        return ndk::GMR_MEACTIVE;
    }
    case ndk::GM_GOINACTIVE:
        finish(b.r32(msg + 4));
        return 0;
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

namespace {

// strgclass's instance data: the StringInfo its SpecialInfo points at,
// then its StringExtend, the buffers the class allocated and their sizes,
// and what the gadget is doing.
constexpr u32 strg_Info = 0;
constexpr u32 strg_Extend = ndk::StringInfo_SIZEOF;
constexpr u32 strg_Owned = strg_Extend + ndk::StringExtend_SIZEOF;
constexpr u32 strg_BufferBytes = strg_Owned + 4;
constexpr u32 strg_UndoBytes = strg_BufferBytes + 4;
constexpr u32 strg_WorkBytes = strg_UndoBytes + 4;
constexpr u32 strg_State = strg_WorkBytes + 4;
static_assert(kStrgClassBytes == strg_State + 4);
constexpr u32 kStrgOwnsBuffer = 1;
constexpr u32 kStrgOwnsUndo = 2;
constexpr u32 kStrgOwnsWork = 4;
// strg_State: the gadget is being edited; the user ended the editing with
// a key that keeps the text; STRINGA_Pens and STRINGA_ActivePens were
// given, else the text is drawn in pen 1 on pen 0.
constexpr u32 kStrgEditing = 1;
constexpr u32 kStrgKept = 2;
constexpr u32 kStrgPens = 4;
constexpr u32 kStrgActivePens = 8;
constexpr u32 kStrgDefaultMaxChars = 128;
constexpr u32 kStrgLongMaxChars = 15;

// Whether the string info already holds the text at reads, cut to
// MaxChars - 1 bytes with a terminating zero; the cursor's place counts.
template <typename CharAt>
bool strg_text_differs(Bus& b, u32 data, CharAt reads) {
    const u32 info = data + strg_Info;
    const u32 buffer = b.r32(info + ndk::si_Buffer);
    if (buffer == 0) {
        return true;
    }
    const u32 max = b.r16(info + ndk::si_MaxChars);
    const u32 room = max > 0 ? max - 1 : 0;
    u32 length = 0;
    while (length < room && reads(length) != 0) {
        if (b.r8(buffer + length) != reads(length)) {
            return true;
        }
        ++length;
    }
    return b.r8(buffer + length) != 0 || b.r16(info + ndk::si_NumChars) != length ||
           b.r16(info + ndk::si_BufferPos) != 0 || b.r16(info + ndk::si_DispPos) != 0;
}

// Writes the text at reads into the buffer, at most MaxChars - 1 bytes,
// and puts the cursor back at its start.
template <typename CharAt>
void strg_store_text(Bus& b, u32 data, CharAt reads) {
    const u32 info = data + strg_Info;
    const u32 buffer = b.r32(info + ndk::si_Buffer);
    if (buffer == 0) {
        return;
    }
    const u32 max = b.r16(info + ndk::si_MaxChars);
    const u32 room = max > 0 ? max - 1 : 0;
    u32 length = 0;
    while (length < room && reads(length) != 0) {
        b.w8(buffer + length, reads(length));
        ++length;
    }
    b.w8(buffer + length, 0);
    b.w16(info + ndk::si_NumChars, length);
    b.w16(info + ndk::si_BufferPos, 0);
    b.w16(info + ndk::si_DispPos, 0);
}

// NumChars from the text the buffer holds, up to its zero and at most
// MaxChars - 1 bytes, as a program may write the text there itself; the
// cursor and the display position stay within it.
void strg_count_text(Bus& b, u32 info) {
    const u32 buffer = b.r32(info + ndk::si_Buffer);
    const u32 max = b.r16(info + ndk::si_MaxChars);
    const u32 room = max > 0 ? max - 1 : 0;
    u32 length = 0;
    while (buffer != 0 && length < room && b.r8(buffer + length) != 0 && b.ok()) {
        ++length;
    }
    if (!b.ok()) {
        return;
    }
    b.w16(info + ndk::si_NumChars, length);
    if (b.r16(info + ndk::si_BufferPos) > length) {
        b.w16(info + ndk::si_BufferPos, length);
    }
    if (b.r16(info + ndk::si_DispPos) > length) {
        b.w16(info + ndk::si_DispPos, length);
    }
}

}

void Intuition::assign_strg_buffer(Bus& b, u32 data, u32 field, u32 bytes_at, u32 owns,
                                   u32 value, bool allocate) {
    const u32 owned = b.r32(data + strg_Owned);
    const u32 old = b.r32(field);
    if ((owned & owns) != 0) {
        // The block it made, given back to it, stays its own.
        if (old == value) {
            return;
        }
        exec_->free_mem(old, b.r32(data + bytes_at));
        b.w32(data + strg_Owned, owned & ~owns);
    }
    if (value == 0 && allocate) {
        const u32 bytes = b.r16(data + strg_Info + ndk::si_MaxChars);
        const u32 memory = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (memory != 0) {
            b.w32(data + strg_Owned, b.r32(data + strg_Owned) | owns);
            b.w32(data + bytes_at, bytes);
        }
        value = memory;
    }
    b.w32(field, value);
}

void Intuition::free_strg_buffers(Bus& b, u32 data) {
    const u32 owned = b.r32(data + strg_Owned);
    if ((owned & kStrgOwnsBuffer) != 0) {
        exec_->free_mem(b.r32(data + strg_Info + ndk::si_Buffer), b.r32(data + strg_BufferBytes));
    }
    if ((owned & kStrgOwnsUndo) != 0) {
        exec_->free_mem(b.r32(data + strg_Info + ndk::si_UndoBuffer),
                        b.r32(data + strg_UndoBytes));
    }
    if ((owned & kStrgOwnsWork) != 0) {
        exec_->free_mem(b.r32(data + strg_Extend + ndk::sex_WorkBuffer),
                        b.r32(data + strg_WorkBytes));
    }
    b.w32(data + strg_Owned, 0);
}

// The string info and StringExtend from the STRINGA_ tags. MaxChars,
// Buffer, UndoBuffer and WorkBuffer are the initial sizes and blocks the
// class keeps, and only a new object has them; a change of text, value,
// position or look answers 1.
u32 Intuition::set_strg_attrs(Bus& b, u32 gadget, u32 data, u32 tags, bool initial) {
    const u32 info = data + strg_Info;
    const u32 extend = data + strg_Extend;
    bool changed = false;
    if (initial) {
        u32 budget = tags::kMaxTagItems;
        u32 at = tags;
        for (;;) {
            const u32 item = tags::next(b, at, budget);
            if (item == 0) {
                break;
            }
            const u32 tag = b.r32(item);
            const u32 value = b.r32(item + 4);
            if (tag == ndk::STRINGA_MaxChars) {
                const u32 max = value & 0xFFFF;
                b.w16(info + ndk::si_MaxChars, max != 0 ? max : 1);
            } else if (tag == ndk::STRINGA_Buffer) {
                assign_strg_buffer(b, data, info + ndk::si_Buffer, strg_BufferBytes,
                                   kStrgOwnsBuffer, value, false);
            } else if (tag == ndk::STRINGA_UndoBuffer) {
                assign_strg_buffer(b, data, info + ndk::si_UndoBuffer, strg_UndoBytes,
                                   kStrgOwnsUndo, value, false);
            } else if (tag == ndk::STRINGA_WorkBuffer) {
                assign_strg_buffer(b, data, extend + ndk::sex_WorkBuffer, strg_WorkBytes,
                                   kStrgOwnsWork, value, false);
            }
        }
        if (b.r32(info + ndk::si_Buffer) == 0) {
            assign_strg_buffer(b, data, info + ndk::si_Buffer, strg_BufferBytes,
                               kStrgOwnsBuffer, 0, true);
        }
        if (b.r32(info + ndk::si_UndoBuffer) == 0) {
            assign_strg_buffer(b, data, info + ndk::si_UndoBuffer, strg_UndoBytes,
                               kStrgOwnsUndo, 0, true);
        }
        if (b.r32(extend + ndk::sex_WorkBuffer) == 0) {
            assign_strg_buffer(b, data, extend + ndk::sex_WorkBuffer, strg_WorkBytes,
                               kStrgOwnsWork, 0, true);
        }
    }
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0) {
            break;
        }
        const u32 tag = b.r32(item);
        const u32 value = b.r32(item + 4);
        switch (tag) {
        case ndk::STRINGA_MaxChars:
        case ndk::STRINGA_WorkBuffer:
            break;
        case ndk::STRINGA_Buffer:
            if (!initial) {
                const u32 old = b.r32(info + ndk::si_Buffer);
                assign_strg_buffer(b, data, info + ndk::si_Buffer, strg_BufferBytes,
                                   kStrgOwnsBuffer, value, true);
                changed |= b.r32(info + ndk::si_Buffer) != old;
            }
            strg_count_text(b, info);
            break;
        case ndk::STRINGA_UndoBuffer:
            if (!initial) {
                const u32 old = b.r32(info + ndk::si_UndoBuffer);
                assign_strg_buffer(b, data, info + ndk::si_UndoBuffer, strg_UndoBytes,
                                   kStrgOwnsUndo, value, true);
                changed |= b.r32(info + ndk::si_UndoBuffer) != old;
            }
            break;
        case ndk::STRINGA_BufferPos: {
            const u32 pos = std::min(value, static_cast<u32>(b.r16(info + ndk::si_NumChars)));
            changed |= b.r16(info + ndk::si_BufferPos) != pos;
            b.w16(info + ndk::si_BufferPos, pos);
            break;
        }
        case ndk::STRINGA_DispPos: {
            const u32 pos = std::min(value, static_cast<u32>(b.r16(info + ndk::si_NumChars)));
            changed |= b.r16(info + ndk::si_DispPos) != pos;
            b.w16(info + ndk::si_DispPos, pos);
            break;
        }
        case ndk::STRINGA_AltKeyMap: {
            changed |= b.r32(info + ndk::si_AltKeyMap) != value;
            b.w32(info + ndk::si_AltKeyMap, value);
            const u32 activation = b.r16(gadget + ndk::gg_Activation);
            changed |= ((activation & ndk::GACT_ALTKEYMAP) != 0) != (value != 0);
            b.w16(gadget + ndk::gg_Activation,
                  value != 0 ? activation | ndk::GACT_ALTKEYMAP
                             : activation & ~ndk::GACT_ALTKEYMAP);
            break;
        }
        case ndk::STRINGA_Font:
            changed |= b.r32(extend + ndk::sex_Font) != value;
            b.w32(extend + ndk::sex_Font, value);
            break;
        case ndk::STRINGA_Pens:
        case ndk::STRINGA_ActivePens: {
            // The text pen is the low byte. The background pen is the next
            // byte, as the StringExtend keeps them, or the upper word, as
            // ReAction's string gadget packs them.
            const u32 at = tag == ndk::STRINGA_Pens ? ndk::sex_Pens : ndk::sex_ActivePens;
            const u32 text = value & 0xFF;
            const u32 back = (value & 0xFF00) != 0 ? (value >> 8) & 0xFF : (value >> 16) & 0xFF;
            changed |= b.r8(extend + at) != text || b.r8(extend + at + 1) != back;
            b.w8(extend + at, text);
            b.w8(extend + at + 1, back);
            b.w32(data + strg_State,
                  b.r32(data + strg_State) |
                      (tag == ndk::STRINGA_Pens ? kStrgPens : kStrgActivePens));
            break;
        }
        case ndk::STRINGA_EditHook:
            changed |= b.r32(extend + ndk::sex_EditHook) != value;
            b.w32(extend + ndk::sex_EditHook, value);
            break;
        case ndk::STRINGA_EditModes:
            changed |= b.r32(extend + ndk::sex_InitialModes) != value;
            b.w32(extend + ndk::sex_InitialModes, value);
            break;
        case ndk::STRINGA_ReplaceMode:
        case ndk::STRINGA_FixedFieldMode:
        case ndk::STRINGA_NoFilterMode: {
            const u32 bit = tag == ndk::STRINGA_ReplaceMode     ? ndk::SGM_REPLACE
                            : tag == ndk::STRINGA_FixedFieldMode ? ndk::SGM_FIXEDFIELD
                                                                 : ndk::SGM_NOFILTER;
            const u32 modes = b.r32(extend + ndk::sex_InitialModes);
            const u32 next = value != 0 ? modes | bit : modes & ~bit;
            changed |= modes != next;
            b.w32(extend + ndk::sex_InitialModes, next);
            break;
        }
        case ndk::STRINGA_Justification: {
            constexpr u32 kSide = ndk::GACT_STRINGCENTER | ndk::GACT_STRINGRIGHT;
            const u32 activation = b.r16(gadget + ndk::gg_Activation);
            const u32 next = (activation & ~kSide) | (value & kSide);
            changed |= activation != next;
            b.w16(gadget + ndk::gg_Activation, next);
            break;
        }
        case ndk::STRINGA_ExitHelp: {
            const u32 modes = b.r32(extend + ndk::sex_InitialModes);
            const u32 next = value != 0 ? modes | ndk::SGM_EXITHELP
                                        : modes & ~ndk::SGM_EXITHELP;
            changed |= modes != next;
            b.w32(extend + ndk::sex_InitialModes, next);
            break;
        }
        case ndk::STRINGA_TextVal: {
            const auto reads = [&](u32 i) { return value != 0 ? b.r8(value + i) : 0u; };
            if (strg_text_differs(b, data, reads)) {
                changed = true;
                strg_store_text(b, data, reads);
            }
            break;
        }
        case ndk::STRINGA_LongVal: {
            const i32 number = static_cast<i32>(value);
            u8 digits[12] = {};
            u32 length = 0;
            u64 magnitude = number < 0 ? static_cast<u64>(-static_cast<i64>(number))
                                       : static_cast<u64>(number);
            do {
                digits[length++] = static_cast<u8>('0' + magnitude % 10);
                magnitude /= 10;
            } while (magnitude != 0);
            if (number < 0) {
                digits[length++] = '-';
            }
            u8 text[12] = {};
            for (u32 i = 0; i < length; ++i) {
                text[i] = digits[length - 1 - i];
            }
            const auto reads = [&](u32 i) { return i < length ? text[i] : u8{0}; };
            changed |= b.r32(info + ndk::si_LongInt) != value;
            changed |= (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_LONGINT) == 0;
            b.w32(info + ndk::si_LongInt, value);
            b.w16(gadget + ndk::gg_Activation,
                  b.r16(gadget + ndk::gg_Activation) | ndk::GACT_LONGINT);
            if (strg_text_differs(b, data, reads)) {
                changed = true;
                strg_store_text(b, data, reads);
            }
            break;
        }
        default:
            break;
        }
    }
    return b.ok() && changed ? 1 : 0;
}

// strgclass: Intuition's string gadget class. Its StringInfo and
// StringExtend are the object's instance data, and the STRINGA_
// attributes set its text, position and look. It draws and edits its text
// as a string gadget of the old kind does.
u32 Intuition::strg_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    const u32 data = object + b.r16(cl + ndk::cl_InstOffset);
    const u32 info = data + strg_Info;
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        const u32 tags = b.r32(msg + 4);
        const u32 made_data = made + b.r16(cl + ndk::cl_InstOffset);
        const u32 made_info = made_data + strg_Info;
        b.w32(made + ndk::gg_SpecialInfo, made_info);
        b.w32(made_info + ndk::si_Extension, made_data + strg_Extend);
        b.w16(made + ndk::gg_Activation,
              b.r16(made + ndk::gg_Activation) | ndk::GACT_STRINGEXTEND);
        b.w16(made_info + ndk::si_MaxChars,
              tags::find(b, ndk::STRINGA_LongVal, tags) != 0 ? kStrgLongMaxChars
                                                            : kStrgDefaultMaxChars);
        set_strg_attrs(b, made, made_data, tags, true);
        if (!b.ok() || b.r32(made_info + ndk::si_Buffer) == 0 ||
            b.r32(made_info + ndk::si_UndoBuffer) == 0 ||
            b.r32(made_data + strg_Extend + ndk::sex_WorkBuffer) == 0) {
            free_strg_buffers(b, made_data);
            const u32 dispose[] = {ndk::OM_DISPOSE};
            boopsi_.send(cl, made, dispose, 1);
            return 0;
        }
        return made;
    }
    case ndk::OM_SET:
    case ndk::OM_UPDATE: {
        const u32 result = boopsi_.call_super(cl, object, msg);
        const u32 changed = set_strg_attrs(b, object, data, b.r32(msg + 4), false);
        const u32 render_info = b.r32(msg + 8);
        if (changed != 0 && render_info != 0) {
            render_gadget(b, object, render_info, ndk::GREDRAW_UPDATE);
        }
        return result + changed;
    }
    case ndk::OM_GET: {
        const u32 attr = b.r32(msg + 4);
        const u32 storage = b.r32(msg + 8);
        if (attr == ndk::STRINGA_TextVal) {
            b.w32(storage, b.r32(info + ndk::si_Buffer));
            return b.ok() ? 1 : 0;
        }
        if (attr == ndk::STRINGA_LongVal) {
            b.w32(storage, b.r32(info + ndk::si_LongInt));
            return b.ok() ? 1 : 0;
        }
        return boopsi_.call_super(cl, object, msg);
    }
    case ndk::OM_DISPOSE:
        free_strg_buffers(b, data);
        return boopsi_.call_super(cl, object, msg);
    case ndk::GM_RENDER:
        strg_count_text(b, info);
        strg_render(b, object, data, b.r32(msg + 4), b.r32(msg + 8));
        return 0;
    case ndk::GM_HITTEST: {
        const i32 x = static_cast<i16>(b.r16(msg + 8));
        const i32 y = static_cast<i16>(b.r16(msg + 10));
        const Rect box = strg_box(b, object, b.r32(msg + 4));
        return x >= 0 && y >= 0 && x <= box.x1 - box.x0 && y <= box.y1 - box.y0
                   ? ndk::GMR_GADGETHIT
                   : 0;
    }
    case ndk::GM_GOACTIVE:
        return strg_go_active(b, object, data, msg);
    case ndk::GM_HANDLEINPUT:
        return strg_handle_input(b, object, data, msg);
    case ndk::GM_GOINACTIVE:
        strg_go_inactive(b, object, data, b.r32(msg + 4));
        return 0;
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

// --- string gadgets -------------------------------------------------------

// The part of a string gadget's box its text shows in; gadtools frames
// its own.
Rect Intuition::string_text_box(Bus& b, u32 window, u32 gadget) {
    const WindowView w = load_window(b, window);
    Rect box = resolve_gadget_box(b, w, gadget);
    if ((b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GADTOOLS) != 0) {
        box.x0 += 4;
        box.x1 -= 4;
    }
    return box;
}

u32 Intuition::string_font(Bus& b, u32 window, u32 gadget) const {
    const u32 extend = string_extend(b, gadget);
    const u32 own = extend != 0 ? b.r32(extend + ndk::sex_Font) : 0;
    return own != 0 && b.ok() ? own : window_metrics(window).font;
}

// A string gadget has a StringExtend when its Flags say GFLG_STRINGEXTEND
// or its Activation GACT_STRINGEXTEND, which mean the same.
u32 Intuition::string_extend(Bus& b, u32 gadget) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    const bool has = (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_STRINGEXTEND) != 0 ||
                     (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_STRINGEXTEND) != 0;
    const u32 extend = has && si != 0 ? b.r32(si + ndk::si_Extension) : 0;
    return b.ok() ? extend : 0;
}

// The text from the display position on, and while it is being edited the
// cursor as a complemented character cell, which the display position
// keeps in view.
void Intuition::draw_string_gadget(Bus& b, u32 window, u32 rp, u32 gadget) {
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::RefreshGadgets, window});
        return;
    }
    if (!window_open(window)) {
        return;
    }
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    if (!b.ok() || rp == 0 || si == 0) {
        return;
    }
    const bool framed = gadtools_draws(b, window, rp, gadget);
    draw_string_text(b, rp, gadget,
                     StringLook{string_text_box(b, window, gadget), string_font(b, window, gadget),
                                1, 0, !framed, string_.gadget == gadget});
}

void Intuition::draw_string_text(Bus& b, u32 rp, u32 gadget, const StringLook& look) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    const Rect box = look.box;
    if (!b.ok() || rp == 0 || si == 0 || box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    const u32 font = look.font;
    const Graphics::FontMetrics cell = graphics_->font_metrics(font);
    const i32 width = box.x1 - box.x0 + 1;
    const u32 buffer = b.r32(si + ndk::si_Buffer);
    const u32 count = b.r16(si + ndk::si_NumChars);
    const u32 pos = b.r16(si + ndk::si_BufferPos);
    u32 disp = b.r16(si + ndk::si_DispPos);
    // The text from the display position on, at most a buffer full, and
    // the cell the cursor has past its end.
    u8 text[256];
    const auto load = [&]() {
        u32 length = 0;
        for (u32 i = disp; i < count && length < sizeof text && buffer != 0; ++i) {
            text[length++] = static_cast<u8>(b.r8(buffer + i));
        }
        return length;
    };
    const auto span = [&](u32 chars) {
        return static_cast<i32>(graphics_->text_width(font, text, chars));
    };
    const auto cursor_width = [&](u32 at, u32 length) {
        return at < length ? span(at + 1) - span(at) : cell.x_size;
    };
    u32 length = load();
    const bool editing = look.editing;
    if (editing && width >= cell.x_size) {
        // The display position moves until the cursor's cell is in view.
        if (pos < disp) {
            disp = pos;
            length = load();
        }
        if (pos - disp > sizeof text) {
            disp = pos - sizeof text;
            length = load();
        }
        while (pos > disp && span(pos - disp) + cursor_width(pos - disp, length) > width) {
            ++disp;
            length = load();
        }
        b.w16(si + ndk::si_DispPos, disp);
    }
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    const u32 cx = b.r16(rp + ndk::rp_cp_x);
    const u32 cy = b.r16(rp + ndk::rp_cp_y);
    const i32 top = box.y0 + (box.y1 - box.y0 + 1 - cell.y_size) / 2;
    if (look.fill) {
        graphics_->set_pens(rp, look.back_pen, 0, ndk::JAM1);
        graphics_->rect_fill(rp, box.x0, box.y0, box.x1, box.y1);
    }
    const u32 shown = graphics_->text_fit(font, text, length, width);
    if (shown != 0 && b.ok()) {
        graphics_->set_pens(rp, look.text_pen, 0, ndk::JAM1);
        graphics_->move(rp, box.x0, top + cell.baseline);
        graphics_->plain_text_in(rp, font, text, shown);
    }
    if (editing && pos >= disp && pos - disp <= length) {
        const u32 at = pos - disp;
        const i32 x = box.x0 + span(at);
        const i32 cursor = cursor_width(at, length);
        if (x + cursor - 1 <= box.x1) {
            complement_box(b, rp, Rect{x, top, x + cursor - 1, top + cell.y_size - 1});
        }
    }
    graphics_->set_pens(rp, fg, bg, mode);
    b.w16(rp + ndk::rp_cp_x, cx);
    b.w16(rp + ndk::rp_cp_y, cy);
}

bool Intuition::activate_string(u32 gadget, u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ActivateGadget)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kActivateGadget, base_,
                                                 args_of<kActivateGadget>(gadget, window, 0));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return activate_string_body(gadget, window);
}

// body of: ActivateGadget activate_string activate_gadget
bool Intuition::activate_string_body(u32 gadget, u32 window) {
    if (machine_ == nullptr || gadget == 0 || !window_open(window)) {
        return false;
    }
    Bus b(*machine_);
    const u32 type = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    if (b.ok() && type == ndk::GTYP_CUSTOMGADGET) {
        return activate_custom(b, window, gadget);
    }
    if (!b.ok() || type != ndk::GTYP_STRGADGET || (flags & ndk::GFLG_DISABLED) != 0 ||
        b.r32(gadget + ndk::gg_SpecialInfo) == 0) {
        return false;
    }
    // An active BOOPSI gadget ends first, as for one of those, so that one
    // gadget only has the keys.
    if (custom_.gadget != 0) {
        if (custom_calls_ != 0 || (buttons_ & kMouseLeft) != 0) {
            return false;
        }
        abort_custom_gadget();
        if (custom_.gadget != 0 || !window_open(window)) {
            return false;
        }
    }
    if (string_.gadget != 0 && string_.gadget != gadget) {
        end_string(false, 0);
    }
    string_ = ActiveString{window, gadget, 0};
    const WindowRecord* rec = find_window_record(window);
    if (rec != nullptr) {
        draw_string_gadget(b, window, rec->rp, gadget);
    }
    return true;
}

// A press on a string gadget makes it the one being edited, with the
// cursor at the character under the pointer.
bool Intuition::hit_string_gadget(Bus& b, u32 window, i32 x, i32 y) {
    const WindowView w = load_window(b, window);
    if (!w.ok) {
        return false;
    }
    u32 gadget = w.first_gadget;
    for (u32 step = 0; step < kMaxGadgets && gadget != 0; ++step) {
        const u32 type = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return false;
        }
        if (type == ndk::GTYP_STRGADGET &&
            in_rect(resolve_gadget_box(b, w, gadget), x - w.left, y - w.top)) {
            LockSet locks(*exec_);
            if (!take_window(locks, window) || !window_open(window)) {
                return false;
            }
            if (locks.waited()) {
                // The window and its gadgets may have changed meanwhile.
                return hit_string_gadget(b, window, x, y);
            }
            const Rect text = string_text_box(b, window, gadget);
            string_cursor_to(b, gadget, window, x - w.left - text.x0);
            if (!activate_string(gadget, window)) {
                return false;
            }
            if ((b.r16(gadget + ndk::gg_Activation) & ndk::GACT_IMMEDIATE) != 0) {
                post_intuimessage(window, ndk::IDCMP_GADGETDOWN, 0, gadget);
            }
            return true;
        }
        gadget = next;
    }
    return false;
}

namespace {

// A LONGINT string gadget's text becomes the number of its leading digits,
// written back as that number's canonical decimal, which can be shorter
// than the text that was typed.
void normalize_long_int(Bus& b, u32 gadget) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    if (!b.ok() || si == 0) {
        return;
    }
    const u32 buffer = b.r32(si + ndk::si_Buffer);
    const u32 count = b.r16(si + ndk::si_NumChars);
    if (!b.ok() || buffer == 0) {
        return;
    }
    u32 at = 0;
    bool negative = false;
    if (count != 0 && b.r8(buffer) == '-') {
        negative = true;
        at = 1;
    }
    i64 number = 0;
    for (; at < count; ++at) {
        const u8 c = static_cast<u8>(b.r8(buffer + at));
        if (c < '0' || c > '9') {
            break;
        }
        if (number <= 2147483647LL) {
            number = number * 10 + (c - '0');
        }
    }
    i64 signed_number = negative ? -number : number;
    signed_number = signed_number > 2147483647LL ? 2147483647LL
                    : signed_number < -2147483648LL ? -2147483647LL - 1
                                                    : signed_number;
    const i32 value = static_cast<i32>(signed_number);
    char text[12];
    u32 length = 0;
    u64 magnitude =
        value < 0 ? static_cast<u64>(-static_cast<i64>(value)) : static_cast<u64>(value);
    do {
        text[length++] = static_cast<char>('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude != 0);
    if (value < 0) {
        text[length++] = '-';
    }
    const u32 max = b.r16(si + ndk::si_MaxChars);
    const u32 room = max > 0 ? max - 1 : 0;
    const u32 written = length < room ? length : room;
    for (u32 i = 0; i < written; ++i) {
        b.w8(buffer + i, static_cast<u8>(text[length - 1 - i]));
    }
    b.w8(buffer + written, 0);
    b.w16(si + ndk::si_NumChars, written);
    const u32 pos = b.r16(si + ndk::si_BufferPos);
    b.w16(si + ndk::si_BufferPos, pos < written ? pos : written);
    b.w16(si + ndk::si_DispPos, 0);
    b.w32(si + ndk::si_LongInt, static_cast<u32>(value));
}

// What a byte typed into a string gadget asks for.
enum class StringKey : u8 { Edited, Pending, Enter, Tab, Escape };

// Edits a string gadget's text with a typed byte: characters go in at the
// cursor, Backspace and Del take one out, and the CSI sequences of the
// cursor keys move it. csi keeps how far such a sequence has come. Return,
// Tab and Esc leave the text as it is for the caller to end the editing;
// Pending is a byte of a sequence that does nothing yet.
StringKey edit_string(Bus& b, u32 gadget, u8& csi, u8 byte) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    const u32 buffer = si != 0 ? b.r32(si + ndk::si_Buffer) : 0;
    const u32 max = b.r16(si + ndk::si_MaxChars);
    const bool long_int = (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0;
    u32 count = b.r16(si + ndk::si_NumChars);
    u32 pos = b.r16(si + ndk::si_BufferPos);
    if (!b.ok() || buffer == 0) {
        return StringKey::Pending;
    }
    pos = pos > count ? count : pos;
    if (csi == 1) {
        csi = 0;
        if (byte == 'C' && pos < count) {
            ++pos;
        } else if (byte == 'D' && pos > 0) {
            --pos;
        } else if (byte < 0x40 || byte > 0x7E) {
            csi = 2;  // a longer sequence, passed over to its end
        }
    } else if (csi == 2) {
        if (byte >= 0x40 && byte <= 0x7E) {
            csi = 0;
        }
        return StringKey::Pending;
    } else if (byte == 0x9B) {
        csi = 1;
        return StringKey::Pending;
    } else if (byte == '\n' || byte == '\r') {
        return StringKey::Enter;
    } else if (byte == '\t') {
        return StringKey::Tab;
    } else if (byte == 0x1B) {
        return StringKey::Escape;
    } else if (byte == 0x08 || byte == 0x7F) {
        const u32 at = byte == 0x08 ? (pos > 0 ? pos - 1 : count) : pos;
        if (at < count) {
            for (u32 i = at; i + 1 < count; ++i) {
                b.w8(buffer + i, b.r8(buffer + i + 1));
            }
            --count;
            pos = at;
        }
    } else if (byte >= 0x20 && (byte < 0x7F || byte >= 0xA0) && count + 1 < max &&
               (!long_int || byte == '-' || (byte >= '0' && byte <= '9'))) {
        for (u32 i = count; i > pos; --i) {
            b.w8(buffer + i, b.r8(buffer + i - 1));
        }
        b.w8(buffer + pos, byte);
        ++count;
        ++pos;
    }
    b.w8(buffer + count, 0);
    b.w16(si + ndk::si_NumChars, count);
    b.w16(si + ndk::si_BufferPos, pos);
    return StringKey::Edited;
}

}

// Ends the editing; Return or Tab on a GACT_RELVERIFY gadget reports
// GADGETUP with the key that ended it.
void Intuition::end_string(bool verify, u16 code) {
    const ActiveString s = string_;
    string_ = ActiveString{};
    if (s.gadget == 0 || !window_open(s.window)) {
        return;
    }
    Bus b(*machine_);
    if ((b.r16(s.gadget + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0) {
        normalize_long_int(b, s.gadget);
    }
    const WindowRecord* rec = find_window_record(s.window);
    if (rec != nullptr) {
        draw_string_gadget(b, s.window, rec->rp, s.gadget);
    }
    if (verify && (b.r16(s.gadget + ndk::gg_Activation) & ndk::GACT_RELVERIFY) != 0) {
        post_intuimessage(s.window, ndk::IDCMP_GADGETUP, code, s.gadget);
    }
}

// Edits the string with a key: characters go in at the cursor, Backspace
// and Del take one out, the cursor keys move it, Return and Tab end the
// editing with GADGETUP, and Esc ends it without.
void Intuition::string_key_now(u8 byte) {
    if (string_.gadget == 0) {
        return;
    }
    if (!window_open(string_.window)) {
        string_ = ActiveString{};
        return;
    }
    const u32 window = string_.window;
    const u32 gadget = string_.gadget;
    LockSet locks(*exec_);
    if (!take_window(locks, window) || string_.window != window || string_.gadget != gadget) {
        return;
    }
    Bus b(*machine_);
    switch (edit_string(b, gadget, string_.csi, byte)) {
    case StringKey::Pending:
        return;
    case StringKey::Enter:
        end_string(true, 0x0D);
        return;
    case StringKey::Tab:
        end_string(true, 0x09);
        return;
    case StringKey::Escape:
        end_string(false, 0);
        return;
    case StringKey::Edited:
        break;
    }
    const WindowRecord* rec = find_window_record(string_.window);
    if (rec != nullptr && b.ok()) {
        draw_string_gadget(b, string_.window, rec->rp, gadget);
    }
}

// --- strgclass input -----------------------------------------------------

namespace {

// The raw keys a strgclass gadget looks at before the keymap does, and the
// qualifiers it reads.
constexpr u32 kRawTab = 0x42;
constexpr u32 kRawHelp = 0x5F;
constexpr u32 kRawQ = 0x10;
constexpr u32 kRawX = 0x32;
constexpr u32 kQualShift = 0x0003;
constexpr u32 kQualAmiga = 0x00C0;

// The text the undo buffer keeps goes back in the buffer, the cursor
// where it was when the editing began.
void restore_undo(Bus& b, u32 si) {
    const u32 buffer = b.r32(si + ndk::si_Buffer);
    const u32 undo = b.r32(si + ndk::si_UndoBuffer);
    const u32 max = b.r16(si + ndk::si_MaxChars);
    if (!b.ok() || buffer == 0 || undo == 0 || max == 0) {
        return;
    }
    u32 count = 0;
    while (count + 1 < max) {
        const u8 c = static_cast<u8>(b.r8(undo + count));
        if (c == 0 || !b.ok()) {
            break;
        }
        b.w8(buffer + count, c);
        ++count;
    }
    b.w8(buffer + count, 0);
    const u32 pos = b.r16(si + ndk::si_UndoPos);
    b.w16(si + ndk::si_NumChars, count);
    b.w16(si + ndk::si_BufferPos, pos < count ? pos : count);
}

}

// The box of a strgclass gadget in the window its GadgetInfo names; without
// one, its own size from its corner.
Rect Intuition::strg_box(Bus& b, u32 object, u32 info) {
    const WindowView w = load_window(b, info != 0 ? b.r32(info + ndk::gi_Window) : 0);
    if (w.ok) {
        return resolve_gadget_box(b, w, object);
    }
    const i32 width = static_cast<i16>(b.r16(object + ndk::gg_Width));
    const i32 height = static_cast<i16>(b.r16(object + ndk::gg_Height));
    return Rect{0, 0, width - 1, height - 1};
}

// The cursor goes to the character under x, counted from the left of the
// string gadget's text: as many whole characters as lie to its left.
void Intuition::string_cursor_to(Bus& b, u32 gadget, u32 window, i32 x) {
    const u32 si = b.r32(gadget + ndk::gg_SpecialInfo);
    const u32 count = b.r16(si + ndk::si_NumChars);
    const u32 disp = b.r16(si + ndk::si_DispPos);
    const u32 buffer = b.r32(si + ndk::si_Buffer);
    u8 chars[256];
    u32 length = 0;
    for (u32 i = disp; i < count && length < sizeof chars && buffer != 0; ++i) {
        chars[length++] = static_cast<u8>(b.r8(buffer + i));
    }
    const u32 at = x <= 0 ? disp
                          : disp + graphics_->text_fit(string_font(b, window, gadget), chars,
                                                       length, x);
    b.w16(si + ndk::si_BufferPos, at < count ? at : count);
}

// The text in the gadget's box, in its pens: the active ones while it is
// edited, the others else, and pen 1 on pen 0 where none were given.
void Intuition::strg_render(Bus& b, u32 object, u32 data, u32 info, u32 rp) {
    const u32 window = info != 0 ? b.r32(info + ndk::gi_Window) : 0;
    if (rp == 0 || !b.ok() || !window_open(window)) {
        return;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::RefreshGadgets, window});
        return;
    }
    if (!window_open(window)) {
        return;
    }
    const u32 state = b.r32(data + strg_State);
    const bool editing = (state & kStrgEditing) != 0;
    const u32 pens = editing && (state & kStrgActivePens) != 0 ? ndk::sex_ActivePens
                     : (state & kStrgPens) != 0                ? ndk::sex_Pens
                                                               : 0;
    const u32 extend = data + strg_Extend;
    const u8 text = pens != 0 ? static_cast<u8>(b.r8(extend + pens)) : 1;
    const u8 back = pens != 0 ? static_cast<u8>(b.r8(extend + pens + 1)) : 0;
    draw_string_text(b, rp, object,
                     StringLook{strg_box(b, object, info), string_font(b, window, object), text,
                                back, true, editing});
}

// GM_GOACTIVE: the text is kept for Esc to put back, and the cursor goes
// under the pointer, or to the end when ActivateGadget, with no input
// event, made the gadget active.
u32 Intuition::strg_go_active(Bus& b, u32 object, u32 data, u32 msg) {
    const u32 info = b.r32(msg + 4);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 window = info != 0 ? b.r32(info + ndk::gi_Window) : 0;
    const u32 si = data + strg_Info;
    if (!b.ok() || (b.r16(object + ndk::gg_Flags) & ndk::GFLG_DISABLED) != 0 ||
        !window_open(window)) {
        return ndk::GMR_NOREUSE;
    }
    strg_count_text(b, si);
    const u32 buffer = b.r32(si + ndk::si_Buffer);
    const u32 undo = b.r32(si + ndk::si_UndoBuffer);
    const u32 count = b.r16(si + ndk::si_NumChars);
    if (buffer != 0 && undo != 0) {
        for (u32 i = 0; i <= count; ++i) {
            b.w8(undo + i, i < count ? b.r8(buffer + i) : 0);
        }
    }
    b.w16(si + ndk::si_UndoPos, b.r16(si + ndk::si_BufferPos));
    if (event == 0) {
        b.w16(si + ndk::si_BufferPos, count);
    } else {
        i32 x = 0;
        i32 y = 0;
        input_point(b, msg, x, y);
        string_cursor_to(b, object, window, x);
    }
    b.w32(data + strg_State, (b.r32(data + strg_State) | kStrgEditing) & ~kStrgKept);
    render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
    return b.ok() ? ndk::GMR_MEACTIVE : ndk::GMR_NOREUSE;
}

// GM_HANDLEINPUT: keys edit the text through the keymap as a string gadget
// of the old kind does. Return ends the editing and Tab too, on to the
// next or, with Shift, the previous gadget of the window's tab cycle when
// this one is in it; Help ends it when STRINGA_ExitHelp asked for that.
// Each gives the key in the termination code. Esc puts the text back and
// ends it, a click in the box moves the cursor, and one outside ends it
// for the click to go on.
u32 Intuition::strg_handle_input(Bus& b, u32 object, u32 data, u32 msg) {
    const u32 info = b.r32(msg + 4);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 termination = b.r32(msg + gpi_Termination);
    const u32 window = info != 0 ? b.r32(info + ndk::gi_Window) : 0;
    const u32 si = data + strg_Info;
    if (!b.ok() || event == 0 || !window_open(window)) {
        return ndk::GMR_NOREUSE;
    }
    const u32 kind = b.r8(event + ie_Class);
    const u32 code = b.r16(event + ie_Code);
    const u32 qualifier = b.r16(event + ie_Qualifier);
    const auto kept = [&](u32 key, u32 more) {
        if (termination != 0) {
            b.w32(termination, key);
        }
        b.w32(data + strg_State, b.r32(data + strg_State) | kStrgKept);
        return more | ndk::GMR_NOREUSE | ndk::GMR_VERIFY;
    };
    const auto tab = [&] {
        const bool cycles = (b.r16(object + ndk::gg_Flags) & ndk::GFLG_TABCYCLE) != 0;
        const u32 next = (qualifier & kQualShift) != 0 ? ndk::GMR_PREVACTIVE : ndk::GMR_NEXTACTIVE;
        return kept(0x09, cycles ? next : 0);
    };
    if (kind == IECLASS_RAWMOUSE) {
        if (code == IECODE_LBUTTON) {
            i32 x = 0;
            i32 y = 0;
            input_point(b, msg, x, y);
            const Rect box = strg_box(b, object, info);
            if (x < 0 || y < 0 || x > box.x1 - box.x0 || y > box.y1 - box.y0) {
                return ndk::GMR_REUSE;
            }
            string_cursor_to(b, object, window, x);
            render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
        } else if (code == IECODE_RBUTTON) {
            return ndk::GMR_REUSE;
        }
        return ndk::GMR_MEACTIVE;
    }
    if (kind != IECLASS_RAWKEY || (code & IECODE_UP_PREFIX) != 0) {
        return ndk::GMR_MEACTIVE;
    }
    if (code == kRawHelp &&
        (b.r32(data + strg_Extend + ndk::sex_InitialModes) & ndk::SGM_EXITHELP) != 0) {
        return kept(kRawHelp, 0);
    }
    if (code == kRawTab) {
        return tab();
    }
    if ((qualifier & kQualAmiga) != 0) {
        // Right Amiga with X clears the text, with Q puts back what it was.
        if ((qualifier & IEQUALIFIER_RCOMMAND) != 0 && (code == kRawX || code == kRawQ)) {
            if (code == kRawX) {
                const u32 buffer = b.r32(si + ndk::si_Buffer);
                if (buffer != 0) {
                    b.w8(buffer, 0);
                }
                b.w16(si + ndk::si_NumChars, 0);
                b.w16(si + ndk::si_BufferPos, 0);
                b.w16(si + ndk::si_DispPos, 0);
            } else {
                restore_undo(b, si);
            }
            render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
        }
        return ndk::GMR_MEACTIVE;
    }
    u8 typed[8];
    const u32 count =
        keymaps_ != nullptr ? keymaps_->map_vanilla(static_cast<u16>(code),
                                                    static_cast<u16>(qualifier), typed,
                                                    sizeof typed)
                            : 0;
    u8 csi = 0;
    bool edited = false;
    for (u32 i = 0; i < count; ++i) {
        switch (edit_string(b, object, csi, typed[i])) {
        case StringKey::Enter:
            return kept(0x0D, 0);
        case StringKey::Tab:
            return tab();
        case StringKey::Escape:
            restore_undo(b, si);
            return ndk::GMR_NOREUSE;
        case StringKey::Edited:
            edited = true;
            break;
        case StringKey::Pending:
            break;
        }
    }
    if (edited) {
        render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
    }
    return ndk::GMR_MEACTIVE;
}

// GM_GOINACTIVE: an integer gadget's text becomes its number, the cursor
// goes, and when a key that keeps the text ended the editing, the targets
// hear GA_ID and the text or the number.
void Intuition::strg_go_inactive(Bus& b, u32 object, u32 data, u32 info) {
    const u32 state = b.r32(data + strg_State);
    b.w32(data + strg_State, state & ~(kStrgEditing | kStrgKept));
    const bool long_int = (b.r16(object + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0;
    if (long_int) {
        normalize_long_int(b, object);
    }
    render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
    if ((state & kStrgKept) != 0 && b.ok()) {
        const u32 si = data + strg_Info;
        const u32 pairs[] = {
            ndk::GA_ID, b.r16(object + ndk::gg_GadgetID),
            long_int ? ndk::STRINGA_LongVal : ndk::STRINGA_TextVal,
            long_int ? b.r32(si + ndk::si_LongInt) : b.r32(si + ndk::si_Buffer)};
        boopsi_.notify_attrs(object, pairs, 2, info, 0);
    }
}

// Posts a prop gadget's message. Its code is what gadtools makes of the
// pot for a scroller of its own, 0 for any other; a prop gadget gadtools
// keeps to itself, as a list view's scroller, posts nothing.
void Intuition::post_prop_message(Bus& b, u32 window, u32 idcmp_class, u32 gadget) {
    u16 code = 0;
    if (gadget_prop_code_ != nullptr &&
        (b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GADTOOLS) != 0 &&
        !gadget_prop_code_(gadget_renderer_ctx_, window, gadget, code)) {
        return;
    }
    post_intuimessage(window, idcmp_class, code, gadget);
}

bool Intuition::blocked(u32 window) const {
    return std::any_of(blocks_.begin(), blocks_.end(),
                       [&](const Block& block) { return block.window == window; });
}

// --- requesters -------------------------------------------------------------

namespace {

constexpr u32 rq_OlderRequest = 0;
constexpr u32 rq_LeftEdge = 4;
constexpr u32 rq_TopEdge = 6;
constexpr u32 rq_Width = 8;
constexpr u32 rq_Height = 10;
constexpr u32 rq_RelLeft = 12;
constexpr u32 rq_RelTop = 14;
constexpr u32 rq_ReqGadget = 16;
constexpr u32 rq_ReqBorder = 20;
constexpr u32 rq_ReqText = 24;
constexpr u32 rq_Flags = 28;
constexpr u32 rq_BackFill = 30;
constexpr u32 rq_ReqLayer = 32;
constexpr u32 rq_ImageBMap = 68;
constexpr u32 rq_RWindow = 72;
constexpr u32 rq_ReqImage = 76;
constexpr u32 kReqPointRel = 0x0001;
constexpr u32 kReqPredrawn = 0x0002;
constexpr u32 kReqUseImage = 0x0020;
constexpr u32 kReqNoBackFill = 0x0040;
constexpr u32 kReqActive = 0x2000;
constexpr u32 wd_FirstRequest = 36;
constexpr u32 wd_ReqCount = 44;
constexpr u32 kIdcmpReqSet = 0x00000080;
constexpr u32 kIdcmpReqClear = 0x00001000;

}

// Request: the requester's box is placed in the window, at its own place
// or, with POINTREL, at the pointer moved by RelLeft and RelTop, and kept
// inside the window. What it covers is kept, to come back when it ends.
// It draws its backfill, border, texts and image, or its own BitMap when
// PREDRAWN, then its gadgets, joins the window's list of requesters and
// tells the window with REQSET.
bool Intuition::begin_request(u32 requester, u32 window) {
    LockSet locks(*exec_);
    if (requester == 0 || !window_open(window) || !take_window(locks, window)) {
        return false;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || !window_open(window) || blocks_.size() >= kMaxBlocks) {
        return false;
    }
    Bus b(*machine_);
    const WindowView w = load_window(b, window);
    const i32 width = static_cast<i16>(b.r16(requester + rq_Width));
    const i32 height = static_cast<i16>(b.r16(requester + rq_Height));
    const u32 flags = b.r16(requester + rq_Flags);
    i32 left = static_cast<i16>(b.r16(requester + rq_LeftEdge));
    i32 top = static_cast<i16>(b.r16(requester + rq_TopEdge));
    if ((flags & kReqPointRel) != 0) {
        left = static_cast<i16>(b.r16(window + ndk::wd_MouseX)) +
               static_cast<i16>(b.r16(requester + rq_RelLeft));
        top = static_cast<i16>(b.r16(window + ndk::wd_MouseY)) +
              static_cast<i16>(b.r16(requester + rq_RelTop));
    }
    if (!b.ok() || !w.ok) {
        return false;
    }
    // A requester without a size shows nothing but still blocks.
    Block block{window, requester};
    if (width > 0 && height > 0) {
        left = std::max(0, std::min(left, w.width - width));
        top = std::max(0, std::min(top, w.height - height));
        block.box = Rect{left, top, left + std::min(width, w.width) - 1,
                         top + std::min(height, w.height) - 1};
    }
    const bool shown = block.box.x1 >= block.box.x0 && block.box.y1 >= block.box.y0;

    // What the box covers, in a BitMap of the window's depth.
    const u32 depth = rec->bitmap != 0 ? b.r8(rec->bitmap + ndk::bm_Depth) : 0;
    const i32 box_w = block.box.x1 - block.box.x0 + 1;
    const i32 box_h = block.box.y1 - block.box.y0 + 1;
    const u32 bpr = static_cast<u32>((box_w + 15) / 16 * 2);
    const u32 bytes = ndk::BitMap_SIZEOF + bpr * static_cast<u32>(box_h) * depth;
    // A deep window keeps it in a deep bitmap of its format, which
    // saved_bytes 0 marks.
    if (const DeepBitmap* deep = graphics_->deep(rec->bitmap); shown && deep != nullptr) {
        const PixFmt fmt = deep->fmt;
        block.saved = graphics_->alloc_deep_bitmap(static_cast<u32>(box_w),
                                                   static_cast<u32>(box_h), fmt);
        // A patch on AllocBitMap may hand out a bitmap that is not deep,
        // which cannot keep what a deep window shows.
        if (block.saved != 0 && graphics_->deep(block.saved) == nullptr) {
            graphics_->free_deep_bitmap(block.saved);
            block.saved = 0;
        }
        rec = find_window_record(window);
        deep = rec == nullptr ? nullptr : graphics_->deep(rec->bitmap);
        if (block.saved != 0 && deep != nullptr) {
            graphics_->deep(block.saved)->palette = deep->palette;
            graphics_->blt_bitmap(rec->bitmap, block.box.x0, block.box.y0, block.saved, 0, 0,
                                  box_w, box_h, 0xC0, 0xFF);
        }
    } else if (shown && depth != 0 && depth <= 8) {
        block.saved = exec_->alloc_mem(bytes, ndk::MEMF_CHIP | kDisplayMemory);
    }
    // A patch on AllocMem may have closed the window.
    rec = find_window_record(window);
    if (rec == nullptr) {
        free_saved(block);
        return false;
    }
    if (block.saved != 0 && graphics_->deep(block.saved) == nullptr) {
        block.saved_bytes = bytes;
        init_planar_bitmap(b, block.saved, bpr, static_cast<u32>(box_h), depth,
                           block.saved + ndk::BitMap_SIZEOF);
        graphics_->blt_bitmap(rec->bitmap, block.box.x0, block.box.y0, block.saved, 0, 0, box_w,
                              box_h, 0xC0, 0xFF);
    }

    if (find_window_record(window) == nullptr) {
        free_saved(block);
        return false;
    }
    b.w32(requester + rq_OlderRequest, b.r32(window + wd_FirstRequest));
    b.w32(window + wd_FirstRequest, requester);
    b.w16(window + wd_ReqCount, b.r16(window + wd_ReqCount) + 1);
    b.w32(requester + rq_RWindow, window);
    b.w32(requester + rq_ReqLayer, 0);
    b.w16(requester + rq_Flags, flags | kReqActive);
    if (!b.ok()) {
        free_saved(block);
        return false;
    }
    blocks_.push_back(block);
    if (shown) {
        draw_requester(b, blocks_.back());
    }
    post_intuimessage(window, kIdcmpReqSet, 0);
    return true;
}

void Intuition::draw_requester(Bus& b, Block block) {
    const WindowRecord* rec = find_window_record(block.window);
    if (rec == nullptr || rec->rp == 0) {
        return;
    }
    const u32 rp = rec->rp;
    const u32 rq = block.requester;
    const u32 flags = b.r16(rq + rq_Flags);
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    const Rect& box = block.box;
    const u32 image_bmap = b.r32(rq + rq_ImageBMap);
    if ((flags & kReqPredrawn) != 0 && image_bmap != 0) {
        graphics_->blt_bitmap_rastport(image_bmap, 0, 0, rp, box.x0, box.y0,
                                       box.x1 - box.x0 + 1, box.y1 - box.y0 + 1, 0xC0);
    } else {
        if ((flags & kReqNoBackFill) == 0) {
            graphics_->set_pens(rp, b.r8(rq + rq_BackFill), 0, ndk::JAM1);
            graphics_->rect_fill(rp, box.x0, box.y0, box.x1, box.y1);
        }
        IntuitionNatives::border_chain(*this, b, rp, b.r32(rq + rq_ReqBorder), box.x0, box.y0);
        IntuitionNatives::itext_chain(*this, b, rp, b.r32(rq + rq_ReqText), box.x0, box.y0);
        const u32 image = b.r32(rq + rq_ReqImage);
        if ((flags & kReqUseImage) != 0 && image != 0) {
            draw_image(rp, image, box.x0, box.y0);
        }
    }
    u32 gadget = b.r32(rq + rq_ReqGadget);
    for (u32 step = 0; step < kMaxGadgets && gadget != 0 && b.ok(); ++step) {
        draw_requester_gadget(b, block, gadget);
        gadget = b.r32(gadget + ndk::gg_NextGadget);
    }
    graphics_->set_pens(rp, fg, bg, mode);
}

// A requester gadget's box in the window: its place counts from the
// requester's corner, and its relative edges from the requester's size.
Rect Intuition::requester_gadget_box(Bus& b, Block block, u32 gadget) {
    WindowView frame{};
    frame.width = block.box.x1 - block.box.x0 + 1;
    frame.height = block.box.y1 - block.box.y0 + 1;
    const Rect box = resolve_gadget_box(b, frame, gadget);
    if (box.x1 < box.x0 || box.y1 < box.y0) {
        return box;
    }
    return Rect{box.x0 + block.box.x0, box.y0 + block.box.y0, box.x1 + block.box.x0,
                box.y1 + block.box.y0};
}

// A boolean requester gadget: its image or border, the select one while
// selected with GFLG_GADGHIMAGE, its text, and its box complemented while
// selected with GFLG_GADGHCOMP. Gadgets of other kinds are not drawn.
void Intuition::draw_requester_gadget(Bus& b, Block block, u32 gadget) {
    const WindowRecord* rec = find_window_record(block.window);
    const u32 type = b.r16(gadget + ndk::gg_GadgetType);
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    const Rect box = requester_gadget_box(b, block, gadget);
    if (rec == nullptr || !b.ok() || (type & ndk::GTYP_GTYPEMASK) != ndk::GTYP_BOOLGADGET ||
        box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    const u32 rp = rec->rp;
    const bool selected = (flags & ndk::GFLG_SELECTED) != 0;
    const u32 highlight = flags & ndk::GFLG_GADGHIGHBITS;
    const u32 select = b.r32(gadget + ndk::gg_SelectRender);
    const u32 render =
        selected && highlight == ndk::GFLG_GADGHIMAGE && select != 0
            ? select
            : b.r32(gadget + ndk::gg_GadgetRender);
    if (render != 0) {
        if ((flags & ndk::GFLG_GADGIMAGE) != 0) {
            draw_image(rp, render, box.x0, box.y0);
        } else {
            IntuitionNatives::border_chain(*this, b, rp, render, box.x0, box.y0);
        }
    }
    IntuitionNatives::itext_chain(*this, b, rp, b.r32(gadget + ndk::gg_GadgetText), box.x0,
                                  box.y0);
    if (selected && highlight == ndk::GFLG_GADGHCOMP) {
        complement_box(b, rp, box);
    }
}

// The newest requester of the window, which takes its clicks.
Intuition::Block Intuition::top_request(u32 window) const {
    for (auto it = blocks_.rbegin(); it != blocks_.rend(); ++it) {
        if (it->window == window) {
            return *it;
        }
    }
    return {};
}

// A press in a blocked window: a boolean gadget of its newest requester
// is held, drawn selected and, with GACT_IMMEDIATE, reported.
bool Intuition::hit_requester_gadget(Bus& b, u32 window, i32 x, i32 y) {
    LockSet locks(*exec_);
    if (!take_window(locks, window) || !window_open(window)) {
        return false;
    }
    const Block block = top_request(window);
    const WindowView w = load_window(b, window);
    if (block.window == 0 || !w.ok) {
        return false;
    }
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    u32 gadget = b.r32(block.requester + rq_ReqGadget);
    for (u32 step = 0; step < kMaxGadgets && gadget != 0; ++step) {
        const u32 gflags = b.r16(gadget + ndk::gg_Flags);
        const u32 activation = b.r16(gadget + ndk::gg_Activation);
        const u32 type = b.r16(gadget + ndk::gg_GadgetType);
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return false;
        }
        if ((type & ndk::GTYP_GTYPEMASK) != ndk::GTYP_BOOLGADGET ||
            (gflags & ndk::GFLG_DISABLED) != 0 ||
            !in_rect(requester_gadget_box(b, block, gadget), wx, wy)) {
            gadget = next;
            continue;
        }
        b.w16(gadget + ndk::gg_Flags, gflags | ndk::GFLG_SELECTED);
        draw_requester_gadget(b, block, gadget);
        pressed_gadget_window_ = window;
        pressed_gadget_ = GadgetKind::Requester;
        pressed_bool_gadget_ = gadget;
        if ((activation & ndk::GACT_IMMEDIATE) != 0) {
            post_intuimessage(window, ndk::IDCMP_GADGETDOWN, 0, gadget);
        }
        return true;
    }
    return false;
}

// The held requester gadget let go: drawn unselected; let go over it, it
// reports GADGETUP with GACT_RELVERIFY and ends the requester with
// GACT_ENDGADGET.
void Intuition::release_requester_gadget(Bus& b, u32 window, i32 x, i32 y) {
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        return;
    }
    const u32 gadget = pressed_bool_gadget_;
    pressed_bool_gadget_ = 0;
    const Block block = top_request(window);
    const WindowView w = load_window(b, window);
    if (gadget == 0 || block.window == 0 || !w.ok) {
        return;
    }
    const u32 activation = b.r16(gadget + ndk::gg_Activation);
    const bool inside = window_at(x, y) == window &&
                        in_rect(requester_gadget_box(b, block, gadget), x - w.left, y - w.top);
    const u32 requester = block.requester;
    b.w16(gadget + ndk::gg_Flags, b.r16(gadget + ndk::gg_Flags) & ~ndk::GFLG_SELECTED);
    if (!b.ok()) {
        return;
    }
    const WindowRecord* rec = find_window_record(window);
    if (rec != nullptr) {
        // A complemented box is put back by drawing the gadget over what the
        // requester showed there.
        const u32 fg = b.r8(rec->rp + ndk::rp_FgPen);
        const u32 bg = b.r8(rec->rp + ndk::rp_BgPen);
        const u32 mode = b.r8(rec->rp + ndk::rp_DrawMode);
        if ((b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_GADGHIGHBITS) == ndk::GFLG_GADGHCOMP) {
            complement_box(b, rec->rp, requester_gadget_box(b, block, gadget));
        } else {
            draw_requester_gadget(b, block, gadget);
        }
        graphics_->set_pens(rec->rp, fg, bg, mode);
    }
    if (!inside) {
        return;
    }
    if ((activation & ndk::GACT_RELVERIFY) != 0) {
        post_intuimessage(window, ndk::IDCMP_GADGETUP, 0, gadget);
    }
    if ((activation & ndk::GACT_ENDGADGET) != 0) {
        end_request(requester, window);
    }
}

// EndRequest: what the requester covered comes back, it leaves the
// window's list and the window hears REQCLEAR.
void Intuition::end_request(u32 requester, u32 window) {
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::EndRequest, window, 0, 0, 0, 0, requester});
        return;
    }
    const auto found = std::find_if(blocks_.begin(), blocks_.end(), [&](const Block& block) {
        return block.requester == requester && block.window == window;
    });
    if (found == blocks_.end()) {
        return;
    }
    const Block block = *found;
    blocks_.erase(found);
    if (pressed_gadget_ == GadgetKind::Requester && pressed_gadget_window_ == window) {
        pressed_gadget_ = GadgetKind::None;
        pressed_gadget_window_ = 0;
        pressed_bool_gadget_ = 0;
    }
    Bus b(*machine_);
    const WindowRecord* rec = find_window_record(window);
    if (block.saved != 0) {
        if (rec != nullptr && rec->rp != 0) {
            graphics_->blt_bitmap_rastport(block.saved, 0, 0, rec->rp, block.box.x0, block.box.y0,
                                           block.box.x1 - block.box.x0 + 1,
                                           block.box.y1 - block.box.y0 + 1, 0xC0);
        }
        free_saved(block);
    }
    // Out of the chain that runs from wd_FirstRequest through OlderRequest.
    u32 link = window + wd_FirstRequest;
    for (u32 step = 0; step < kMaxBlocks + 1; ++step) {
        const u32 current = step == 0 ? b.r32(link) : b.r32(link + rq_OlderRequest);
        if (current == 0 || !b.ok()) {
            break;
        }
        if (current == requester) {
            b.w32(step == 0 ? link : link + rq_OlderRequest,
                  b.r32(requester + rq_OlderRequest));
            break;
        }
        link = current;
    }
    const u32 count = b.r16(window + wd_ReqCount);
    b.w16(window + wd_ReqCount, count != 0 ? count - 1 : 0);
    b.w16(requester + rq_Flags, b.r16(requester + rq_Flags) & ~kReqActive);
    post_intuimessage(window, kIdcmpReqClear, 0);
}

void Intuition::free_saved(const Block& block) {
    if (block.saved == 0) {
        return;
    }
    if (block.saved_bytes == 0) {
        graphics_->free_deep_bitmap(block.saved);
    } else {
        exec_->free_mem(block.saved, block.saved_bytes);
    }
}

// A window that closes takes its requesters with it, unreplied.
void Intuition::drop_requests(u32 window) {
    // Each leaves the list before its bitmap is freed, which a patch may run.
    for (Block block = top_request(window); block.window != 0; block = top_request(window)) {
        std::erase_if(blocks_, [&](const Block& other) {
            return other.window == window && other.requester == block.requester;
        });
        free_saved(block);
    }
    if (pressed_gadget_ == GadgetKind::Requester && pressed_gadget_window_ == window) {
        pressed_gadget_ = GadgetKind::None;
        pressed_gadget_window_ = 0;
        pressed_bool_gadget_ = 0;
    }
}

// Ends the active gadget without the user: GM_GOINACTIVE with the abort
// flag while its window is open and no method to it runs, else it is only
// let go.
void Intuition::abort_custom_gadget() {
    const ActiveCustom c = custom_;
    if (c.gadget == 0) {
        return;
    }
    if (custom_calls_ == 0 && window_open(c.window)) {
        const u32 msg[] = {ndk::GM_GOINACTIVE, c.info, 1};
        send_custom(c, msg, 3);
    }
    if (custom_.gadget == c.gadget && custom_.info == c.info) {
        drop_custom_gadget();
    }
}

// A strgclass gadget let go without GM_GOINACTIVE is no longer edited, so
// that it draws no cursor when it is shown again.
void Intuition::forget_strg_editing(u32 gadget) {
    if (gadget == 0 || strg_class_ == 0 || machine_ == nullptr || !boopsi_.is_object(gadget)) {
        return;
    }
    Bus b(*machine_);
    u32 cl = boopsi_.class_of(gadget);
    for (u32 step = 0; step < 16 && cl != 0 && b.ok(); ++step) {
        if (cl == strg_class_) {
            const u32 data = gadget + b.r16(cl + ndk::cl_InstOffset);
            const u32 state = b.r32(data + strg_State);
            if (b.ok()) {
                b.w32(data + strg_State, state & ~(kStrgEditing | kStrgKept));
            }
            return;
        }
        cl = b.r32(cl + ndk::cl_Super);
    }
}

void Intuition::drop_custom_gadget() {
    forget_strg_editing(custom_.gadget);
    if (custom_calls_ != 0) {
        if (custom_.gadget != 0) {
            custom_stale_.push_back(custom_);
        }
        custom_ = ActiveCustom{};
        return;
    }
    if (custom_.info != 0) {
        free_gadget_info(custom_.info);
    }
    if (custom_.event != 0 && exec_ != nullptr) {
        exec_->free_mem(custom_.event, kEventBytes + 4);
    }
    custom_ = ActiveCustom{};
}

u32 Intuition::send_custom(const ActiveCustom& c, const u32* msg, u32 count) {
    ++custom_calls_;
    const u32 result = boopsi_.send(boopsi_.custom_dispatcher(c.gadget), c.gadget, msg, count);
    --custom_calls_;
    if (custom_calls_ == 0 && !custom_stale_.empty()) {
        std::vector<ActiveCustom> done;
        done.swap(custom_stale_);
        for (const ActiveCustom& stale : done) {
            free_gadget_info(stale.info);
            if (stale.event != 0 && exec_ != nullptr) {
                exec_->free_mem(stale.event, kEventBytes + 4);
            }
        }
    }
    return result;
}

// A boolean gadget as it stands: gadtools draws its own; any other shows
// its image, the select image while selected with GFLG_GADGHIMAGE, and
// its box complemented while selected with GFLG_GADGHCOMP.
void Intuition::draw_bool_gadget(Bus& b, u32 window, u32 rp, u32 gadget) {
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    if (!b.ok() || rp == 0 || gadtools_draws(b, window, rp, gadget)) {
        return;
    }
    const WindowView w = load_window(b, window);
    const Rect box = resolve_gadget_box(b, w, gadget);
    if (!w.ok || box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    const RastPortKeeper keeper(b, *graphics_, rp);
    const bool selected = (flags & ndk::GFLG_SELECTED) != 0;
    const u32 highlight = flags & ndk::GFLG_GADGHIGHBITS;
    const u32 select = b.r32(gadget + ndk::gg_SelectRender);
    const u32 render = b.r32(gadget + ndk::gg_GadgetRender);
    const bool high = selected && highlight == ndk::GFLG_GADGHIMAGE && select != 0;
    const u32 shown = high ? select : render;
    if (shown != 0) {
        if ((flags & ndk::GFLG_GADGIMAGE) != 0) {
            draw_image(rp, shown, box.x0, box.y0);
        } else {
            IntuitionNatives::border_chain(*this, b, rp, shown, box.x0, box.y0);
        }
    }
    IntuitionNatives::itext_chain(*this, b, rp, b.r32(gadget + ndk::gg_GadgetText), box.x0,
                                  box.y0);
    if (selected && highlight == ndk::GFLG_GADGHCOMP) {
        complement_gadget(b, window, rp, gadget);
    }
    if ((flags & ndk::GFLG_DISABLED) != 0) {
        ghost_box(b, window, rp, box);
    }
}

// A disabled gadget's box under a dot of the window's detail pen, the screen's
// when the window has none, on every fourth pixel of the window: at x mod 4 = 1
// in the even rows and 3 in the odd ones. The RastPort's pens, draw mode and
// area pattern stay the program's.
void Intuition::ghost_box(Bus& b, u32 window, u32 rp, const Rect& box) {
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || rp == 0) {
        return;
    }
    u32 ghost = b.r8(window + ndk::wd_DetailPen);
    if (ghost == 0xFF) {
        ghost = b.r8(rec->screen + ndk::sc_DetailPen);
    }
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    const u32 pattern = b.r32(rp + ndk::rp_AreaPtrn);
    if (!b.ok()) {
        return;
    }
    begin_batch();
    b.w32(rp + ndk::rp_AreaPtrn, 0);
    graphics_->set_pens(rp, ghost, 0, ndk::JAM1);
    for (i32 y = box.y0; y <= box.y1; ++y) {
        const i32 first = (y & 1) == 0 ? 1 : 3;
        for (i32 x = box.x0 + ((first - box.x0) & 3); x <= box.x1; x += 4) {
            graphics_->rect_fill(rp, x, y, x, y);
        }
    }
    graphics_->set_pens(rp, fg, bg, mode);
    b.w32(rp + ndk::rp_AreaPtrn, pattern);
    end_batch();
}

// A gadtools gadget gadtools draws; true when it did.
bool Intuition::gadtools_draws(Bus& b, u32 window, u32 rp, u32 gadget) {
    const u32 type = b.r16(gadget + ndk::gg_GadgetType);
    return b.ok() && (type & ndk::GTYP_GADTOOLS) != 0 && gadget_renderer_ != nullptr &&
           gadget_renderer_(gadget_renderer_ctx_, window, rp, gadget);
}

// Complements the gadget's box; the program's pens and draw mode stay as
// they were.
void Intuition::complement_gadget(Bus& b, u32 window, u32 rp, u32 gadget) {
    const WindowView w = load_window(b, window);
    const Rect box = resolve_gadget_box(b, w, gadget);
    if (!w.ok || box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    complement_box(b, rp, box);
}

// Intuition's own highlight: the box complemented in the two low planes
// alone, so pen n becomes n ^ 3. Four-colour imagery swaps 0 with 3 and 1
// with 2 as on two planes, whatever the depth, and a higher pen keeps its
// upper bits, as pens 4..7 swap among themselves. The RastPort's pens,
// draw mode, mask and area pattern stay the program's.
void Intuition::complement_box(Bus& b, u32 rp, const Rect& box) {
    if (rp == 0 || box.x1 < box.x0 || box.y1 < box.y0) {
        return;
    }
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    const u32 mask = b.r8(rp + ndk::rp_Mask);
    const u32 pattern = b.r32(rp + ndk::rp_AreaPtrn);
    if (!b.ok()) {
        return;
    }
    b.w8(rp + ndk::rp_Mask, kHighlightPlanes);
    b.w32(rp + ndk::rp_AreaPtrn, 0);
    graphics_->set_pens(rp, 0xFF, 0, ndk::COMPLEMENT);
    graphics_->rect_fill(rp, box.x0, box.y0, box.x1, box.y1);
    graphics_->set_pens(rp, fg, bg, mode);
    b.w8(rp + ndk::rp_Mask, mask);
    b.w32(rp + ndk::rp_AreaPtrn, pattern);
}

bool Intuition::hit_bool_gadget(Bus& b, u32 window, i32 x, i32 y) {
    const WindowRecord* rec = find_window_record(window);
    const WindowView w = load_window(b, window);
    if (rec == nullptr || !w.ok) {
        return false;
    }
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    u32 gadget = w.first_gadget;
    for (u32 step = 0; step < kMaxGadgets && gadget != 0; ++step) {
        const u32 gflags = b.r16(gadget + ndk::gg_Flags);
        const u32 activation = b.r16(gadget + ndk::gg_Activation);
        const u32 type = b.r16(gadget + ndk::gg_GadgetType);
        u32 gtype = type & ndk::GTYP_GTYPEMASK;
        if (gtype == ndk::GTYP_CUSTOMGADGET && boopsi_.custom_dispatcher(gadget) == 0) {
            gtype = ndk::GTYP_BOOLGADGET;
        }
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return false;
        }
        if (gtype != ndk::GTYP_BOOLGADGET || (gflags & ndk::GFLG_DISABLED) != 0 ||
            (activation & (ndk::GACT_RELVERIFY | ndk::GACT_IMMEDIATE)) == 0 ||
            !in_rect(resolve_gadget_box(b, w, gadget), wx, wy)) {
            gadget = next;
            continue;
        }
        LockSet locks(*exec_);
        if (!take_window(locks, window) ||
            (rec = find_window_record(window)) == nullptr || !window_open(window)) {
            return false;
        }
        if (locks.waited()) {
            return hit_bool_gadget(b, window, x, y);
        }
        // A gadtools gadget takes what the press chooses before it is drawn,
        // and gives the code of its GADGETDOWN.
        u16 code = 0;
        bool reports = true;
        if ((type & ndk::GTYP_GADTOOLS) != 0 && gadget_press_ != nullptr) {
            const Rect box = resolve_gadget_box(b, w, gadget);
            reports = gadget_press_(gadget_renderer_ctx_, window, gadget, wx - box.x0,
                                    wy - box.y0, code);
        }
        // A gadget that toggles its own state takes it when let go; its
        // release callback turns GFLG_SELECTED over.
        const bool toggles = (type & ndk::GTYP_GADTOOLS) != 0 &&
                             (activation & ndk::GACT_TOGGLESELECT) != 0;
        if (!toggles) {
            b.w16(gadget + ndk::gg_Flags, gflags | ndk::GFLG_SELECTED);
            draw_bool_gadget(b, window, rec->rp, gadget);
        }
        pressed_gadget_window_ = window;
        pressed_gadget_ = GadgetKind::Bool;
        pressed_bool_gadget_ = gadget;
        if ((activation & ndk::GACT_IMMEDIATE) != 0 && reports) {
            post_intuimessage(window, ndk::IDCMP_GADGETDOWN, code, gadget);
        }
        return true;
    }
    return false;
}

// The left button let go of the boolean gadget it held: the gadget is
// drawn as it now stands, a release over it reports GADGETUP, and one that
// does not toggle its own state shows unselected.
void Intuition::release_bool_gadget(Bus& b, u32 window, i32 x, i32 y) {
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        return;
    }
    const u32 gadget = pressed_bool_gadget_;
    pressed_bool_gadget_ = 0;
    const WindowRecord* rec = find_window_record(window);
    if (gadget == 0 || rec == nullptr || !window_open(window)) {
        return;
    }
    const WindowView w = load_window(b, window);
    const u32 gflags = b.r16(gadget + ndk::gg_Flags);
    const u32 activation = b.r16(gadget + ndk::gg_Activation);
    const u32 type = b.r16(gadget + ndk::gg_GadgetType);
    if (!w.ok || !b.ok()) {
        return;
    }
    // A gadget with no GACT_RELVERIFY has no release to verify: it stays
    // as the press left it, selected for its program to unselect, as a
    // program that keeps one of a row of gadgets chosen expects.
    if ((activation & ndk::GACT_RELVERIFY) == 0) {
        return;
    }
    const Rect box = resolve_gadget_box(b, w, gadget);
    const bool inside = window_at(x, y) == window && in_rect(box, x - w.left, y - w.top);
    const bool toggles = (type & ndk::GTYP_GADTOOLS) != 0 &&
                         (activation & ndk::GACT_TOGGLESELECT) != 0;
    // A gadtools gadget takes its new state before it is drawn again, and
    // says whether the click sends a GADGETUP.
    u16 code = 0;
    bool reports = true;
    if (inside && (type & ndk::GTYP_GADTOOLS) != 0 && gadget_release_ != nullptr) {
        reports = gadget_release_(gadget_renderer_ctx_, window, gadget, x - w.left - box.x0,
                                  y - w.top - box.y0, code);
    }
    if (!toggles) {
        b.w16(gadget + ndk::gg_Flags, gflags & ~ndk::GFLG_SELECTED);
    }
    rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    if (!gadtools_draws(b, window, rec->rp, gadget)) {
        if ((gflags & ndk::GFLG_GADGHIGHBITS) == ndk::GFLG_GADGHCOMP &&
            (gflags & ndk::GFLG_GADGIMAGE) == 0) {
            // Complementing the box again puts back what was under it.
            complement_gadget(b, window, rec->rp, gadget);
        } else {
            draw_bool_gadget(b, window, rec->rp, gadget);
        }
    }
    if (inside && reports && (activation & ndk::GACT_RELVERIFY) != 0) {
        post_intuimessage(window, ndk::IDCMP_GADGETUP, code, gadget);
    }
}

u32 Intuition::add_glist(u32 window, u32 gadget, i32 position, i32 count) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::AddGList)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kAddGList, base_,
            args_of<kAddGList>(window, gadget, position, count, 0));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return add_glist_body(window, gadget, position, count);
}

// body of: AddGList add_glist
u32 Intuition::add_glist_body(u32 window, u32 gadget, i32 position, i32 count) {
    if (window == 0 || gadget == 0 || count == 0 || !window_open(window)) {
        return 0xFFFFFFFF;
    }
    Bus b(*machine_);
    const u32 max_add = count < 0 ? kMaxGadgets : static_cast<u32>(count);
    const u32 add_limit = max_add < kMaxGadgets ? max_add : kMaxGadgets;
    u32 last = gadget;
    u32 added = 1;
    while (added < add_limit) {
        const u32 next = b.r32(last + ndk::gg_NextGadget);
        if (!b.ok()) {
            return 0xFFFFFFFF;
        }
        if (next == 0) {
            break;
        }
        last = next;
        ++added;
    }

    u32 cur = b.r32(window + ndk::wd_FirstGadget);
    if (!b.ok()) {
        return 0xFFFFFFFF;
    }
    u32 prev = 0;
    u32 pos = 0;
    const u32 target = position < 0 ? kMaxGadgets : static_cast<u32>(position);
    while (cur != 0 && pos < target && pos < kMaxGadgets) {
        prev = cur;
        cur = b.r32(cur + ndk::gg_NextGadget);
        if (!b.ok()) {
            return 0xFFFFFFFF;
        }
        ++pos;
    }

    b.w32(last + ndk::gg_NextGadget, cur);
    if (prev == 0) {
        b.w32(window + ndk::wd_FirstGadget, gadget);
    } else {
        b.w32(prev + ndk::gg_NextGadget, gadget);
    }
    if (!b.ok()) {
        return 0xFFFFFFFF;
    }
    u32 linked = gadget;
    for (u32 step = 0; step < added && linked != 0; ++step) {
        const u32 masked = native::guest_address(*machine_, linked);
        for (GadgetHookEntry& entry : gadget_hooks_) {
            if (native::guest_address(*machine_, entry.gadget) == masked) {
                entry.window = window;
            }
        }
        linked = b.r32(linked + ndk::gg_NextGadget);
        if (!b.ok()) {
            break;
        }
    }
    layout_gadgets(b, window, gadget, added, true);
    return pos;
}

u32 Intuition::remove_glist(u32 window, u32 gadget, i32 count) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::RemoveGList)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kRemoveGList, base_, args_of<kRemoveGList>(window, gadget, count));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return remove_glist_body(window, gadget, count);
}

// body of: RemoveGList remove_glist
u32 Intuition::remove_glist_body(u32 window, u32 gadget, i32 count) {
    if (window == 0 || gadget == 0 || count == 0 || !window_open(window)) {
        return 0xFFFFFFFF;
    }
    Bus b(*machine_);
    const u32 target = native::guest_address(*machine_, gadget);
    const u32 max_rem = count < 0 ? kMaxGadgets : static_cast<u32>(count);
    const u32 rem_limit = max_rem < kMaxGadgets ? max_rem : kMaxGadgets;
    // The active gadget, when it is one of those to go, is ended first,
    // while it is still in the window.
    if (custom_.gadget != 0 && custom_.window == window && custom_calls_ == 0) {
        const u32 active = native::guest_address(*machine_, custom_.gadget);
        bool going = false;
        bool from_target = false;
        u32 taken = 0;
        u32 at = b.r32(window + ndk::wd_FirstGadget);
        for (u32 pos = 0; pos < kMaxGadgets && at != 0 && b.ok() && taken < rem_limit; ++pos) {
            from_target = from_target || native::guest_address(*machine_, at) == target;
            if (from_target) {
                going = going || native::guest_address(*machine_, at) == active;
                ++taken;
            }
            at = b.r32(at + ndk::gg_NextGadget);
        }
        if (going && b.ok()) {
            abort_custom_gadget();
            if (!window_open(window)) {
                return 0xFFFFFFFF;
            }
        }
    }
    u32 prev = 0;
    u32 cur = b.r32(window + ndk::wd_FirstGadget);
    if (!b.ok()) {
        return 0xFFFFFFFF;
    }
    for (u32 pos = 0; pos < kMaxGadgets && cur != 0; ++pos) {
        if (native::guest_address(*machine_, cur) == target) {
            u32 tail = cur;
            u32 after = b.r32(tail + ndk::gg_NextGadget);
            if (!b.ok()) {
                return 0xFFFFFFFF;
            }
            u32 removed = 1;
            while (removed < rem_limit && after != 0) {
                tail = after;
                after = b.r32(tail + ndk::gg_NextGadget);
                if (!b.ok()) {
                    return 0xFFFFFFFF;
                }
                ++removed;
            }
            if (prev == 0) {
                b.w32(window + ndk::wd_FirstGadget, after);
            } else {
                b.w32(prev + ndk::gg_NextGadget, after);
            }
            b.w32(tail + ndk::gg_NextGadget, 0);
            if (!b.ok()) {
                return 0xFFFFFFFF;
            }
            u32 rem = cur;
            for (u32 step = 0; step < removed && rem != 0; ++step) {
                if (drag_ == Drag::Prop && drag_window_ == window &&
                    native::guest_address(*machine_, drag_gadget_) ==
                        native::guest_address(*machine_, rem)) {
                    drag_ = Drag::None;
                    drag_window_ = 0;
                    drag_gadget_ = 0;
                }
                if (custom_.gadget != 0 && custom_.window == window &&
                    native::guest_address(*machine_, custom_.gadget) ==
                        native::guest_address(*machine_, rem)) {
                    drop_custom_gadget();
                }
                clear_gadget_hook(rem);
                rem = b.r32(rem + ndk::gg_NextGadget);
                if (!b.ok()) {
                    break;
                }
            }
            return pos;
        }
        prev = cur;
        cur = b.r32(cur + ndk::gg_NextGadget);
        if (!b.ok()) {
            return 0xFFFFFFFF;
        }
    }
    return 0xFFFFFFFF;
}

void Intuition::refresh_glist(u32 gadget, u32 window, i32 count) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::RefreshGList)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kRefreshGList, base_,
                            args_of<kRefreshGList>(gadget, window, 0, count)).state !=
            CallState::Refused) {
        return;
    }
    refresh_glist_body(gadget, window, count);
}

// body of: RefreshGList refresh_glist
void Intuition::refresh_glist_body(u32 gadget, u32 window, i32 count) {
    if (window == 0 || gadget == 0 || count == 0 || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    const u32 max_count = count < 0 ? kMaxGadgets : static_cast<u32>(count);
    begin_batch();
    draw_gadget_list(b, window, gadget, max_count);
    end_batch();
}

void Intuition::new_modify_prop(u32 gadget, u32 window, u32 flags, u32 hpot, u32 vpot, u32 hbody,
                                u32 vbody, i32 count) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::NewModifyProp)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kNewModifyProp, base_,
            args_of<kNewModifyProp>(gadget, window, 0, flags, hpot, vpot, hbody, vbody, count));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    new_modify_prop_body(gadget, window, flags, hpot, vpot, hbody, vbody, count);
}

// body of: NewModifyProp new_modify_prop
void Intuition::new_modify_prop_body(u32 gadget, u32 window, u32 flags, u32 hpot, u32 vpot,
                                     u32 hbody, u32 vbody, i32 count) {
    if (window == 0 || gadget == 0 || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    const u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
    if (!b.ok() || gtype != ndk::GTYP_PROPGADGET) {
        return;
    }
    const u32 pi = b.r32(gadget + ndk::gg_SpecialInfo);
    if (!b.ok() || pi == 0) {
        return;
    }
    u32 new_flags = flags & 0xFFFF;
    if (drag_ == Drag::Prop && drag_window_ == window &&
        native::guest_address(*machine_, drag_gadget_) ==
            native::guest_address(*machine_, gadget)) {
        new_flags |= ndk::KNOBHIT;
    }
    b.w16(pi + ndk::pi_Flags, new_flags);
    b.w16(pi + ndk::pi_HorizPot, hpot & 0xFFFF);
    b.w16(pi + ndk::pi_VertPot, vpot & 0xFFFF);
    b.w16(pi + ndk::pi_HorizBody, hbody & 0xFFFF);
    b.w16(pi + ndk::pi_VertBody, vbody & 0xFFFF);
    if (!b.ok()) {
        return;
    }
    refresh_glist(gadget, window, count);
}

void Intuition::set_gadget_disabled(u32 gadget, u32 window, bool disabled) {
    if (window == 0 || gadget == 0 || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    if (!b.ok()) {
        return;
    }
    const u32 updated = disabled ? (flags | ndk::GFLG_DISABLED) : (flags & ~ndk::GFLG_DISABLED);
    b.w16(gadget + ndk::gg_Flags, updated);
    if (b.ok()) {
        // As on an Amiga, the gadgets after it in the list are drawn too.
        refresh_glist(gadget, window, -1);
    }
}

void Intuition::on_gadget(u32 gadget, u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::OnGadget)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kOnGadget, base_, args_of<kOnGadget>(gadget, window, 0)).state !=
            CallState::Refused) {
        return;
    }
    on_gadget_body(gadget, window);
}

// body of: OnGadget on_gadget
void Intuition::on_gadget_body(u32 gadget, u32 window) {
    set_gadget_disabled(gadget, window, false);
}

void Intuition::off_gadget(u32 gadget, u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::OffGadget)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kOffGadget, base_,
                            args_of<kOffGadget>(gadget, window, 0)).state !=
            CallState::Refused) {
        return;
    }
    off_gadget_body(gadget, window);
}

// body of: OffGadget off_gadget
void Intuition::off_gadget_body(u32 gadget, u32 window) {
    set_gadget_disabled(gadget, window, true);
}

void Intuition::intui_ticks() {
    constexpr u64 kTickUs = 100000;
    if (clock_ == nullptr || machine_ == nullptr) {
        return;
    }
    const u64 now = clock_();
    if (now - last_tick_us_ < kTickUs) {
        return;
    }
    last_tick_us_ = now;
    InputItem item;
    item.kind = InputItem::Kind::Tick;
    queue_input(item);
}

void Intuition::do_tick() {
    if (custom_.gadget != 0) {
        if (!window_open(custom_.window)) {
            drop_custom_gadget();
        } else {
            Bus b(*machine_);
            const u32 held = (buttons_ & kMouseLeft) != 0 ? IEQUALIFIER_LEFTBUTTON : 0;
            begin_batch();
            custom_input(b, mouse_x_, mouse_y_, IECODE_NOBUTTON, held, IECLASS_TIMER);
            end_batch();
        }
    }
    const u32 window = active_window_;
    if (window == 0 || (window_idcmp(window) & ndk::IDCMP_INTUITICKS) == 0 ||
        tick_outstanding(window)) {
        return;
    }
    post_intuimessage(window, ndk::IDCMP_INTUITICKS, 0);
}

bool Intuition::tick_outstanding(u32 window) const {
    Bus b(*machine_);
    return std::any_of(messages_.begin(), messages_.end(), [&](const TrackedMessage& tracked) {
        return b.r32(tracked.message + ndk::im_Class) == ndk::IDCMP_INTUITICKS &&
               b.r32(tracked.message + ndk::im_IDCMPWindow) == window;
    });
}

void Intuition::wheel_now(i32 steps) {
    if (steps == 0 || active_window_ == 0) {
        return;
    }
    // Over a gadtools gadget that scrolls, such as a list view, the wheel
    // scrolls it, as on later systems.
    if (gadget_wheel_ != nullptr && window_at(mouse_x_, mouse_y_) == active_window_) {
        Bus b(*machine_);
        const WindowView w = load_window(b, active_window_);
        u32 gadget = w.ok ? w.first_gadget : 0;
        for (u32 step = 0; step < kMaxGadgets && gadget != 0; ++step) {
            const u32 type = b.r16(gadget + ndk::gg_GadgetType);
            const u32 next = b.r32(gadget + ndk::gg_NextGadget);
            if (!b.ok()) {
                break;
            }
            if ((type & ndk::GTYP_GADTOOLS) != 0 &&
                in_rect(resolve_gadget_box(b, w, gadget), mouse_x_ - w.left,
                        mouse_y_ - w.top)) {
                const u32 over = active_window_;
                LockSet locks(*exec_);
                if (!take_window(locks, over) || active_window_ != over) {
                    return;
                }
                if (locks.waited()) {
                    wheel_now(steps);
                    return;
                }
                // Drawn as one change, as a click's redrawing is.
                begin_batch();
                u16 code = 0;
                bool report = false;
                const u32 window = active_window_;
                const bool taken =
                    gadget_wheel_(gadget_renderer_ctx_, window, gadget, steps, code, report);
                end_batch();
                if (taken) {
                    // A slider or scroller tells the program, as when a
                    // drag of its knob ends.
                    if (report) {
                        post_intuimessage(window, ndk::IDCMP_GADGETUP, code, gadget);
                    }
                    return;
                }
            }
            gadget = next;
        }
    }
    const u16 code = steps > 0 ? static_cast<u16>(ndk::NM_WHEEL_UP)
                               : static_cast<u16>(ndk::NM_WHEEL_DOWN);
    const i64 abs_steps = steps > 0 ? static_cast<i64>(steps) : -static_cast<i64>(steps);
    const WindowRecord* rec = find_window_record(active_window_);
    const bool unasked = rec != nullptr && rec->takes_wheel;
    for (i64 i = 0; i < abs_steps; ++i) {
        if (!post_intuimessage(active_window_, ndk::IDCMP_RAWKEY, code, 0, 0, 0, unasked)) {
            break;
        }
    }
}

void Intuition::take_wheel(u32 window) {
    if (WindowRecord* rec = find_window_record(window); rec != nullptr) {
        rec->takes_wheel = true;
    }
}

u32 Intuition::window_idcmp(u32 window) const {
    if (!window_open(window)) {
        return 0;
    }
    Bus b(*machine_);
    const u32 idcmp = b.r32(window + ndk::wd_IDCMPFlags);
    return b.ok() ? idcmp : 0;
}

bool Intuition::wants_keys(u32 window) const {
    return (window_idcmp(window) & (ndk::IDCMP_RAWKEY | ndk::IDCMP_VANILLAKEY)) != 0;
}

void Intuition::raw_key_now(u16 code, u16 qualifier) {
    // An active BOOPSI gadget takes every key but those that change the
    // screen in front, as a string gadget edits with them.
    if (custom_.gadget != 0 && window_open(custom_.window) && !is_screen_key(code, qualifier)) {
        Bus b(*machine_);
        custom_input(b, mouse_x_, mouse_y_, code, qualifier, IECLASS_RAWKEY);
        return;
    }
    if (take_command_key(code, qualifier)) {
        return;
    }
    const u32 idcmp = window_idcmp(active_window_);
    if ((idcmp & ndk::IDCMP_RAWKEY) != 0) {
        post_intuimessage(active_window_, ndk::IDCMP_RAWKEY, code, 0, 0, qualifier);
        return;
    }
    const bool key_down = (code & IECODE_UP_PREFIX) == 0;
    u8 character = 0;
    if ((idcmp & ndk::IDCMP_VANILLAKEY) != 0 && key_down && keymaps_ != nullptr &&
        keymaps_->map_vanilla(code, qualifier, &character, 1) == 1) {
        post_intuimessage(active_window_, ndk::IDCMP_VANILLAKEY, character, 0, 0, qualifier);
    }
}

bool Intuition::hit_prop_gadget(Bus& b, u32 window, i32 x, i32 y) {
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return false;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    const WindowView w = load_window(b, window);
    if (srec == nullptr || !w.ok) {
        return false;
    }
    const chrome::DrawInfoPens pens = screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth));
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    u32 gadget = w.first_gadget;
    for (u32 step = 0; step < kMaxGadgets && gadget != 0; ++step) {
        const u32 gflags = b.r16(gadget + ndk::gg_Flags);
        const u32 activation = b.r16(gadget + ndk::gg_Activation);
        const u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return false;
        }
        if (gtype != ndk::GTYP_PROPGADGET) {
            if (gtype != ndk::GTYP_BOOLGADGET && gtype != ndk::GTYP_CUSTOMGADGET &&
                gtype != ndk::GTYP_STRGADGET) {
                log_unhandled_gadget_type(gtype);
            }
            gadget = next;
            continue;
        }
        if ((gflags & ndk::GFLG_DISABLED) != 0) {
            gadget = next;
            continue;
        }
        const PropGeometry g = load_prop_geometry(b, w, gadget);
        if (!g.ok || !in_rect(g.box, wx, wy)) {
            gadget = next;
            continue;
        }
        LockSet locks(*exec_);
        if (!take_window(locks, window) || (rec = find_window_record(window)) == nullptr ||
            !window_open(window)) {
            return false;
        }
        if (locks.waited()) {
            return hit_prop_gadget(b, window, x, y);
        }
        if (g.knob.x0 <= g.knob.x1 && g.knob.y0 <= g.knob.y1 && in_rect(g.knob, wx, wy)) {
            b.w16(g.pi + ndk::pi_Flags, g.pflags | ndk::KNOBHIT);
            b.w16(gadget + ndk::gg_Flags, gflags | ndk::GFLG_SELECTED);
            drag_ = Drag::Prop;
            drag_window_ = window;
            drag_gadget_ = gadget;
            grab_x_ = wx - g.knob.x0;
            grab_y_ = wy - g.knob.y0;
            WindowView draw_w = w;
            draw_w.rp = rec->rp;
            draw_prop_gadget(*graphics_, b, draw_w, gadget, pens);
            if ((activation & ndk::GACT_IMMEDIATE) != 0) {
                post_prop_message(b, window, ndk::IDCMP_GADGETDOWN, gadget);
            }
            return true;
        }
        u32 new_hpot = g.hpot;
        u32 new_vpot = g.vpot;
        if ((g.pflags & ndk::FREEVERT) != 0 && g.knob.y0 <= g.knob.y1) {
            if (wy < g.knob.y0) {
                const i32 dec = static_cast<i32>(g.vpot) - static_cast<i32>(g.vbody);
                new_vpot = dec < 0 ? 0 : static_cast<u32>(dec);
            } else if (wy > g.knob.y1) {
                const u32 inc = static_cast<u32>(g.vpot) + static_cast<u32>(g.vbody);
                new_vpot = inc > ndk::MAXPOT ? ndk::MAXPOT : inc;
            }
        }
        if ((g.pflags & ndk::FREEHORIZ) != 0 && g.knob.x0 <= g.knob.x1) {
            if (wx < g.knob.x0) {
                const i32 dec = static_cast<i32>(g.hpot) - static_cast<i32>(g.hbody);
                new_hpot = dec < 0 ? 0 : static_cast<u32>(dec);
            } else if (wx > g.knob.x1) {
                const u32 inc = static_cast<u32>(g.hpot) + static_cast<u32>(g.hbody);
                new_hpot = inc > ndk::MAXPOT ? ndk::MAXPOT : inc;
            }
        }
        b.w16(g.pi + ndk::pi_HorizPot, new_hpot);
        b.w16(g.pi + ndk::pi_VertPot, new_vpot);
        WindowView draw_w = w;
        draw_w.rp = rec->rp;
        draw_prop_gadget(*graphics_, b, draw_w, gadget, pens);
        call_gadget_hook(gadget, new_vpot);
        if (window_open(window)) {
            if ((activation & ndk::GACT_IMMEDIATE) != 0) {
                post_prop_message(b, window, ndk::IDCMP_GADGETDOWN, gadget);
            }
            if ((activation & ndk::GACT_RELVERIFY) != 0) {
                post_prop_message(b, window, ndk::IDCMP_GADGETUP, gadget);
            }
            pressed_gadget_window_ = window;
            pressed_gadget_ = GadgetKind::Prop;
        }
        return true;
    }
    return false;
}

void Intuition::drag_prop(i32 x, i32 y) {
    LockSet locks(*exec_);
    if (!take_window(locks, drag_window_)) {
        return;
    }
    if (drag_window_ == 0 || drag_gadget_ == 0 || !window_open(drag_window_)) {
        drag_ = Drag::None;
        drag_window_ = 0;
        drag_gadget_ = 0;
        return;
    }
    const WindowRecord* rec = find_window_record(drag_window_);
    if (rec == nullptr) {
        drag_ = Drag::None;
        drag_window_ = 0;
        drag_gadget_ = 0;
        return;
    }
    Bus b(*machine_);
    const u32 gtype = b.r16(drag_gadget_ + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
    const u32 gflags = b.r16(drag_gadget_ + ndk::gg_Flags);
    if (!b.ok() || gtype != ndk::GTYP_PROPGADGET || (gflags & ndk::GFLG_DISABLED) != 0) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    WindowView w = load_window(b, drag_window_);
    if (srec == nullptr || !w.ok) {
        return;
    }
    w.rp = rec->rp;
    const PropGeometry g = load_prop_geometry(b, w, drag_gadget_);
    const u32 activation = b.r16(drag_gadget_ + ndk::gg_Activation);
    if (!g.ok || !b.ok()) {
        return;
    }
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    u16 new_hpot = g.hpot;
    u16 new_vpot = g.vpot;
    if ((g.pflags & ndk::FREEHORIZ) != 0 && g.travel_x > 0) {
        new_hpot = pot_from_offset((wx - grab_x_) - g.inner.x0, g.travel_x);
    }
    if ((g.pflags & ndk::FREEVERT) != 0 && g.travel_y > 0) {
        new_vpot = pot_from_offset((wy - grab_y_) - g.inner.y0, g.travel_y);
    }
    const u32 window = drag_window_;
    const u32 gadget = drag_gadget_;
    if (new_hpot != g.hpot || new_vpot != g.vpot) {
        b.w16(g.pi + ndk::pi_HorizPot, new_hpot);
        b.w16(g.pi + ndk::pi_VertPot, new_vpot);
        draw_prop_gadget(*graphics_, b, w, gadget,
                         screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth)));
        call_gadget_hook(gadget, new_vpot);
    }
    if (window_open(window) && (activation & ndk::GACT_FOLLOWMOUSE) != 0) {
        post_prop_message(b, window, ndk::IDCMP_MOUSEMOVE, gadget);
    }
}

void Intuition::end_prop_drag() {
    LockSet locks(*exec_);
    if (!take_window(locks, drag_window_)) {
        return;
    }
    const u32 window = drag_window_;
    const u32 gadget = drag_gadget_;
    drag_ = Drag::None;
    drag_window_ = 0;
    drag_gadget_ = 0;
    if (window == 0 || gadget == 0 || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    const u32 gflags = b.r16(gadget + ndk::gg_Flags);
    const u32 activation = b.r16(gadget + ndk::gg_Activation);
    const u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
    const u32 pi = b.r32(gadget + ndk::gg_SpecialInfo);
    if (!b.ok()) {
        return;
    }
    b.w16(gadget + ndk::gg_Flags, gflags & ~ndk::GFLG_SELECTED);
    if (gtype == ndk::GTYP_PROPGADGET && pi != 0) {
        const u32 pflags = b.r16(pi + ndk::pi_Flags);
        if (b.ok()) {
            b.w16(pi + ndk::pi_Flags, pflags & ~ndk::KNOBHIT);
        }
        const WindowRecord* rec = find_window_record(window);
        const ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
        if (srec != nullptr) {
            WindowView w = load_window(b, window);
            if (w.ok) {
                w.rp = rec->rp;
                draw_prop_gadget(*graphics_, b, w, gadget,
                                 screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth)));
            }
        }
    }
    if ((gflags & ndk::GFLG_DISABLED) == 0 && (activation & ndk::GACT_RELVERIFY) != 0) {
        post_prop_message(b, window, ndk::IDCMP_GADGETUP, gadget);
    }
}

}
