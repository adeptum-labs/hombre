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

#include "graphics_internal.hpp"

#include "../../hardware/chipset.hpp"
#include "../../hardware/custom_chips.hpp"
#include "../../hardware/video_timing.hpp"
#include "../rom_fonts.hpp"
#include "../version.hpp"

namespace hombre {

using namespace graphics_detail;

namespace {

// The system's copper list: the display shows the front screen while
// COP1LC points at it, without running it. As on an Amiga it points the
// sprites at a blank one and ends by jumping to the list COP2LC names,
// which is the end that follows it while the system draws. A program that
// turns interrupts off, so that nothing writes COP2LC again, can put a
// list of its own there and keep COP1LC at the system's. The two zero
// words after the end are the blank sprite.
constexpr u32 kSpritePointerWords = 2 * CustomChips::kSprites;
constexpr u32 kJumpOffset = kSpritePointerWords * 4;
constexpr u32 kViewListOffset = kJumpOffset + 4;
constexpr u32 kBlankSpriteOffset = kViewListOffset + 4;
constexpr u32 kCopperListBytes = kBlankSpriteOffset + 4;
constexpr u16 kJumpToViewList[] = {0x008A, 0x0000, 0xFFFF, 0xFFFE, 0x0000, 0x0000};
// What GfxBase says of the video standard: its DisplayFlags, the size of a
// normal display in lines and hires pixels, and a line's length in
// microseconds times 256.
constexpr u32 gb_DisplayFlags = 206;
constexpr u32 gb_NormalDisplayRows = 216;
constexpr u32 gb_NormalDisplayColumns = 218;
constexpr u32 gb_MicrosPerLine = 232;
constexpr u32 kDisplayNtsc = 0x01;
constexpr u32 kDisplayPal = 0x04;
constexpr u32 kDisplayReallyPal = 0x10;

// graphics' gated functions.
constexpr FunctionDef kOwnBlitter{graphics_lvo::OwnBlitter, "OwnBlitter",
                                  GraphicsNatives::own_blitter, 0, {}, false, 0, true};
constexpr FunctionDef kDisownBlitter{graphics_lvo::DisownBlitter, "DisownBlitter",
                                     GraphicsNatives::disown_blitter, 0, {}, false, 0, true};

constexpr char kGraphicsName[] = "graphics.library";
constexpr char kTopazName[] = "topaz.font";
// struct GfxBase (graphics/gfxbase.h): its size as of V40, the list of the
// fonts in memory, which diskfont.library's AvailFonts walks, and the font
// InitRastPort gives a RastPort.
constexpr u32 kGfxBaseSize = 0x228;
// ExecBase's IntVects entry for the blitter interrupt: INTB_BLIT.
constexpr u32 kBlitIntVector = 6;
// The Interrupt that entry holds, struct Interrupt with is_Data and
// is_Code, and its handler after it: MOVE.W #INTF_BLIT,$DFF09C ; RTS, which
// clears the request, as the blits a program queues with QBlit are done
// when it queues them.
constexpr u32 kIsData = 14;
constexpr u32 kIsCode = 18;
constexpr u32 kBlitHandlerAt = 22;
constexpr u16 kBlitHandler[] = {0x33FC, 0x0040, 0x00DF, 0xF09C, 0x4E75};
constexpr u32 kBlitInterruptBytes = kBlitHandlerAt + sizeof kBlitHandler;
// The copper list a program that takes the copper over gives back.
constexpr u32 gb_copinit = 38;

bool same_string(const char* one, const char* other) {
    for (; *one == *other; ++one, ++other) {
        if (*one == 0) {
            return true;
        }
    }
    return false;
}

// A copy of the string in exec's memory, 0 if it has none left.
u32 guest_string(Exec& exec, Bus& b, const char* text) {
    u32 bytes = 1;
    while (text[bytes - 1] != 0) {
        ++bytes;
    }
    const u32 copy = exec.alloc_mem(bytes, ndk::MEMF_PUBLIC);
    for (u32 i = 0; copy != 0 && i < bytes; ++i) {
        b.w8(copy + i, static_cast<u8>(text[i]));
    }
    return copy;
}


void bump_palette(DisplayState* display) {
    if (display != nullptr) {
        ++display->palette_gen;
    }
}

}

// WaitTOF(): waits for the next vertical blank, the start of the next
// frame of the standard the machine runs at.
void GraphicsNatives::wait_tof(void* ctx, Machine&) {
    Exec& exec = *of(ctx).exec_;
    const u64 now = exec.now_us();
    const u64 next = g_video_timing.next_frame_us(now);
    if (next > now) {
        exec.sleep_us(next - now);
    }
}

// The tick runs a big blit's rows a millisecond apart: WaitBlit looks again
// after each.
constexpr u64 kBlitWaitUs = 1000;

// WaitBlit(): sleeps while a big blit a processor started still has rows to
// run, for as long as the task may sleep.
void GraphicsNatives::wait_blit(void* ctx, Machine&) {
    Graphics& g = of(ctx);
    while (g.blitter_busy_ != nullptr && g.blitter_busy_(g.blitter_busy_ctx_) &&
           g.exec_->sleep_turn(kBlitWaitUs)) {
    }
}

// VBeamPos(): the line the beam is on.
void GraphicsNatives::v_beam_pos(void* ctx, Machine& m) {
    native::set_result(m, g_video_timing.at(of(ctx).exec_->now_us()).line);
}

// LockLayerRom(layer A5), UnlockLayerRom(layer A5) and
// AttemptLockLayerRom(layer A5): the layer's lock, which drawing into the
// layer takes and which layers.library's LockLayer takes too. A Layer
// without a semaphore for it, as a program may build one, needs none.
void GraphicsNatives::lock_layer_rom(void* ctx, Machine& m) {
    Exec& exec = *of(ctx).exec_;
    const u32 lock = m.cpu.a[5] + ndk::ly_Lock;
    if (m.cpu.a[5] != 0 && exec.lockable(lock)) {
        exec.obtain_semaphore(lock, false);
    }
}

void GraphicsNatives::unlock_layer_rom(void* ctx, Machine& m) {
    if (m.cpu.a[5] != 0) {
        of(ctx).exec_->release_semaphore(m.cpu.a[5] + ndk::ly_Lock);
    }
}

void GraphicsNatives::attempt_lock_layer_rom(void* ctx, Machine& m) {
    Exec& exec = *of(ctx).exec_;
    const u32 lock = m.cpu.a[5] + ndk::ly_Lock;
    const bool got = m.cpu.a[5] == 0 || !exec.lockable(lock) ||
                     exec.attempt_semaphore(lock, false);
    native::set_result(m, got ? 1 : 0);
}

namespace {

struct GraphicsFunction {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr GraphicsFunction kGraphicsFunctions[] = {
    {graphics_lvo::ClearScreen, GraphicsNatives::clear_screen, "ClearScreen"},
    {graphics_lvo::ClearEOL, GraphicsNatives::clear_eol, "ClearEOL"},
    {graphics_lvo::GetColorMap, GraphicsNatives::get_color_map, "GetColorMap"},
    {graphics_lvo::FreeColorMap, GraphicsNatives::free_color_map, "FreeColorMap"},
    {graphics_lvo::TextLength, GraphicsNatives::text_length, "TextLength"},
    {graphics_lvo::Text, GraphicsNatives::text, "Text"},
    {graphics_lvo::SetFont, GraphicsNatives::set_font, "SetFont"},
    {graphics_lvo::OpenFont, GraphicsNatives::open_font, "OpenFont"},
    {graphics_lvo::TextExtent, GraphicsNatives::text_extent, "TextExtent"},
    {graphics_lvo::FontExtent, GraphicsNatives::font_extent, "FontExtent"},
    {graphics_lvo::DrawEllipse, GraphicsNatives::draw_ellipse, "DrawEllipse"},
    {graphics_lvo::AreaEllipse, GraphicsNatives::area_ellipse, "AreaEllipse"},
    {graphics_lvo::AreaMove, GraphicsNatives::area_move, "AreaMove"},
    {graphics_lvo::AreaDraw, GraphicsNatives::area_draw, "AreaDraw"},
    {graphics_lvo::AreaEnd, GraphicsNatives::area_end, "AreaEnd"},
    {graphics_lvo::InitArea, GraphicsNatives::init_area, "InitArea"},
    {graphics_lvo::InitTmpRas, GraphicsNatives::init_tmp_ras, "InitTmpRas"},
    {graphics_lvo::WaitBlit, GraphicsNatives::wait_blit, "WaitBlit"},
    {graphics_lvo::OwnBlitter, GraphicsNatives::own_blitter, "OwnBlitter"},
    {graphics_lvo::DisownBlitter, GraphicsNatives::disown_blitter, "DisownBlitter"},
    {graphics_lvo::WaitTOF, GraphicsNatives::wait_tof, "WaitTOF"},
    {graphics_lvo::WaitBOVP, GraphicsNatives::wait_bovp, "WaitBOVP"},
    {graphics_lvo::LoadView, GraphicsNatives::load_view, "LoadView"},
    {graphics_lvo::GetSprite, GraphicsNatives::get_sprite, "GetSprite"},
    {graphics_lvo::FreeSprite, GraphicsNatives::free_sprite, "FreeSprite"},
    {graphics_lvo::ChangeSprite, GraphicsNatives::change_sprite, "ChangeSprite"},
    {graphics_lvo::MoveSprite, GraphicsNatives::move_sprite, "MoveSprite"},
    {graphics_lvo::InitView, GraphicsNatives::init_view, "InitView"},
    {graphics_lvo::InitVPort, GraphicsNatives::init_vport, "InitVPort"},
    {graphics_lvo::MakeVPort, GraphicsNatives::make_vport, "MakeVPort"},
    {graphics_lvo::MrgCop, GraphicsNatives::mrg_cop, "MrgCop"},
    {graphics_lvo::FreeVPortCopLists, GraphicsNatives::free_vport_cop_lists,
     "FreeVPortCopLists"},
    {graphics_lvo::FreeCprList, GraphicsNatives::free_cpr_list, "FreeCprList"},
    {graphics_lvo::ScrollVPort, GraphicsNatives::scroll_vport, "ScrollVPort"},
    {graphics_lvo::CBump, GraphicsNatives::c_bump, "CBump"},
    {graphics_lvo::CMove, GraphicsNatives::c_move, "CMove"},
    {graphics_lvo::CWait, GraphicsNatives::c_wait, "CWait"},
    {graphics_lvo::FreeCopList, GraphicsNatives::free_cop_list, "FreeCopList"},
    {graphics_lvo::UCopperListInit, GraphicsNatives::u_copper_list_init, "UCopperListInit"},
    {graphics_lvo::VBeamPos, GraphicsNatives::v_beam_pos, "VBeamPos"},
    {graphics_lvo::LockLayerRom, GraphicsNatives::lock_layer_rom, "LockLayerRom"},
    {graphics_lvo::UnlockLayerRom, GraphicsNatives::unlock_layer_rom, "UnlockLayerRom"},
    {graphics_lvo::AttemptLockLayerRom, GraphicsNatives::attempt_lock_layer_rom,
     "AttemptLockLayerRom"},
    {graphics_lvo::SyncSBitMap, GraphicsNatives::sync_sbitmap, "SyncSBitMap"},
    {graphics_lvo::CopySBitMap, GraphicsNatives::copy_sbitmap, "CopySBitMap"},
    {graphics_lvo::ScrollRasterBF, GraphicsNatives::scroll_raster_bf, "ScrollRasterBF"},
    {graphics_lvo::SetRPAttrsA, GraphicsNatives::set_rp_attrs, "SetRPAttrsA"},
    {graphics_lvo::GetRPAttrsA, GraphicsNatives::get_rp_attrs, "GetRPAttrsA"},
    {graphics_lvo::TextFit, GraphicsNatives::text_fit, "TextFit"},
    {graphics_lvo::GetAPen, GraphicsNatives::get_a_pen, "GetAPen"},
    {graphics_lvo::GetBPen, GraphicsNatives::get_b_pen, "GetBPen"},
    {graphics_lvo::GetDrMd, GraphicsNatives::get_dr_md, "GetDrMd"},
    {graphics_lvo::GetOutlinePen, GraphicsNatives::get_outline_pen, "GetOutlinePen"},
    {graphics_lvo::SetABPenDrMd, GraphicsNatives::set_ab_pen_dr_md, "SetABPenDrMd"},
    {graphics_lvo::AllocBitMap, GraphicsNatives::alloc_bitmap, "AllocBitMap"},
    {graphics_lvo::FreeBitMap, GraphicsNatives::free_bitmap, "FreeBitMap"},
    {graphics_lvo::ChangeVPBitMap, GraphicsNatives::change_vp_bitmap, "ChangeVPBitMap"},
    {graphics_lvo::AllocDBufInfo, GraphicsNatives::alloc_dbuf_info, "AllocDBufInfo"},
    {graphics_lvo::FreeDBufInfo, GraphicsNatives::free_dbuf_info, "FreeDBufInfo"},
    {graphics_lvo::GetBitMapAttr, GraphicsNatives::get_bitmap_attr, "GetBitMapAttr"},
    {graphics_lvo::SetOutlinePen, GraphicsNatives::set_outline_pen, "SetOutlinePen"},
    {graphics_lvo::SetWriteMask, GraphicsNatives::set_write_mask, "SetWriteMask"},
    {graphics_lvo::SetMaxPen, GraphicsNatives::set_max_pen, "SetMaxPen"},
    {graphics_lvo::BltBitMap, GraphicsNatives::blt_bitmap, "BltBitMap"},
    {graphics_lvo::BltBitMapRastPort, GraphicsNatives::blt_bitmap_rastport,
     "BltBitMapRastPort"},
    {graphics_lvo::BltMaskBitMapRastPort, GraphicsNatives::blt_mask_bitmap_rastport,
     "BltMaskBitMapRastPort"},
    {graphics_lvo::BitMapScale, GraphicsNatives::bitmap_scale, "BitMapScale"},
    {graphics_lvo::ScalerDiv, GraphicsNatives::scaler_div, "ScalerDiv"},
    {graphics_lvo::BltClear, GraphicsNatives::blt_clear, "BltClear"},
    {graphics_lvo::NewRegion, GraphicsNatives::new_region, "NewRegion"},
    {graphics_lvo::DisposeRegion, GraphicsNatives::dispose_region, "DisposeRegion"},
    {graphics_lvo::ClearRegion, GraphicsNatives::clear_region, "ClearRegion"},
    {graphics_lvo::OrRectRegion, GraphicsNatives::or_rect_region, "OrRectRegion"},
    {graphics_lvo::AndRectRegion, GraphicsNatives::and_rect_region, "AndRectRegion"},
    {graphics_lvo::ClearRectRegion, GraphicsNatives::clear_rect_region, "ClearRectRegion"},
    {graphics_lvo::XorRectRegion, GraphicsNatives::xor_rect_region, "XorRectRegion"},
    {graphics_lvo::OrRegionRegion, GraphicsNatives::or_region_region, "OrRegionRegion"},
    {graphics_lvo::AndRegionRegion, GraphicsNatives::and_region_region, "AndRegionRegion"},
    {graphics_lvo::CloseFont, GraphicsNatives::close_font, "CloseFont"},
    {graphics_lvo::LoadRGB4, GraphicsNatives::load_rgb4, "LoadRGB4"},
    {graphics_lvo::InitRastPort, GraphicsNatives::init_rastport, "InitRastPort"},
    {graphics_lvo::SetRast, GraphicsNatives::set_rast, "SetRast"},
    {graphics_lvo::Move, GraphicsNatives::move, "Move"},
    {graphics_lvo::Draw, GraphicsNatives::draw, "Draw"},
    {graphics_lvo::SetRGB4, GraphicsNatives::set_rgb4, "SetRGB4"},
    {graphics_lvo::RectFill, GraphicsNatives::rect_fill, "RectFill"},
    {graphics_lvo::EraseRect, GraphicsNatives::erase_rect, "EraseRect"},
    {graphics_lvo::ReadPixel, GraphicsNatives::read_pixel, "ReadPixel"},
    {graphics_lvo::WritePixel, GraphicsNatives::write_pixel, "WritePixel"},
    {graphics_lvo::Flood, GraphicsNatives::flood, "Flood"},
    {graphics_lvo::SetAPen, GraphicsNatives::set_apen, "SetAPen"},
    {graphics_lvo::SetBPen, GraphicsNatives::set_bpen, "SetBPen"},
    {graphics_lvo::SetDrMd, GraphicsNatives::set_drmd, "SetDrMd"},
    {graphics_lvo::InitBitMap, GraphicsNatives::init_bitmap, "InitBitMap"},
    {graphics_lvo::ScrollRaster, GraphicsNatives::scroll_raster, "ScrollRaster"},
    {graphics_lvo::AskFont, GraphicsNatives::ask_font, "AskFont"},
    {graphics_lvo::AddFont, GraphicsNatives::add_font, "AddFont"},
    {graphics_lvo::RemFont, GraphicsNatives::rem_font, "RemFont"},
    {graphics_lvo::AllocRaster, GraphicsNatives::alloc_raster, "AllocRaster"},
    {graphics_lvo::FreeRaster, GraphicsNatives::free_raster, "FreeRaster"},
    {graphics_lvo::GetRGB4, GraphicsNatives::get_rgb4, "GetRGB4"},
    {graphics_lvo::SetRGB32, GraphicsNatives::set_rgb32, "SetRGB32"},
    {graphics_lvo::LoadRGB32, GraphicsNatives::load_rgb32, "LoadRGB32"},
    {graphics_lvo::GetRGB32, GraphicsNatives::get_rgb32, "GetRGB32"},
    {graphics_lvo::SetRGB32CM, GraphicsNatives::set_rgb32_cm, "SetRGB32CM"},
    {graphics_lvo::SetRGB4CM, GraphicsNatives::set_rgb4_cm, "SetRGB4CM"},
    {graphics_lvo::ObtainPen, GraphicsNatives::obtain_pen, "ObtainPen"},
    {graphics_lvo::GetVPModeID, GraphicsNatives::get_vp_mode_id, "GetVPModeID"},
    {graphics_lvo::BestModeIDA, GraphicsNatives::best_mode_id, "BestModeIDA"},
    {graphics_lvo::WritePixelArray8, GraphicsNatives::write_pixel_array8, "WritePixelArray8"},
    {graphics_lvo::ReadPixelArray8, GraphicsNatives::read_pixel_array8, "ReadPixelArray8"},
    {graphics_lvo::WritePixelLine8, GraphicsNatives::write_pixel_line8, "WritePixelLine8"},
    {graphics_lvo::ReadPixelLine8, GraphicsNatives::read_pixel_line8, "ReadPixelLine8"},
    {graphics_lvo::WriteChunkyPixels, GraphicsNatives::write_chunky_pixels, "WriteChunkyPixels"},
    {graphics_lvo::PolyDraw, GraphicsNatives::poly_draw, "PolyDraw"},
    {graphics_lvo::BltTemplate, GraphicsNatives::blt_template, "BltTemplate"},
    {graphics_lvo::BltPattern, GraphicsNatives::blt_pattern, "BltPattern"},
    {graphics_lvo::ClipBlit, GraphicsNatives::clip_blit, "ClipBlit"},
    {graphics_lvo::SetChipRev, GraphicsNatives::set_chip_rev, "SetChipRev"},
    {graphics_lvo::VideoControl, GraphicsNatives::video_control, "VideoControl"},
    {graphics_lvo::OpenMonitor, GraphicsNatives::open_monitor, "OpenMonitor"},
    {graphics_lvo::CloseMonitor, GraphicsNatives::close_monitor, "CloseMonitor"},
    {graphics_lvo::FindDisplayInfo, GraphicsNatives::find_display_info, "FindDisplayInfo"},
    {graphics_lvo::NextDisplayInfo, GraphicsNatives::next_display_info, "NextDisplayInfo"},
    {graphics_lvo::AddDisplayInfoData, GraphicsNatives::set_display_info_data,
     "AddDisplayInfoData"},
    {graphics_lvo::SetDisplayInfoData, GraphicsNatives::set_display_info_data,
     "SetDisplayInfoData"},
    {graphics_lvo::GetDisplayInfoData, GraphicsNatives::get_display_info_data,
     "GetDisplayInfoData"},
    {graphics_lvo::ModeNotAvailable, GraphicsNatives::mode_not_available, "ModeNotAvailable"},
    {graphics_lvo::WeighTAMatch, GraphicsNatives::weigh_ta_match, "WeighTAMatch"},
    {graphics_lvo::AskSoftStyle, GraphicsNatives::ask_soft_style, "AskSoftStyle"},
    {graphics_lvo::SetSoftStyle, GraphicsNatives::set_soft_style, "SetSoftStyle"},
    {graphics_lvo::ExtendFont, GraphicsNatives::extend_font, "ExtendFont"},
    {graphics_lvo::StripFont, GraphicsNatives::strip_font, "StripFont"},
    {graphics_lvo::ReleasePen, GraphicsNatives::release_pen, "ReleasePen"},
    {graphics_lvo::ObtainBestPenA, GraphicsNatives::obtain_best_pen, "ObtainBestPenA"},
    {graphics_lvo::FindColor, GraphicsNatives::find_color, "FindColor"},
};

}

const u32* Graphics::palette_for(u32 colormap) {
    if (colormap == 0) {
        return nullptr;
    }
    HostPalette* free_slot = nullptr;
    for (HostPalette& palette : palettes_) {
        if (palette.colormap == colormap) {
            return palette.rgb;
        }
        if (palette.colormap == 0 && free_slot == nullptr) {
            free_slot = &palette;
        }
    }
    if (free_slot == nullptr) {
        return nullptr;
    }
    free_slot->colormap = colormap;
    sync_palette(*free_slot);
    return free_slot->rgb;
}

void Graphics::release_palette(u32 colormap) {
    for (HostPalette& palette : palettes_) {
        if (palette.colormap == colormap) {
            palette = HostPalette{};
        }
    }
}

void Graphics::sync_palette(HostPalette& palette) {
    for (u32 i = 0; i < 256; ++i) {
        u8 r = 0, g = 0, b = 0;
        palette.rgb[i] = color_of(palette.colormap, i, r, g, b)
                             ? (u32{r} << 16) | (u32{g} << 8) | b
                             : 0;
    }
}

void Graphics::palettes_changed() {
    bump_palette(display_);
    for (HostPalette& palette : palettes_) {
        if (palette.colormap != 0) {
            sync_palette(palette);
        }
    }
}

u32 Graphics::alloc_video_memory(u32 bytes, gfx::VramHeap::Kind kind) {
    if (bytes == 0 || video_memory_.alloc == nullptr) {
        return 0;
    }
    const u32 address = video_memory_.alloc(video_memory_.ctx, bytes, kind);
    if (address == 0) {
        if (!video_full_logged_) {
            video_full_logged_ = true;
            LogLine().text("vram: full, bitmap in fast memory").send();
        }
        return 0;
    }
    // A bitmap's pixels start clear, as MEMF_CLEAR left them.
    __builtin_memset(machine_->mem.base + address, 0, bytes);
    return address;
}

bool Graphics::free_video_memory(u32 address) {
    if (video_memory_.free == nullptr || !in_video_memory(address)) {
        return false;
    }
    video_memory_.free(video_memory_.ctx, address);
    return true;
}

void Graphics::publish_video_standard() {
    if (machine_ == nullptr || base_ == 0) {
        return;
    }
    Bus b(*machine_);
    const bool pal = g_video_timing.standard() == VideoStandard::Pal;
    const StandardTiming& t = timing_of(g_video_timing.standard());
    // The length of an average line: a pair of lines over two.
    const u64 micros = (static_cast<u64>(t.line_pair_clocks) * 1000000 * 256 / 2 +
                        t.colour_clock_hz / 2) /
                       t.colour_clock_hz;
    b.w16(base_ + gb_DisplayFlags, pal ? kDisplayPal | kDisplayReallyPal : kDisplayNtsc);
    b.w16(base_ + gb_NormalDisplayRows, pal ? 256 : 200);
    b.w16(base_ + gb_NormalDisplayColumns, 640);
    b.w16(base_ + gb_MicrosPerLine, static_cast<u32>(micros));
}

void Graphics::count_frame() {
    if (machine_ != nullptr && base_ != 0) {
        Bus b(*machine_);
        b.w32(base_ + gb_VBCounter, static_cast<u32>(g_video_timing.at(exec_->now_us()).frames));
    }
}

void Graphics::set_chip_rev_bits(u8 bits) {
    chip_rev_bits_ = bits;
    if (machine_ != nullptr && base_ != 0) {
        Bus b(*machine_);
        b.w8(base_ + gb_ChipRevBits0, bits);
        b.w8(base_ + gb_MemType, chip_memory_type(bits));
    }
}

bool Graphics::init(Machine& m, Exec& exec, DisplayState& display) {
    machine_ = &m;
    deep_bitmaps_ = DeepBitmaps{};
    for (HostPalette& palette : palettes_) {
        palette = HostPalette{};
    }
    raster::set_deep_lookup(&deep_bitmaps_);
    exec_ = &exec;
    display_ = &display;
    video_memory_ = gfx::VideoMemory{};
    video_full_logged_ = false;
    base_ = 0;
    copinit_ = 0;
    topaz_ = 0;
    topaz_name_ = 0;
    topaz_attr_ = 0;
    vp_mode_ids_.clear();
    cop_lists_.clear();
    cpr_lists_.clear();
    retired_lists_.clear();
    user_cop_blocks_.clear();
    shown_list_ = 0;
    system_view_ = 0;
    bitmap_locks_.clear();
    frame_reply_count_ = 0;
    vp_bitmap_shown_ = nullptr;
    vp_bitmap_shown_ctx_ = nullptr;
    screens_merged_ = nullptr;
    screens_merged_ctx_ = nullptr;
    own_view_shown_ = nullptr;
    own_view_shown_ctx_ = nullptr;
    for (NativeVector& v : vectors_) {
        v = NativeVector{nullptr, nullptr};
    }
    for (FunctionSlot& s : slots_) {
        s = FunctionSlot{};
    }
    for (const GraphicsFunction& f : kGraphicsFunctions) {
        vectors_[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }

    const u32 base = exec.make_native_library(kGraphicsName, kHombreLibVersion, vectors_, kVectors,
                                              this, kGfxBaseSize, slots_);
    const u32 attr = exec.alloc_mem(ndk::TextAttr_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 copinit = exec.alloc_mem(kCopperListBytes, ndk::MEMF_CHIP);
    const u32 blit_interrupt =
        exec.alloc_mem(kBlitInterruptBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (base == 0 || attr == 0 || copinit == 0 || blit_interrupt == 0) {
        return false;
    }
    base_ = base;
    copinit_ = copinit;
    if (!exec.add_timer_hook(TimerHook{&Graphics::expire_replies, &Graphics::has_replies, this,
                                       &Graphics::next_reply_us}) ||
        !exec.add_timer_drop_hook(&Graphics::drop_replies, this) ||
        !exec.add_program_end_hook(&Graphics::view_program_ended, this)) {
        return false;
    }
    Bus b(m);
    const u32 blank = copinit + kBlankSpriteOffset;
    for (u32 i = 0; i < kSpritePointerWords; ++i) {
        b.w16(copinit + i * 4, static_cast<u16>(CustomChips::SPR0PTH + i * 2));
        b.w16(copinit + i * 4 + 2, static_cast<u16>((i & 1) != 0 ? blank : blank >> 16));
    }
    std::fill(std::begin(sprite_data_), std::end(sprite_data_), 0u);
    b.w8(base + gb_SpriteReserved, 1u << kPointerSprite);
    for (u32 i = 0; i < sizeof kJumpToViewList / sizeof kJumpToViewList[0]; ++i) {
        b.w16(copinit + kJumpOffset + i * 2, kJumpToViewList[i]);
    }
    b.w32(base + gb_copinit, copinit);
    b.w32(base + gb_LOFlist, copinit + kViewListOffset);
    b.w32(base + gb_SHFlist, copinit + kViewListOffset);
    b.w16(base + gb_Modes, 0);
    b.w8(base + gb_ChipRevBits0, chip_rev_bits_);
    b.w8(base + gb_MemType, chip_memory_type(chip_rev_bits_));
    // The blitter interrupt is graphics': its data is GfxBase, where a
    // program that takes the machine over reads it, and SetIntVector gives
    // its Interrupt to the program that replaces it.
    b.w8(blit_interrupt + ndk::LN_TYPE, ndk::NT_INTERRUPT);
    b.w32(blit_interrupt + ndk::LN_NAME, b.r32(base + ndk::LN_NAME));
    b.w32(blit_interrupt + kIsData, base);
    b.w32(blit_interrupt + kIsCode, blit_interrupt + kBlitHandlerAt);
    for (u32 i = 0; i < sizeof kBlitHandler / sizeof kBlitHandler[0]; ++i) {
        b.w16(blit_interrupt + kBlitHandlerAt + i * 2, kBlitHandler[i]);
    }
    const u32 blit_vector = exec.exec_base() + ndk::IntVects + kBlitIntVector * ndk::IV_SIZE;
    b.w32(blit_vector, base);
    b.w32(blit_vector + 4, blit_interrupt + kBlitHandlerAt);
    b.w32(blit_vector + 8, blit_interrupt);
    const u32 fonts = base + gb_TextFonts;
    b.w32(fonts + ndk::LH_HEAD, fonts + ndk::LH_TAIL);
    b.w32(fonts + ndk::LH_TAIL, 0);
    b.w32(fonts + ndk::LH_TAILPRED, fonts + ndk::LH_HEAD);
    b.w8(fonts + ndk::LH_TYPE, kNtFont);
    // A font a program adds stays when the program is ended.
    exec.add_kept_list(fonts, false);

    // The fonts in memory: topaz 8, drawn from the built-in glyphs, topaz 9,
    // then the other fonts kept in the ROM.
    RomFont topaz{};
    topaz.name = kTopazName;
    topaz.y_size = raster::kBuiltinSize;
    topaz.x_size = raster::kBuiltinSize;
    topaz.baseline = raster::kBuiltinBaseline;
    topaz.bold_smear = 1;
    topaz.lo_char = raster::kBuiltinLoChar;
    topaz.hi_char = raster::kBuiltinHiChar;
    topaz.modulo = raster::kBuiltinModulo;
    topaz.data = raster::kBuiltinTables.data;
    topaz_name_ = guest_string(exec, b, kTopazName);
    topaz_ = topaz_name_ != 0 ? add_rom_font(b, topaz, topaz_name_) : 0;
    if (topaz_ == 0 || add_rom_font(b, topaz_9(), topaz_name_) == 0) {
        return false;
    }
    b.w32(attr + ndk::ta_Name, topaz_name_);
    b.w16(attr + ndk::ta_YSize, raster::kBuiltinSize);
    topaz_attr_ = attr;
    // The default font holds a reference of its own, given back when
    // another font takes its place.
    b.w32(base + gb_DefaultFont, topaz_);
    acquire_font(b, topaz_);
    publish_video_standard();

    const char* named = nullptr;
    u32 name = 0;
    RomFont font{};
    for (u32 i = 0; rom_font(i, font); ++i) {
        if (named == nullptr || !same_string(named, font.name)) {
            named = font.name;
            name = guest_string(exec, b, named);
        }
        if (name == 0 || add_rom_font(b, font, name) == 0) {
            return false;
        }
    }
    return b.ok();
}

void Graphics::own_blitter() {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::OwnBlitter)];
    if (exec_ != nullptr && exec_->patched(s)) {
        exec_->call_patched(s, kOwnBlitter, base_, args_of<kOwnBlitter>());
    }
}

void Graphics::disown_blitter() {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::DisownBlitter)];
    if (exec_ != nullptr && exec_->patched(s)) {
        exec_->call_patched(s, kDisownBlitter, base_, args_of<kDisownBlitter>());
    }
}

u32 Graphics::system_blank_sprite() const {
    return copinit_ == 0 ? 0 : copinit_ + kBlankSpriteOffset;
}

u32 Graphics::system_view_list() const {
    return copinit_ == 0 ? 0 : copinit_ + kViewListOffset;
}

}
