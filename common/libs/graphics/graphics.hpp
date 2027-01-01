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

#include "../../gfx/video_memory.hpp"
#include "../../nothrow_array.hpp"
#include "../../types.hpp"
#include "../deep_bitmaps.hpp"
#include "../exec/patch_gate.hpp"
#include "../gfx.hpp"
#include "../native.hpp"
#include "../text_blend.hpp"
#include "graphics_lvo.hpp"

#include <vector>

// graphics.library written in C++ for code run by the 68000 translator.
//
// It draws on the planar BitMap of a RastPort and has the colour table
// calls, the raster allocator and the fonts kept in the ROM: the built-in
// 8x8 topaz and those of rom_fonts.hpp. Text is drawn from the tables of
// whichever TextFont the RastPort has. The C++ methods are the same
// drawing code the native vectors use, for the Intuition windows and the
// shell console. Every other vector logs
// "graphics: unimplemented LVO -<n>" and ends the run with Unimplemented.
//
// Every guest pointer goes through native::Bus, so a bad one ends the run
// with BusError or AddressError.

namespace hombre {

// Colour entry, 0 to 15, as RGB4 where no program gave one: eight full ones,
// black, red, green, yellow, blue, magenta, cyan and white, and eight darker.
inline constexpr u16 kDefaultViewColours[16] = {
    0x000, 0xF00, 0x0F0, 0xFF0, 0x00F, 0xF0F, 0x0FF, 0xFFF,
    0x444, 0x800, 0x080, 0x880, 0x008, 0x808, 0x088, 0xAAA,
};

// The colours VideoControl has a ViewPort's playfields and sprites start at.
struct PlayfieldBases {
    u32 first = 0;
    u32 second = 8;
    u32 sprite_even = 16;
    u32 sprite_odd = 16;
};

// Whether the ColorMap holds the bases: one from before V39 ends before them.
inline bool has_playfield_bases(native::Bus& b, u32 map) {
    return map != 0 && b.r8(map + ndk::cm_Type) >= ndk::COLORMAP_TYPE_V39;
}

inline PlayfieldBases playfield_bases(native::Bus& b, u32 map) {
    return has_playfield_bases(b, map)
               ? PlayfieldBases{b.r16(map + ndk::cm_Bp_0_base),
                                b.r16(map + ndk::cm_Bp_1_base),
                                b.r16(map + ndk::cm_SpriteBase_Even),
                                b.r16(map + ndk::cm_SpriteBase_Odd)}
               : PlayfieldBases{};
}

class Exec;
class Intuition;
struct RomFont;

namespace raster {
struct Bitmap;
struct Clip;
struct Font;
struct RastPortView;
struct TextStyle;
}

// Hombre's own tags of a TextFontExtension, beside those ExtendFont takes:
// the guest address of a font's 4-bit coverage plane and its bytes a row.
constexpr u32 kTagCoverage = 0x80484D01;
constexpr u32 kTagCoverageModulo = 0x80484D02;

class Graphics {
public:
    // Makes graphics.library with its vectors and its list of the fonts in
    // memory: topaz 8, then the fonts of rom_fonts.hpp. exec must be
    // initialised. False if exec runs out of memory or native ids.
    // helper: makes the library itself, no library function
    bool init(m68k::Machine& m, Exec& exec, DisplayState& display);

    // Writes the display flags and the normal display size of the video
    // standard the machine runs at into GfxBase.
    // helper: writes the library's own state
    void publish_video_standard();

    // Keeps GfxBase's count of the vertical blanks, for the kernel's polls.
    // helper: the machine's own feed
    void count_frame();

    // A deep bitmap of width by height pixels in fmt: its BitMap in public
    // memory, its pixels cleared in fast memory, rows 16-byte aligned. 0,
    // with nothing kept, when either does not fit.
    u32 alloc_deep_bitmap(u32 width, u32 height, PixFmt fmt);  // gate: AllocBitMap
    // Frees a bitmap alloc_deep_bitmap made; any other is left alone.
    void free_deep_bitmap(u32 bitmap);  // gate: FreeBitMap
    // AllocBitMap: a bitmap of width by height in depth planes, or deep as
    // friend_bitmap is or as flags or a depth past 8 ask; 0 when it does
    // not fit.
    u32 alloc_bitmap(u32 width, u32 height, u32 depth, u32 flags,
                     u32 friend_bitmap);  // gate: AllocBitMap
    // FreeBitMap: frees a bitmap alloc_bitmap or AllocBitMap made.
    void free_bitmap(u32 bitmap);  // gate: FreeBitMap
    // AllocDBufInfo: a cleared DBufInfo for the ViewPort, 0 without memory.
    u32 alloc_dbuf_info(u32 vp);  // gate: AllocDBufInfo
    // FreeDBufInfo: frees one; replies still to come for it are dropped.
    void free_dbuf_info(u32 dbi);  // gate: FreeDBufInfo
    // ChangeVPBitMap: the ViewPort shows bitmap. Its RasInfo takes it, the
    // hook below is told, and those of the DBufInfo's safe and display
    // messages that have a reply port are replied at the start of the next
    // frame, by when the display shows the new bitmap and reads the old one
    // no more.
    void change_vp_bitmap(u32 vp, u32 bitmap, u32 dbi);  // gate: ChangeVPBitMap

    // Told when ChangeVPBitMap or MakeVPort has a ViewPort show another
    // bitmap; true when it is a screen's ViewPort.
    using VpBitmapShown = bool (*)(void* ctx, u32 vp, u32 bitmap);
    // helper: sets Hombre up
    void set_vp_bitmap_shown(VpBitmapShown shown, void* ctx) {
        vp_bitmap_shown_ = shown;
        vp_bitmap_shown_ctx_ = ctx;
    }
    // Told when MrgCop merges the screens' View, whose ViewPorts are the
    // screens'.
    using ScreensMerged = void (*)(void* ctx);
    // helper: sets Hombre up
    void set_screens_merged(ScreensMerged merged, void* ctx) {
        screens_merged_ = merged;
        screens_merged_ctx_ = ctx;
    }
    // Makes the BitMap at bitmap, which the caller owns, a deep one over
    // pixels it allocated, of width by height in fmt with rows of
    // bytes_per_row; an earlier entry for it is replaced. Its pens take the
    // palette's colours. False when the table is full.
    // helper: keeps the deep bitmaps
    bool attach_deep(u32 bitmap, u32 pixels, u32 pixel_bytes, u32 bytes_per_row, u32 width,
                     u32 height, PixFmt fmt, const u32* palette, u32 colormap);
    // Tells the display, or the damage sink, that rect of the bitmap
    // changed; rect counts in the bitmap's own pixels.
    // helper: tells the display
    void report_bitmap(u32 bitmap, const Rect& rect);
    // Forgets that bitmap is deep; its memory stays the caller's.
    // helper: keeps the deep bitmaps
    void detach_deep(u32 bitmap);

    // The lock of a deep bitmap, which LockBitMapTagList takes and drawing
    // into the bitmap honours: 0 until one is made.
    // helper: the system's locks
    u32 bitmap_lock(u32 bitmap) const;
    // The same, made on first use; 0 for a bitmap that is not deep, or when
    // exec has no memory for it. It lasts as long as the bitmap is deep.
    // helper: the system's locks
    u32 make_bitmap_lock(u32 bitmap);
    // Whether the bitmap's lock is held other than by the running task's own
    // call.
    // helper: the system's locks
    bool bitmap_held_elsewhere(u32 bitmap) const;
    // The exec graphics.library was made on, once init has run.
    // helper: gives exec
    Exec& exec() const { return *exec_; }
    // The deep bitmap at that address, null for a planar one.
    // helper: keeps the deep bitmaps
    const DeepBitmap* deep(u32 bitmap) const { return deep_bitmaps_.find(bitmap); }
    // helper: keeps the deep bitmaps
    DeepBitmap* deep(u32 bitmap) { return deep_bitmaps_.find(bitmap); }
    // helper: keeps the deep bitmaps
    const DeepBitmaps& deep_bitmaps() const { return deep_bitmaps_; }
    // Room left in the table of deep bitmaps.
    // helper: keeps the deep bitmaps
    u32 deep_room() const { return deep_bitmaps_.free_count(); }

    // The 256 colours of a ColorMap as 0x00RRGGBB, kept in step with it
    // from then on: what pens draw in on a deep bitmap of that screen. Up
    // to kMaxPalettes ColorMaps; null past that, or for 0.
    // helper: reads a ColorMap
    const u32* palette_for(u32 colormap);
    // Lets go of a ColorMap's palette when its screen closes.
    // helper: reads a ColorMap
    void release_palette(u32 colormap);
    // A colour of some ColorMap changed: the palettes follow.
    // helper: reads a ColorMap
    void palettes_changed();
    // The lists made for the ViewPort take the colours its ColorMap has now.
    // helper: reads a ColorMap
    void show_view_colours(u32 vp);

    // helper: gives the base
    u32 graphics_base() const { return base_; }
    // The system's copper list, which gb_copinit points at: a program that
    // gives the copper back points COP1LC at it.
    // helper: reads graphics' state
    u32 system_copper_list() const { return copinit_; }
    // Two zero words in chip memory: a sprite that shows nothing, where the
    // system's list points the sprites.
    // helper: reads graphics' state
    u32 system_blank_sprite() const;
    // What the system's list points a sprite at each frame: the image
    // ChangeSprite gave it, or the blank one.
    // helper: reads graphics' state
    u32 system_sprite(u32 sprite) const;
    // Called when ChangeSprite gives the pointer's sprite an image of
    // height rows, and with 0 when that image went with its program.
    using PointerSprite = void (*)(void* ctx, u32 data, u32 height);
    // helper: sets Hombre up
    void set_pointer_sprite(PointerSprite changed, void* ctx) {
        pointer_sprite_ = changed;
        pointer_sprite_ctx_ = ctx;
    }
    // The empty list the system's list jumps to through COP2LC, which COP2LC
    // names while the system draws.
    // helper: reads graphics' state
    u32 system_view_list() const;
    // A screen's ViewPort to show in the screens' copper list, the frame line
    // of its top, the rows of its view to show there and what its user copper
    // list does, null for what the ViewPort's own does now.
    struct ScreenPart {
        u32 vp;
        i32 top;
        u32 rows;
        const NothrowArray<UserCopIns>* user = nullptr;
    };
    // Builds and shows the screens' copper list. False, with nothing
    // changed, when a part cannot be made.
    // helper: builds the screens' copper list
    bool show_screens(const NothrowArray<ScreenPart>& parts);
    // Lets the screens' copper list go.
    // helper: builds the screens' copper list
    void drop_screens_list();
    // The list COP2LC names while the screens are shown: the screens' list,
    // or the empty one the system's list jumps through.
    // helper: reads graphics' state
    u32 system_cop2_list() const;
    // Whether list is the screens' copper list or the View list shown.
    // helper: reads graphics' state
    bool made_list(u32 list) const;
    // helper: reads a font
    u32 topaz_font() const { return topaz_; }
    // The TextAttr that names the built-in font, as Screen.Font points to one.
    // helper: reads a font
    u32 topaz_attr() const { return topaz_attr_; }

    // The font InitRastPort gives a RastPort: topaz until set_default_font
    // names another.
    // helper: reads a font
    u32 default_font() const;
    // Makes font the default font, topaz for 0, opening it and closing the
    // default it replaces as OpenFont and CloseFont count accessors.
    // helper: keeps the default font
    void set_default_font(u32 font);
    // OpenFont(textAttr) and CloseFont(textFont) for code that is not the
    // guest's: the font in memory nearest the TextAttr at text_attr, with
    // one more accessor or none, and one accessor fewer.
    u32 open_font(u32 text_attr);  // gate: OpenFont
    void close_font(u32 font);     // gate: CloseFont
    // The height, baseline and width of a font, for laying text out in it.
    struct FontMetrics {
        i32 y_size;
        i32 baseline;
        i32 x_size;
    };
    // helper: reads a font
    FontMetrics font_metrics(u32 font);
    // The tag list ExtendFont gave the font, 0 for none.
    // helper: reads a font
    u32 font_tags(u32 font);
    // TextLength in font, 0 for the built-in font: how far Text would move
    // the pen for the characters.
    // helper: measures text
    u32 text_width(u32 font, const u8* chars, u32 count);
    // How many of the characters, from the first on, Text in font would
    // draw within width pixels.
    // helper: measures text
    u32 text_fit(u32 font, const u8* chars, u32 count, i32 width);
    // One more accessor of a font that is open, as OpenFont for its own
    // TextAttr would count it.
    // helper: keeps a font
    void hold_font(u32 font);
    // Gives back what hold_font took. No CloseFont, as that was no OpenFont.
    // helper: keeps a font
    void let_go_font(u32 font);
    // Draws the characters in font, 0 for the built-in one, in the
    // RastPort's pens, draw mode, spacing and styles, with the
    // antialiasing Text has, and moves its pen past them. How far the pen
    // moved.
    // helper: draws through styled_text_in
    u32 text_in(u32 rp, u32 font, const u8* chars, u32 count);
    // The same without the RastPort's spacing and styles: they are its
    // program's, and the system labels its windows and gadgets plainly.
    // helper: draws through styled_text_in
    u32 plain_text_in(u32 rp, u32 font, const u8* chars, u32 count);
    // The same in the spacing and styles given.
    // gate: Text
    u32 styled_text_in(u32 rp, u32 font, const raster::TextStyle& style, const u8* chars,
                       u32 count);
    // Draws the characters in font, 0 for the built-in one, in pen on the
    // BitMap at bitmap_addr, loaded as bitmap, from x with their baseline
    // at baseline and in the style given, antialiased as Text is. How far a
    // pen would move.
    // helper: Hombre's own drawing
    u32 text_on(native::Bus& b, const raster::Bitmap& bitmap, u32 bitmap_addr,
                const raster::Clip& clip, u8 pen, u32 font, const raster::TextStyle& style,
                i32 x, i32 baseline, const u8* chars, u32 count);
    // The style to draw text in font with for the TextAttr that asked for it:
    // the styles asked for which the font does not have of its own.
    // helper: reads the two structures
    raster::TextStyle asked_style(u32 attr, u32 font) const;

    // UCopperListInit(ucl, n): empties the user copper list, with room for n
    // instructions in its first block, and returns that block; 0 when n is
    // out of range or there is no memory.
    u32 u_copper_list_init(u32 ucl, u32 n);  // gate: UCopperListInit
    // CWait(ucl, v, h): writes a wait into the list's current instruction,
    // which only CBump moves on from. False when the list has no room or is
    // not one UCopperListInit made.
    bool c_wait(u32 ucl, u32 v, u32 h);  // gate: CWait
    // CMove(ucl, reg, value): writes a move, as CWait does a wait.
    bool c_move(u32 ucl, u32 reg, u32 value);  // gate: CMove
    // CBump(ucl): goes on to the next instruction, in a new block when the
    // current one is full.
    void c_bump(u32 ucl);  // gate: CBump
    // FreeCopList(block): frees a user copper list's blocks from block on, or
    // the block MakeVPort made for a ViewPort's DspIns.
    void free_cop_list_lvo(u32 block);  // gate: FreeCopList
    // FreeVPortCopLists(vp): frees the lists of the ViewPort, its UCopList
    // too, and clears their pointers in it.
    void free_vport_cop_lists(u32 vp);  // gate: FreeVPortCopLists
    // Puts what the ViewPort's user copper list does in a long frame after
    // what out holds. False when there is no memory.
    // helper: reads a user copper list
    bool read_user_copper(u32 vp, NothrowArray<UserCopIns>& out);

    void init_rastport(u32 rp);  // gate: InitRastPort
    // helper: sets the three pens through their gates
    void set_pens(u32 rp, u32 fg, u32 bg, u32 mode);
    void set_a_pen(u32 rp, u32 pen);   // gate: SetAPen
    void set_b_pen(u32 rp, u32 pen);   // gate: SetBPen
    void set_dr_md(u32 rp, u32 mode);  // gate: SetDrMd
    // The styles Text draws, as SetSoftStyle sets them: the answer is the
    // style text now has.
    u32 set_soft_style(u32 rp, u32 style, u32 enable);  // gate: SetSoftStyle
    void move(u32 rp, i32 x, i32 y);   // gate: Move
    void rect_fill(u32 rp, i32 x0, i32 y0, i32 x1, i32 y1);  // gate: RectFill
    void set_rgb4(u32 vp, u32 index, u32 red, u32 green, u32 blue);  // gate: SetRGB4
    void load_rgb32(u32 vp, u32 table);  // gate: LoadRGB32
    // VideoControl for the system itself: tags that cannot be read end
    // nobody's run.
    void video_control(u32 map, u32 tags);  // gate: VideoControl
    // BltBitMap: copies a rectangle between bitmaps, or within one, plane
    // by plane through the minterm and the plane mask. The number of
    // planes written. Blits take bitmaps of up to 16384 pixels a side, as
    // the source of every blit and as BltBitMap's destination; other
    // drawing stops at 4096.
    u32 blt_bitmap(u32 src, i32 sx, i32 sy, u32 dst, i32 dx, i32 dy, i32 width, i32 height,
                   u32 minterm, u32 mask);  // gate: BltBitMap
    // gate: BltBitMapRastPort
    void blt_bitmap_rastport(u32 src, i32 sx, i32 sy, u32 rp, i32 dx, i32 dy, i32 width,
                             i32 height, u32 minterm);
    // BltMaskBitMapRastPort: the same, but only where a bit of the one-plane
    // mask, as large as the source and indexed in its coordinates, is set.
    // Minterm 0x20 writes the inverted source, anything else the source.
    // Nothing is drawn for a null mask. A mask of 1, no address of a plane,
    // comes from programs that pass a truth value there to have the source's
    // own alpha used: an ARGB32 source, whose colours are scaled by its
    // alpha, is then blended, and any other source copied.
    // gate: BltMaskBitMapRastPort
    void blt_mask_bitmap_rastport(u32 src, i32 sx, i32 sy, u32 rp, i32 dx, i32 dy, i32 width,
                                  i32 height, u32 minterm, u32 mask);
    // Blends a deep ARGB32 source into the RastPort inside its clip: over
    // what is there on ARGB32 and RGB16 destinations, and as a copy of the
    // pixels whose alpha is at least 128 on LUT8 ones, in the nearest of
    // the destination's colours. The alpha byte of an ARGB32 destination is
    // written opaque. Nothing is drawn on a planar destination, whose
    // colours the source has no way to name.
    // helper: Hombre's own drawing
    void blt_alpha_rastport(u32 src, i32 sx, i32 sy, u32 rp, i32 dx, i32 dy, i32 width,
                            i32 height);
    // CopySBitMap: the layer shows its super bitmap again, from the scroll
    // offset on. SyncSBitMap: the super bitmap takes what the layer shows,
    // so it holds all of the layer's drawing. Neither does anything for a
    // layer without a super bitmap of its own.
    void copy_super_bitmap(u32 layer);  // gate: CopySBitMap
    void sync_super_bitmap(u32 layer);  // gate: SyncSBitMap
    // The colour of pen index of the ColorMap, eight bits a gun. False for
    // a bad map or a pen it has not.
    // helper: reads a ColorMap
    bool color_of(u32 colormap, u32 index, u8& red, u8& green, u8& blue);
    void draw_line(u32 rp, i32 x1, i32 y1);  // gate: Draw
    // Draws the characters in the built-in font, whatever font the
    // RastPort has, and moves its pen past them, for text laid out in
    // that font's cells. How far the pen moved.
    u32 text(u32 rp, const u8* chars, u32 count);  // gate: Text
    // gate: ScrollRaster
    void scroll(u32 rp, i32 dx, i32 dy, i32 x0, i32 y0, i32 x1, i32 y1);
    void set_font(u32 rp, u32 font);  // gate: SetFont
    // The native drawing draws without the chip's blitter, so taking it and
    // giving it back change nothing.
    void own_blitter();     // gate: OwnBlitter
    void disown_blitter();  // gate: DisownBlitter
    // Records the display mode of a ViewPort, for GetVPModeID, and
    // forgets it.
    // helper: keeps the display modes
    void set_vp_mode_id(u32 vp, u32 id);
    // helper: keeps the display modes
    void clear_vp_mode_id(u32 vp);
    // Asked before text is drawn in JAM2 through a RastPort with bg as its
    // B pen, with the text's box, both in the RastPort's coordinates: true
    // when what stands for the B pen inside keep has been drawn under the
    // box instead, as a window bar drawn in more than the one pen a 3.1
    // bar is filled with is; the glyphs then go over it as JAM1 draws them.
    using TextBackdrop = bool (*)(void* ctx, u32 rp, u32 bg, const Rect& box, Rect& keep);
    // helper: sets Hombre up
    void set_text_backdrop(TextBackdrop backdrop, void* ctx) {
        text_backdrop_ = backdrop;
        text_backdrop_ctx_ = ctx;
    }
    // Called by LoadView, which has COP2LC follow the view it shows: list is
    // the view's copper list, or 0 to have the system's list jump to the
    // system's end through it again, whatever list a program put there.
    using ViewLoaded = void (*)(void* ctx, u32 list);
    // helper: sets Hombre up
    void set_view_loaded(ViewLoaded loaded, void* ctx) {
        view_loaded_ = loaded;
        view_loaded_ctx_ = ctx;
    }
    // Called when LoadView shows a program's own View for the first time.
    using OwnViewShown = void (*)(void* ctx);
    // helper: sets Hombre up
    void set_own_view_shown(OwnViewShown shown, void* ctx) {
        own_view_shown_ = shown;
        own_view_shown_ctx_ = ctx;
    }
    // The View of the screens, which LoadView brings back. GfxBase's
    // ActiView names it until a program shows its own.
    // helper: sets Hombre up
    void set_system_view(u32 view);
    // The screens are shown again in place of a program's View.
    // helper: display state
    void show_system_view();
    // helper: display state
    bool program_view_shown() const { return shown_list_ != 0; }
    // The list the copper runs for a value of LOFlist: the screens' for the
    // system's end, and 0 for one that is no list's address in chip memory.
    // helper: display state
    u32 list_named_by(u32 lof) const;
    // Whether the display shows a list a program wrote into LOFlist: no
    // View is shown and LOFlist names a list that is not the system's.
    // helper: display state
    bool program_list_shown() const;
    // Whether a blit a processor started on the chips still has rows to run,
    // which WaitBlit waits for; without one WaitBlit returns at once.
    using BlitterBusy = bool (*)(void* ctx);
    // helper: sets Hombre up
    void set_blitter_busy(BlitterBusy busy, void* ctx) {
        blitter_busy_ = busy;
        blitter_busy_ctx_ = ctx;
    }
    // Where the pixels of display bitmaps go: the guest's window onto the
    // adapter's video memory, when it has one. Without it every pixel comes
    // from exec's memory, as before.
    // helper: sets Hombre up
    void set_video_memory(const gfx::VideoMemory& memory) { video_memory_ = memory; }
    // The guest's window onto video memory; false without one.
    // helper: video memory
    bool video_memory_usage(gfx::VideoMemoryUsage& usage) const {
        if (video_memory_.usage == nullptr) {
            return false;
        }
        usage = video_memory_.usage(video_memory_.ctx);
        return true;
    }
    // The chips GfxBase's ChipRevBits0 says the machine has, GFXF_ bits:
    // 0 for OCS, 3 for ECS, 0xF for AGA. Set before init or after it.
    // helper: sets Hombre up
    void set_chip_rev_bits(u8 bits);
    // The cleared pixels of bytes from the video memory window, or 0 when
    // there is no window or no room in it, which is logged once.
    // helper: video memory
    u32 alloc_video_memory(u32 bytes, gfx::VramHeap::Kind kind);
    // Gives a video memory address back; false, changing nothing, for one
    // that is not in the window.
    // helper: video memory
    bool free_video_memory(u32 address);

private:
    friend struct GraphicsNatives;
    friend class Intuition;

    static constexpr u32 kVectors = graphics_lvo::Last / 6;

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    DisplayState* display_ = nullptr;
    u32 base_ = 0;
    u8 chip_rev_bits_ = 0xF;
    u32 copinit_ = 0;
    u32 topaz_ = 0;
    u32 topaz_name_ = 0;
    u32 topaz_attr_ = 0;
    // The MonitorSpecs OpenMonitor hands out for the default, NTSC and PAL
    // monitors, made on first use.
    u32 monitor_ = 0;
    u32 ntsc_monitor_ = 0;
    u32 pal_monitor_ = 0;
    u32 hombre_monitor_ = 0;
    // The names that monitor drivers gave display modes instead of ours.
    struct ModeName {
        u32 id = 0;
        u8 name[32]{};
    };
    std::vector<ModeName> mode_names_;
    DeepBitmaps deep_bitmaps_{};
    // The locks made for deep bitmaps.
    struct BitmapLock {
        u32 bitmap;
        u32 sem;
    };
    std::vector<BitmapLock> bitmap_locks_;
    void drop_bitmap_lock(u32 bitmap);
    struct HostPalette {
        u32 colormap = 0;
        u32 rgb[256]{};
    };
    static constexpr u32 kMaxPalettes = 8;
    HostPalette palettes_[kMaxPalettes]{};
    void sync_palette(HostPalette& palette);
    // The display modes of the ViewPorts registered for GetVPModeID.
    static constexpr u32 kVpModeIds = 256;
    struct VpModeId {
        u32 vp;
        u32 id;
    };
    bool vp_mode_id(u32 vp, u32& id) const;
    std::vector<VpModeId> vp_mode_ids_;
    NativeVector vectors_[kVectors]{};
    // The vectors of the gated functions, as make_native_library fills them.
    FunctionSlot slots_[kVectors]{};

    u32 alloc_deep_bitmap_body(u32 width, u32 height, PixFmt fmt, bool video);
    void free_deep_bitmap_body(u32 bitmap);
    u32 alloc_bitmap_body(u32 width, u32 height, u32 depth, u32 flags, u32 friend_bitmap);
    void free_bitmap_body(u32 bitmap);
    // Frees the first planes planes of a planar bitmap, then the bitmap.
    void free_planes(native::Bus& b, u32 bitmap, u32 planes);
    u32 alloc_dbuf_info_body(u32 vp);
    void free_dbuf_info_body(u32 dbi);
    void change_vp_bitmap_body(u32 vp, u32 bitmap, u32 dbi);
    // Replies message, when it has a reply port, at the next frame.
    void reply_at_next_frame(native::Bus& b, u32 message);
    static void expire_replies(void* ctx, u64 now_us);
    static bool has_replies(void* ctx);
    static u64 next_reply_us(void* ctx);
    static void drop_replies(void* ctx, u32 task);

    // A DBufInfo message to reply, the task that asked and when.
    struct FrameReply {
        u32 message = 0;
        u32 task = 0;
        u64 due_us = 0;
    };
    static constexpr u32 kMaxFrameReplies = 16;
    FrameReply frame_replies_[kMaxFrameReplies]{};
    u32 frame_reply_count_ = 0;
    VpBitmapShown vp_bitmap_shown_ = nullptr;
    void* vp_bitmap_shown_ctx_ = nullptr;
    ScreensMerged screens_merged_ = nullptr;
    void* screens_merged_ctx_ = nullptr;
    u32 open_font_body(u32 text_attr);
    void close_font_body(u32 font);
    void init_rastport_body(u32 rp);
    void set_a_pen_body(u32 rp, u32 pen);
    void set_b_pen_body(u32 rp, u32 pen);
    void set_dr_md_body(u32 rp, u32 mode);
    u32 set_soft_style_body(u32 rp, u32 style, u32 enable);
    void move_body(u32 rp, i32 x, i32 y);
    void rect_fill_body(u32 rp, i32 x0, i32 y0, i32 x1, i32 y1);
    void set_rgb4_body(u32 vp, u32 index, u32 red, u32 green, u32 blue);
    void load_rgb32_body(u32 vp, u32 table);
    void draw_line_body(u32 rp, i32 x1, i32 y1);
    void scroll_body(u32 rp, i32 dx, i32 dy, i32 x0, i32 y0, i32 x1, i32 y1);
    void set_font_body(u32 rp, u32 font);
    u32 blt_bitmap_body(u32 src, i32 sx, i32 sy, u32 dst, i32 dx, i32 dy, i32 width, i32 height,
                        u32 minterm, u32 mask);
    void blt_bitmap_rastport_body(u32 src, i32 sx, i32 sy, u32 rp, i32 dx, i32 dy, i32 width,
                                  i32 height, u32 minterm);
    void blt_mask_bitmap_rastport_body(u32 src, i32 sx, i32 sy, u32 rp, i32 dx, i32 dy,
                                       i32 width, i32 height, u32 minterm, u32 mask);
    void copy_super_bitmap_body(u32 layer);
    void sync_super_bitmap_body(u32 layer);
    u32 text_body(u32 rp, const u8* chars, u32 count);
    // Hands the characters in font and style to a patch on Text. False when Text is not
    // patched or the patch was refused: the caller then draws them itself.
    bool text_through_patch(u32 rp, u32 font, const raster::TextStyle& style, const u8* chars,
                            u32 count, u32& advance);
    // Who holds each pen of the screen's colour map, for ObtainPen and
    // ReleasePen: how many programs share it, and whether one holds it alone.
    // Besides them the system holds the first kSystemPens and the chrome's
    // pens of a screen of that many planes, which stay shared.
    static constexpr u32 kPens = 256;
    static constexpr u32 kSystemPens = 8;
    u16 pen_users_[kPens]{};
    bool pen_exclusive_[kPens]{};
    // The pens a program has had: a picture drawn with one may still be shown
    // once it is released, so its colour is changed only when it has to be.
    bool pen_had_[kPens]{};
    // The palettes text has blended through lately: four ColorMaps by
    // their guest address, each with the palette_gen its cache holds, the
    // least recently used one reused first.
    static constexpr u32 kBlendCaches = 4;
    struct BlendCache {
        text_blend::Cache cache;
        u32 map = 0;
        u32 palette_gen = 0;
        u32 used = 0;
    };
    BlendCache blend_caches_[kBlendCaches]{};
    u32 blend_clock_ = 0;
    TextBackdrop text_backdrop_ = nullptr;
    void* text_backdrop_ctx_ = nullptr;
    ViewLoaded view_loaded_ = nullptr;
    void* view_loaded_ctx_ = nullptr;
    OwnViewShown own_view_shown_ = nullptr;
    void* own_view_shown_ctx_ = nullptr;
    // The lists MakeVPort made, each with the first of the instructions that
    // load its colours, their number, and where MrgCop put it last: the
    // cprlist and the instruction in that. An empty one has no colours.
    struct CopList {
        u32 address;
        u32 viewport;
        u32 capacity;
        u32 colours;
        u32 colours_at;
        u32 merged;
        u32 merged_at;
        // The line of the ViewPort's top, shown or not.
        i32 top;
        // What it was made for: the View, the rows from the top and
        // the colour bases.
        u32 view;
        u32 rows;
        PlayfieldBases bases{};
    };
    // The cprlists MrgCop made and the copper's lists they name.
    struct CprList {
        u32 address;
        u32 start;
        u32 capacity;
    };
    // A ViewPort's part of a merged list: its CopList, top line, place in
    // the code, instruction count, order among the parts, ViewPort, the top
    // of its view and what its user copper list does, null to read it.
    struct Part {
        u32 list;
        i32 top;
        u32 at;
        u32 count;
        u32 order;
        u32 vp;
        i32 view_top;
        const NothrowArray<UserCopIns>* user = nullptr;
    };
    // One MrgCop replaced while it was shown: the copper may be in it until
    // the frame it began ends.
    struct RetiredList {
        CprList list;
        u64 frame;
    };
    NothrowArray<CopList> cop_lists_;
    NothrowArray<CprList> cpr_lists_;
    NothrowArray<RetiredList> retired_lists_;
    // The blocks of the user copper lists, with the instructions each has
    // room for. A program may write anything into its UCopList and the
    // blocks: only recorded blocks are written, read or freed.
    struct UserCopBlock {
        u32 address;
        u32 capacity;
    };
    NothrowArray<UserCopBlock> user_cop_blocks_;
    // The list of the program's View shown, 0 while the screens are.
    u32 shown_list_ = 0;
    u32 system_view_ = 0;
    // The screens' merged list, zero while there is none.
    CprList screens_list_{};
    static constexpr u32 kSprites = 8;
    // The image of each sprite, 0 while it shows none.
    u32 sprite_data_[kSprites]{};
    PointerSprite pointer_sprite_ = nullptr;
    void* pointer_sprite_ctx_ = nullptr;
    void point_sprite(u32 sprite, u32 data);
    void place_sprite(u32 vp, u32 sprite);
    void drop_sprites_of(u32 program);
    u32 make_vport_body(u32 view, u32 vp);
    u32 build_vport(u32 view, u32 vp, u32 rows);
    u32 build_vport_at(u32 view, u32 vp, u32 rows, i32 top,
                       const PlayfieldBases* kept = nullptr);
    u32 mrg_cop_body(u32 view);
    void scroll_vport_body(u32 vp);
    u32 merge_view(u32 view, NothrowArray<Part>& parts);
    void free_cpr_list_body(u32 address);
    void free_list_memory(const CprList& list);
    void retire_cpr_list(u32 address);
    void free_retired_lists();
    CopList* cop_list(u32 address);
    CprList* cpr_list(u32 address);
    void free_cop_list(u32 address);
    const UserCopBlock* user_cop_block(u32 address) const;
    u32 first_user_cop_block(u32 vp);
    u32 new_user_cop_block(u32 capacity);
    bool write_user_cop_ins(u32 ucl, u32 opcode, u32 first, u32 second);
    void free_user_cop_blocks(u32 block);
    u32 u_copper_list_init_body(u32 ucl, u32 n);
    bool c_wait_body(u32 ucl, u32 v, u32 h);
    bool c_move_body(u32 ucl, u32 reg, u32 value);
    void c_bump_body(u32 ucl);
    void free_cop_list_body(u32 block);
    void free_vport_cop_lists_body(u32 vp);
    void forget_merged(u32 address);
    void video_control_body(native::Bus& b, u32 map, u32 tags);
    void set_view_colour(native::Bus& b, u32 vp, u32 index, u32 high, u32 low);
    void show_list(u32 list);
    static void view_program_ended(void* ctx, u32 program);
    BlitterBusy blitter_busy_ = nullptr;
    void* blitter_busy_ctx_ = nullptr;
    gfx::VideoMemory video_memory_{};
    bool video_full_logged_ = false;
    bool in_video_memory(u32 address) const {
        return address != 0 && video_memory_.contains != nullptr &&
               video_memory_.contains(video_memory_.ctx, address);
    }
    // A TextFont with its glyph tables, in one block of exec's memory and
    // at the end of the fonts in memory, named by the guest string at
    // name. 0 if exec has no memory for it.
    u32 add_rom_font(native::Bus& b, const RomFont& font, u32 name);
    // The glyph tables and the styles rp draws text with: those of its
    // font, or of the font at own, or of the built-in font for one without
    // glyph tables. False if the RastPort cannot be read.
    bool text_font(native::Bus& b, u32 rp, raster::Font& font, raster::TextStyle& style);
    bool text_font(native::Bus& b, u32 rp, u32 own, raster::Font& font,
                   raster::TextStyle& style);
    // Draws the characters in the RastPort's draw mode and moves its pen
    // past them; in its font and styles for own_font, else in the
    // built-in font. How far the pen moved.
    u32 draw_text(u32 rp, const u8* chars, u32 count, bool own_font);
    // Draws the characters in font through the RastPort's pens, draw mode
    // and style, with blend for the antialiasing Text has, and moves its
    // pen past them. How far the pen moved.
    u32 draw_run(native::Bus& b, u32 rp, const raster::Font& font,
                 const raster::TextStyle& style, const u8* chars, u32 count, bool blend);
    // One tf_Accessor more or fewer, as OpenFont and CloseFont count them.
    void acquire_font(native::Bus& b, u32 font);
    void release_font(native::Bus& b, u32 font);
    // The ramp cache of the palette of a bitmap of depth planes, which holds
    // the colours of its 2^depth pens, or nullptr when it has too few planes
    // for text to be blended or Intuition knows no ColorMap for it.
    text_blend::Cache* blend_for(u32 bitmap_addr, u32 depth);
    // What a blit does with a source's alpha: nothing, or blend by it, with
    // colours that are whole or that it already scales.
    enum class SourceAlpha : u8 { Ignored, Straight, Premultiplied };
    void blit_deep(native::Bus& b, const raster::Bitmap& src, i32 sx, i32 sy,
                   const raster::Bitmap& dst, const raster::Clip* clip, i32 dx, i32 dy,
                   i32 width, i32 height, u32 minterm, u32 mask, u32 mask_addr,
                   u32 mask_stride, SourceAlpha alpha);
    u32 blit(native::Bus& b, u32 src, i32 sx, i32 sy, const raster::RastPortView& v,
             const raster::Clip* clip, i32 dx, i32 dy, i32 width, i32 height, u32 minterm,
             u32 mask, u32 mask_addr = 0, u32 mask_stride = 0,
             SourceAlpha alpha = SourceAlpha::Ignored);
    // A blit works on a row kBlitRun pixels at a time: blit_row_ holds them
    // from a source plane, a byte a pixel, blit_values_ from a deep source
    // or for a deep destination.
    static constexpr u32 kBlitRun = 4096;
    u8 blit_row_[kBlitRun]{};
    u32 blit_values_[kBlitRun]{};
};

}
