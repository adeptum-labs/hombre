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

#include "../../hardware/custom_chips.hpp"
#include "../../hardware/video_timing.hpp"

#include <algorithm>
#include <vector>

namespace hombre {

using namespace graphics_detail;

// A View shows its ViewPorts one below the other, each with its own mode,
// palette and part of a bitmap. MakeVPort writes the copper instructions of
// one ViewPort, with lines counted from its top, into its DspIns; MrgCop
// puts those of all the View's ViewPorts together, from the top of the
// display down, into the list the copper runs; LoadView shows that list.
//
// A ViewPort's instructions begin with moves that load its registers while
// no plane is fetched. Its planes then go on at its first line and off
// after its last. The moves take a line or more, so a ViewPort that follows
// closely on another ends that one those few lines early.

namespace {

constexpr u32 kModeLace = 0x0004;
constexpr u32 kModeSuperHires = 0x0020;
constexpr u32 kModePf2Priority = 0x0040;
constexpr u32 kModeExtraHalfBrite = 0x0080;
constexpr u32 kModeDualPlayfield = 0x0400;
constexpr u32 kModeHam = 0x0800;
constexpr u32 kModeHide = 0x2000;
constexpr u32 kModeHires = 0x8000;

// What MakeVPort and MrgCop return (graphics/view.h).
constexpr u32 kMvpOk = 0;
constexpr u32 kMvpNoDspIns = 3;
constexpr u32 kMvpNoDisplay = 4;
constexpr u32 kMcopOk = 0;
constexpr u32 kMcopNoMem = 1;
constexpr u32 kMcopNop = 2;

// GfxBase's ChipRevBits0: Agnus and Denise of the ECS, and Lisa.
constexpr u32 kEcsBits = 0x3;
constexpr u32 kLisaBit = 0x8;

constexpr u32 kDefaultDx = 0x81;
constexpr u32 kDefaultDy = 0x2C;
constexpr u32 kDefaultPriorities = 0x24;

// The topmost line a ViewPort may start at: the lines above it leave the
// copper time to load a palette of 256 colours. And a PAL frame's lines.
constexpr i32 kTopLine = 20;
constexpr i32 kFrameLines = 312;
// The low resolution position a line ends at.
constexpr i32 kLineEnd = 0x1C7;
constexpr i32 kFirstFetch = 0x18;
constexpr i32 kLastFetch = 0xD8;
// The moves the copper surely makes in a line without plane fetches: it
// has 227 colour clocks and a move takes four.
constexpr u32 kMovesPerLine = 50;

constexpr u32 kPlanesOff = 0x0200;  // BPLCON0's COLOR alone
constexpr u32 kFieldMark = 0x1FE;   // the distance between a laced line's rows
constexpr u32 kBankColours = 32;
constexpr u32 kCon3 = 0x0C00;       // BPLCON3 as at reset: PF2OF 8 entries
constexpr u32 kPf2Offsets[] = {0, 2, 4, 8, 16, 32, 64, 128};  // PF2OF's
constexpr u32 kCon3Low = 0x0200;    // LOCT: the low halves of the colours
constexpr u32 kKillEhb = 0x0200;
constexpr i32 kEndLine = 10000;     // the wait that ends a CopList
constexpr u32 kMostInstructions = 32767;  // of a cprlist
constexpr i32 kAutoTop = 0x7FFFFFFF;      // build_vport_at takes ViewPort's top
// The frames after which the copper has surely left a list it is no longer
// pointed at: it takes the new one as the next frame begins, and runs a
// little behind the clock.
constexpr u64 kRetiredFrames = 2;

i32 sword(Bus& b, u32 addr) {
    return static_cast<i16>(b.r16(addr));
}

// A CopIns as MakeVPort writes it.
struct Instruction {
    u16 code;
    u16 first;
    u16 second;
};

// Takes the entries that are gone out of a table of lists.
template <typename Table, typename Gone>
void drop(Table& table, const Gone& gone) {
    for (u32 i = table.size(); i-- > 0;) {
        if (gone(table[i])) {
            table.erase(i);
        }
    }
}

template <typename Table>
void drop_address(Table& table, u32 address) {
    drop(table, [address](const auto& list) { return list.address == address; });
}

// Where the copper waits, a line and a horizontal position in it.
constexpr i32 beam_at(i32 line, u32 h = 0) {
    return line * 256 + static_cast<i32>(h & 0xFE);
}

// Ahead of the first ViewPort's registers, which load as the frame begins.
constexpr i32 kFrameStart = -1;

// A move of a user copper list, as the copper takes it, and its place.
struct UserMove {
    i32 beam;
    u32 order;
    u32 move;
};

// Adds the moves of the user copper list of a ViewPort whose top is at the
// line view_top. As on AmigaOS the ViewPorts below do not end the list, a
// wait for a line already past is no wait, and what comes more than two
// lines above the display's first ViewPort is under the registers that
// ViewPort loads. False when there is no memory for them.
bool place_user_moves(Bus& b, u32 vp, i32 view_top, i32 display_top,
                      const NothrowArray<UserCopIns>& list,
                      NothrowArray<UserMove>& out) {
    const u32 map = b.r32(vp + ndk::vp_ColorMap);
    const bool clip =
        map != 0 && (b.r8(map + ndk::cm_Flags) & ndk::USER_COPPER_CLIP) != 0;
    const bool lace = (b.r16(vp + ndk::vp_Modes) & kModeLace) != 0;
    const i32 height = sword(b, vp + ndk::vp_DHeight);
    i32 beam = kFrameStart;
    for (const UserCopIns& ins : list) {
        if (!ins.wait) {
            const u32 reg = ins.first & 0x1FEu;
            const u32 data = reg == kFieldMark ? 0u : u32{ins.second};
            if (out.size() >= kMostInstructions ||
                !out.push_back(UserMove{beam, out.size(), reg << 16 | data})) {
                return false;
            }
            continue;
        }
        const i32 row = static_cast<i16>(ins.first);
        if (row >= kEndLine || (clip && row >= height)) {
            break;
        }
        const i32 line = std::min(view_top + (lace ? (row + 1) >> 1 : row), kFrameLines - 1);
        if (line >= display_top - 2) {
            beam = std::max(beam, beam_at(line, ins.second));
        }
    }
    return true;
}

struct Builder {
    std::vector<Instruction> list;
    void move(u32 reg, u32 value) {
        list.push_back(Instruction{ndk::COPPER_MOVE, static_cast<u16>(reg),
                                   static_cast<u16>(value)});
    }
    void wait(i32 line) {
        list.push_back(Instruction{ndk::COPPER_WAIT, static_cast<u16>(line), 0});
    }
};

// FMODE's fetch width, 0 to 2, that fetches depth planes at resolution res
// (0 low, 1 high, 2 super high), -1 when none does.
i32 fetch_width(u32 depth, u32 res, bool aga) {
    if (!aga) {
        const u32 most = res == 0 ? 6 : res == 1 ? 4 : 0;
        return depth <= most ? 0 : -1;
    }
    for (u32 f = 0; f <= 2; ++f) {
        if (depth <= (res <= f ? 8u : 8u >> (res - f))) {
            return static_cast<i32>(f);
        }
    }
    return -1;
}

// The fetch that shows a bitmap's pixels from scroll on, both in low
// resolution pixels, from position left for width.
struct Fetch {
    u32 start;    // DDFSTRT
    u32 stop;     // DDFSTOP
    u32 delay;    // for BPLCON1
    i32 base;     // the first fetched pixel, in low resolution pixels
    u32 words;    // fetched per plane and line
    i32 left;     // the first position with pixels to show
};

Fetch fetch_for(i32 left, i32 width, i32 scroll, u32 res, u32 f) {
    // The colour clocks between two fetches of a plane, which for the modes
    // fetch_width picks never pass 8, and the pixels a fetch brings.
    const i32 cycle = static_cast<i32>((8u >> res) << f);
    const i32 quantum = cycle * 2;
    // The first pixel fetched shows at 2 * DDFSTRT + 2 * cycle + 1.
    i32 start = (left - quantum - 1) / 2 / cycle * cycle;
    i32 ahead = left - (2 * start + quantum + 1);
    const i32 from = scroll - ahead;
    i32 base = (from + quantum - 1) & ~(quantum - 1);
    const i32 delay = base - from;
    if (base > scroll) {
        start -= cycle;
        base -= quantum;
    }
    const i32 end = scroll + width;
    while (start < kFirstFetch) {
        start += cycle;
        base += quantum;
    }
    const i32 units_wide = 16;  // low resolution pixels per 8 colour clocks
    i32 units = (end - base + units_wide - 1) / units_wide;
    const i32 most = (kLastFetch - start) / 8 + 1;
    units = std::clamp(units, 1, most);
    Fetch out{};
    out.start = static_cast<u32>(start);
    out.stop = static_cast<u32>(start + (units - 1) * 8);
    out.delay = static_cast<u32>(delay);
    out.base = base;
    out.words = static_cast<u32>(units) * ((8u / static_cast<u32>(cycle)) << f);
    out.left = std::max(left, 2 * start + quantum + 1 + delay);
    return out;
}

}

// InitView(view A1): a View with nothing in it, at the usual place.
void GraphicsNatives::init_view(void*, Machine& m) {
    const u32 view = m.cpu.a[1];
    if (view == 0) {
        return;
    }
    Bus b(m);
    for (u32 i = 0; i < ndk::View_SIZEOF; i += 2) {
        b.w16(view + i, 0);
    }
    b.w16(view + ndk::v_DyOffset, kDefaultDy);
    b.w16(view + ndk::v_DxOffset, kDefaultDx);
}

// InitVPort(vp A0): an empty ViewPort, with the usual sprite priorities.
void GraphicsNatives::init_vport(void*, Machine& m) {
    const u32 vp = m.cpu.a[0];
    if (vp == 0) {
        return;
    }
    Bus b(m);
    for (u32 i = 0; i < ndk::ViewPort_SIZEOF; i += 2) {
        b.w16(vp + i, 0);
    }
    b.w8(vp + ndk::vp_SpritePriorities, kDefaultPriorities);
}

// MakeVPort(view A0, vp A1)
void GraphicsNatives::make_vport(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).make_vport_body(m.cpu.a[0], m.cpu.a[1]));
}

// MrgCop(view A1)
void GraphicsNatives::mrg_cop(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).mrg_cop_body(m.cpu.a[1]));
}

// ScrollVPort(vp A0)
void GraphicsNatives::scroll_vport(void* ctx, Machine& m) {
    of(ctx).scroll_vport_body(m.cpu.a[0]);
}

// FreeVPortCopLists(vp A0): the lists MakeVPort made for the ViewPort.
void GraphicsNatives::free_vport_cop_lists(void* ctx, Machine& m) {
    of(ctx).free_vport_cop_lists(m.cpu.a[0]);
}

// FreeCprList(cprlist A0): a list MrgCop made.
void GraphicsNatives::free_cpr_list(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    g.free_retired_lists();
    g.free_cpr_list_body(m.cpu.a[0]);
}

Graphics::CopList* Graphics::cop_list(u32 address) {
    for (CopList& list : cop_lists_) {
        if (list.address == address) {
            return &list;
        }
    }
    return nullptr;
}

Graphics::CprList* Graphics::cpr_list(u32 address) {
    for (CprList& list : cpr_lists_) {
        if (list.address == address) {
            return &list;
        }
    }
    return nullptr;
}

// A list leaves the records before it is freed: freeing may run patched
// guest code, which must not find it there.
void Graphics::free_cop_list(u32 address) {
    const CopList* list = address != 0 ? cop_list(address) : nullptr;
    if (list == nullptr) {
        return;
    }
    const u32 bytes = ndk::CopList_SIZEOF + list->capacity * ndk::CopIns_SIZEOF;
    drop_address(cop_lists_, address);
    exec_->free_mem(address, bytes);
}

void Graphics::free_cpr_list_body(u32 address) {
    const CprList* record = address != 0 ? cpr_list(address) : nullptr;
    if (record == nullptr) {
        return;
    }
    const CprList list = *record;
    if (screens_list_.address == address) {
        screens_list_ = CprList{};
    }
    // The copper must not run memory that is no longer the list's.
    if (list.start == shown_list_) {
        show_system_view();
    }
    forget_merged(address);
    drop_address(cpr_lists_, address);
    free_list_memory(list);
}

void Graphics::free_list_memory(const CprList& list) {
    exec_->free_mem(list.start, list.capacity * 4);
    exec_->free_mem(list.address, ndk::cprlist_SIZEOF);
}

// Lets go of a list the copper was just pointed away from: its memory is
// freed by one of the calls that come once the copper has left it. Without
// a clock no copper runs.
void Graphics::retire_cpr_list(u32 address) {
    const CprList list = *cpr_list(address);
    const u64 now = exec_->now_us();
    if (now == 0 ||
        !retired_lists_.push_back(RetiredList{list, g_video_timing.at(now).frames})) {
        free_cpr_list_body(address);
        return;
    }
    forget_merged(address);
    drop_address(cpr_lists_, address);
}

void Graphics::free_retired_lists() {
    while (!retired_lists_.empty() &&
           g_video_timing.at(exec_->now_us()).frames >= retired_lists_[0].frame + kRetiredFrames) {
        const CprList list = retired_lists_[0].list;
        retired_lists_.erase(0);
        free_list_memory(list);
    }
}

// No ViewPort's colours are in the list at address any more.
void Graphics::forget_merged(u32 address) {
    for (CopList& list : cop_lists_) {
        if (list.merged == address) {
            list.merged = 0;
        }
    }
}

// What an ended program built goes with its memory.
void Graphics::view_program_ended(void* ctx, u32 program) {
    Graphics& g = *static_cast<Graphics*>(ctx);
    const auto gone = [&g, program](const auto& list) {
        return g.exec_->program_holds(program, list.address);
    };
    for (const CprList& list : g.cpr_lists_) {
        if (gone(list)) {
            if (list.start == g.shown_list_) {
                g.show_system_view();
            }
            g.forget_merged(list.address);
        }
    }
    if (g.program_list_shown()) {
        u32 list = 0;
        if (g.machine_->mem.read32(g.base_ + gb_LOFlist, list) &&
            g.exec_->program_holds(program, list)) {
            g.show_system_view();
        }
    }
    g.drop_sprites_of(program);
    drop(g.cpr_lists_, gone);
    drop(g.cop_lists_, gone);
    drop(g.retired_lists_, [&gone](const RetiredList& retired) { return gone(retired.list); });
    drop(g.user_cop_blocks_, gone);
}

// body of: MakeVPort make_vport
u32 Graphics::make_vport_body(u32 view, u32 vp) {
    if (view == 0 || vp == 0 || exec_ == nullptr) {
        return kMvpNoDisplay;
    }
    free_retired_lists();
    Bus b(*machine_);
    const u32 ras_info = b.r32(vp + ndk::vp_RasInfo);
    const u32 bitmap = ras_info != 0 ? b.r32(ras_info + ndk::ri_BitMap) : 0;
    if (!b.ok() || bitmap == 0) {
        return kMvpNoDisplay;
    }
    // A screen's ViewPort needs no copper list: the display shows the
    // bitmap it now has.
    if (vp_bitmap_shown_ != nullptr && vp_bitmap_shown_(vp_bitmap_shown_ctx_, vp, bitmap)) {
        return kMvpOk;
    }
    const i32 height = sword(b, vp + ndk::vp_DHeight);
    return build_vport(view, vp, static_cast<u32>(std::max(height, 0)));
}

// Builds the CopList of one ViewPort, showing rows of its view from its
// top. A screen's list is system memory; an own View's belongs to the
// program that made it.
u32 Graphics::build_vport(u32 view, u32 vp, u32 rows) {
    return build_vport_at(view, vp, rows, kAutoTop);
}

// kept names the colour bases to show instead of the ColorMap's.
u32 Graphics::build_vport_at(u32 view, u32 vp, u32 rows, i32 top, const PlayfieldBases* kept) {
    if (view == 0 || vp == 0 || exec_ == nullptr) {
        return kMvpNoDisplay;
    }
    free_retired_lists();
    Bus b(*machine_);
    // The screens' lists are made whoever runs: what a screen's program left
    // in its ViewPort must not end another's run.
    if (view == system_view_) {
        b.leave_run();
    }
    const u32 ras_info = b.r32(vp + ndk::vp_RasInfo);
    const u32 bitmap = ras_info != 0 ? b.r32(ras_info + ndk::ri_BitMap) : 0;
    if (!b.ok() || bitmap == 0) {
        return kMvpNoDisplay;
    }

    const bool aga = (chip_rev_bits_ & kLisaBit) != 0;
    const bool ecs = (chip_rev_bits_ & kEcsBits) == kEcsBits;
    const u32 modes = b.r16(vp + ndk::vp_Modes);
    const bool dual_modes = (modes & kModeDualPlayfield) != 0;
    const u32 next_ras = dual_modes ? b.r32(ras_info + ndk::ri_Next) : 0;
    const u32 bitmap2 = next_ras != 0 ? b.r32(next_ras + ndk::ri_BitMap) : 0;
    const bool dual = next_ras != 0 && bitmap2 != 0;
    const u32 res = (modes & kModeSuperHires) != 0 ? 2 : (modes & kModeHires) != 0 ? 1 : 0;
    const u32 depth = b.r8(bitmap + ndk::bm_Depth);
    const u32 depth2 = dual ? b.r8(bitmap2 + ndk::bm_Depth) : 0;
    const u32 planes = dual ? depth + depth2 : depth;
    const i32 f = fetch_width(planes, res, aga);
    if (!b.ok() || f < 0 || depth == 0 || deep(bitmap) != nullptr ||
        (dual && (depth2 == 0 || deep(bitmap2) != nullptr ||
                  (depth2 != depth && depth2 + 1 != depth) ||
                  fetch_width(depth, res, aga) < 0 || fetch_width(depth2, res, aga) < 0))) {
        return kMvpNoDisplay;
    }

    // Every frame is a long one, so a laced ViewPort's line holds two rows:
    // the mark given the copper in the unused register 0x1FE before a
    // playfield's plane pointers is its bitmap's bytes_per_row, the distance
    // from each even row to its odd one, and the mark after the pointers
    // sets it back to 0.
    const bool lace = (modes & kModeLace) != 0;
    const i32 step = lace ? 2 : 1;
    const i32 scale = 1 << res;
    const i32 natural_top =
        sword(b, view + ndk::v_DyOffset) + sword(b, vp + ndk::vp_DyOffset) / step;
    if (top == kAutoTop) {
        top = natural_top;
    }
    const i32 height = (static_cast<i32>(rows) + step - 1) / step;
    const i32 left = sword(b, view + ndk::v_DxOffset) + sword(b, vp + ndk::vp_DxOffset) / scale;
    const i32 width = (sword(b, vp + ndk::vp_DWidth) + scale - 1) / scale;
    const i32 first = std::max(top, kTopLine);
    const i32 stop = std::min(top + height, kFrameLines);
    const i32 right = std::min(left + width, kLineEnd);
    const i32 shown_left = std::max(left, 1);

    Builder out;
    u32 colours = 0;
    u32 colours_at = 0;
    PlayfieldBases bases{};
    if ((modes & kModeHide) == 0 && first < stop && shown_left < right) {
        const i32 scroll_x = (sword(b, ras_info + ndk::ri_RxOffset) >> res) + shown_left - left;
        const i32 scroll_x2 =
            dual ? (sword(b, next_ras + ndk::ri_RxOffset) >> res) + shown_left - left : 0;
        const i32 row = sword(b, ras_info + ndk::ri_RyOffset) + (first - top) * step;
        const i32 row2 =
            dual ? sword(b, next_ras + ndk::ri_RyOffset) + (first - top) * step : 0;
        const i32 bytes_per_row = b.r16(bitmap + ndk::bm_BytesPerRow);
        const i32 bytes_per_row2 = dual ? b.r16(bitmap2 + ndk::bm_BytesPerRow) : 0;
        Fetch pf1 = fetch_for(shown_left, right - shown_left, scroll_x, res,
                              static_cast<u32>(f));
        Fetch pf2{};
        u32 ddf_start = pf1.start;
        u32 ddf_stop = pf1.stop;
        u32 words = pf1.words;
        i32 fetch_left = pf1.left;
        if (dual) {
            pf2 = fetch_for(shown_left, right - shown_left, scroll_x2, res,
                            static_cast<u32>(f));
            ddf_start = std::min(pf1.start, pf2.start);
            const u32 cycle = (8u >> res) << static_cast<u32>(f);
            const u32 words_per_unit = (8u / cycle) << static_cast<u32>(f);
            const auto align_start = [&](Fetch& fetch) {
                if (fetch.start > ddf_start) {
                    const u32 cycles = (fetch.start - ddf_start) / cycle;
                    fetch.base -= 2 * static_cast<i32>(fetch.start - ddf_start);
                    fetch.words += cycles * words_per_unit;
                }
            };
            align_start(pf1);
            align_start(pf2);
            words = std::max(pf1.words, pf2.words);
            ddf_stop = ddf_start + (words / words_per_unit - 1) * 8;
            // Before its first pixel a playfield lets the other one show.
            fetch_left = std::min(pf1.left, pf2.left);
        }
        const u32 align = (2u << f) - 1;
        const i32 modulo = bytes_per_row * step - static_cast<i32>(words) * 2;
        const i32 modulo2 = dual ? bytes_per_row2 * step - static_cast<i32>(words) * 2 : 0;
        if ((static_cast<u32>(modulo) & align) != 0 ||
            (dual && (static_cast<u32>(modulo2) & align) != 0)) {
            return kMvpNoDisplay;
        }
        const auto emit_planes = [&](u32 at_bitmap, u32 count, const Fetch& fetch,
                                     i32 plane_row, i32 bytes_row, u32 first_reg,
                                     u32 reg_step) {
            for (u32 plane = 0; plane < count; ++plane) {
                const u32 data = native::guest_address(
                    *machine_, b.r32(at_bitmap + ndk::bm_Planes + plane * 4));
                if (!b.ok() || data == 0 || data >= m68k::kChipBytes || (data & align) != 0) {
                    return false;
                }
                const u32 at = data + static_cast<u32>(plane_row * bytes_row +
                                                       fetch.base * scale / 8);
                const u32 reg = first_reg + plane * reg_step;
                out.move(reg, at >> 16);
                out.move(reg + 2, at);
            }
            return true;
        };

        out.move(CustomChips::BPLCON0, kPlanesOff);
        if (dual) {
            if (lace) {
                out.move(kFieldMark, static_cast<u32>(bytes_per_row));
            }
            if (!emit_planes(bitmap, depth, pf1, row, bytes_per_row, CustomChips::BPL1PTH, 8)) {
                return kMvpNoDisplay;
            }
            if (lace) {
                out.move(kFieldMark, static_cast<u32>(bytes_per_row2));
            }
            if (!emit_planes(bitmap2, depth2, pf2, row2, bytes_per_row2,
                             CustomChips::BPL1PTH + 4, 8)) {
                return kMvpNoDisplay;
            }
            if (lace) {
                out.move(kFieldMark, 0);
            }
        } else {
            if (lace) {
                out.move(kFieldMark, static_cast<u32>(bytes_per_row));
            }
            if (!emit_planes(bitmap, depth, pf1, row, bytes_per_row, CustomChips::BPL1PTH, 4)) {
                return kMvpNoDisplay;
            }
            if (lace) {
                out.move(kFieldMark, 0);
            }
        }

        // The planes go on and off at the first and the last line, so the
        // window's lines need only hold those: DIWSTRT alone reaches line
        // 255, and the original chips' DIWSTOP no line above 128.
        const u32 window_top = static_cast<u32>(std::min(first, 255));
        const u32 window_stop = static_cast<u32>(ecs ? stop : std::max(stop, 128));
        const u32 window_left = static_cast<u32>(fetch_left);
        const u32 window_right = static_cast<u32>(ecs ? right : std::max(right, 256));
        out.move(CustomChips::DIWSTRT, window_top << 8 | (window_left & 0xFF));
        out.move(CustomChips::DIWSTOP, (window_stop & 0xFF) << 8 | (window_right & 0xFF));
        if (ecs) {
            out.move(CustomChips::DIWHIGH, (window_right >> 8) << 13 | (window_stop >> 8) << 8 |
                                               (window_left >> 8) << 5);
        }
        out.move(CustomChips::DDFSTRT, ddf_start);
        out.move(CustomChips::DDFSTOP, ddf_stop);
        out.move(CustomChips::BPL1MOD, static_cast<u32>(modulo));
        out.move(CustomChips::BPL2MOD, static_cast<u32>(dual ? modulo2 : modulo));
        out.move(CustomChips::BPLCON1,
                 dual ? (pf2.delay << 4 | pf1.delay) : (pf1.delay << 4 | pf1.delay));

        const u32 map = b.r32(vp + ndk::vp_ColorMap);
        const ColorMapTables t = colormap_tables(b, map);
        bases = kept != nullptr ? *kept : playfield_bases(b, map);
        const bool ham = !dual && (modes & kModeHam) != 0;
        // Six planes are extra half bright when the mode says so or there
        // are not colours for all 64 values.
        const bool full64 = !dual && aga && depth == 6 && !ham &&
                            (modes & kModeExtraHalfBrite) == 0 && t.limit > kBankColours;
        colours = !dual && aga && (depth > 6 || full64) ? 1u << depth : kBankColours;
        // VideoControl's colour bases: playfield 1's as BPLAM, which also
        // XORs playfield 2's values, playfield 2's as the nearest PF2OF not
        // above it, and the sprites' as BPLCON4's ESPRM and OSPRM, banks of
        // 16 colours. Extra half bright and hold-and-modify pixels of six
        // planes or fewer pick from the first colours whatever the base.
        u32 bplam = 0;
        u32 con3 = kCon3;
        u32 sprite_even = 0;
        u32 sprite_odd = 0;
        if (aga) {
            bplam = bases.first & 0xFF;
            sprite_even = (bases.sprite_even >> 4) & 0xF;
            sprite_odd = (bases.sprite_odd >> 4) & 0xF;
            u32 code = 0;
            while (code + 1 < std::size(kPf2Offsets) && kPf2Offsets[code + 1] <= bases.second) {
                ++code;
            }
            con3 = code << 10;
            const bool first_bank = !dual && depth <= 6 && (ham || (depth == 6 && !full64));
            u32 highest = std::max(sprite_even * 16 + 15, sprite_odd * 16 + 15);
            for (u32 value = 1; !first_bank && bplam != 0 && value < (1u << depth); ++value) {
                highest = std::max(highest, value ^ bplam);
            }
            for (u32 value = 1; dual && value < (1u << depth2); ++value) {
                highest = std::max(highest, ((value + kPf2Offsets[code]) & 0xFF) ^ bplam);
            }
            colours = std::max(colours, (highest / kBankColours + 1) * kBankColours);
        }
        if (t.ok) {
            colours = std::min(colours, t.limit);
        }
        out.move(CustomChips::BPLCON2,
                 b.r8(vp + ndk::vp_SpritePriorities) | (full64 ? kKillEhb : 0) |
                     (dual ? (modes & kModePf2Priority) : 0u));
        if (aga) {
            out.move(CustomChips::FMODE, f == 2 ? 3 : static_cast<u32>(f));
            out.move(CustomChips::BPLCON4, bplam << 8 | sprite_even << 4 | sprite_odd);
        }
        colours_at = static_cast<u32>(out.list.size());
        for (u32 bank = 0; bank < colours; bank += kBankColours) {
            const u32 count = std::min(colours - bank, kBankColours);
            for (u32 low = 0; low < (aga ? 2u : 1u); ++low) {
                if (aga) {
                    out.move(CustomChips::BPLCON3, bank / kBankColours << 13 | con3 |
                                                       (low != 0 ? kCon3Low : 0));
                }
                const u32 table = low != 0 && t.low_table != 0 ? t.low_table : t.table;
                for (u32 i = 0; i < count; ++i) {
                    out.move(CustomChips::COLOR00 + i * 2,
                             t.ok ? b.r16(table + (bank + i) * 2)
                                  : kDefaultViewColours[(bank + i) % 16]);
                }
            }
        }
        if (aga) {
            out.move(CustomChips::BPLCON3, con3);
        }

        out.wait(0);
        out.move(CustomChips::BPLCON0,
                 (planes & 7) << 12 | (planes & 8) << 1 | kPlanesOff |
                     (res == 1 ? 0x8000u : 0u) | (res == 2 ? 0x40u : 0u) |
                     (ham ? 0x0800u : 0u) |
                     (dual ? u32{CustomChips::kDualPlayfield} : 0u));
        out.wait(stop - first);
        out.move(CustomChips::BPLCON0, kPlanesOff);
    }
    out.wait(kEndLine);
    if (!b.ok()) {
        return kMvpNoDisplay;
    }

    // A program that makes its ViewPorts anew for every frame gets the same
    // memory again.
    const u32 count = static_cast<u32>(out.list.size());
    const u32 old = b.r32(vp + ndk::vp_DspIns);
    CopList* record = old != 0 ? cop_list(old) : nullptr;
    if (record != nullptr && (record->viewport != vp || record->capacity < count)) {
        if (record->viewport == vp) {
            free_cop_list(old);
        }
        record = nullptr;
    }
    if (record == nullptr) {
        const u32 bytes = ndk::CopList_SIZEOF + count * ndk::CopIns_SIZEOF;
        const u32 address = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        // A record at the address is of a list the program freed itself.
        drop_address(cop_lists_, address);
        if (address == 0 || !cop_lists_.push_back(CopList{address, vp, count, 0, 0, 0, 0, 0, 0, 0})) {
            b.w32(vp + ndk::vp_DspIns, 0);
            exec_->free_mem(address, bytes);
            return kMvpNoDspIns;
        }
        if (view != system_view_) {
            exec_->claim_for_program(address, bytes);
        }
        record = &cop_lists_.back();
        b.w32(vp + ndk::vp_DspIns, address);
    }
    record->colours = colours;
    record->colours_at = colours_at;
    record->merged = 0;
    record->top = top;
    record->view = view;
    record->rows = rows;
    record->bases = bases;
    const u32 list = record->address;
    const u32 code = list + ndk::CopList_SIZEOF;
    for (u32 i = 0; i < count; ++i) {
        b.w16(code + i * ndk::CopIns_SIZEOF + ndk::ci_OpCode, out.list[i].code);
        b.w16(code + i * ndk::CopIns_SIZEOF + ndk::ci_DestAddr, out.list[i].first);
        b.w16(code + i * ndk::CopIns_SIZEOF + ndk::ci_DestData, out.list[i].second);
    }
    b.w32(list + ndk::cl_ViewPort, vp);
    b.w32(list + ndk::cl_CopIns, code);
    b.w32(list + ndk::cl_CopPtr, code + count * ndk::CopIns_SIZEOF);
    b.w16(list + ndk::cl_Count, count);
    b.w16(list + ndk::cl_MaxCount, record->capacity);
    b.w16(list + ndk::cl_DyOffset, static_cast<u32>(first));
    return b.ok() ? kMvpOk : kMvpNoDisplay;
}

// Shows the bitmaps and the offsets the ViewPort's RasInfos have now, with no
// new MrgCop: the registers that place the planes change in the merged list.
// Colour bases VideoControl set since wait for MakeVPort.
// body of: ScrollVPort scroll_vport
void Graphics::scroll_vport_body(u32 vp) {
    if (vp == 0 || exec_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 ras_info = b.r32(vp + ndk::vp_RasInfo);
    const u32 bitmap = ras_info != 0 ? b.r32(ras_info + ndk::ri_BitMap) : 0;
    if (!b.ok() || bitmap == 0) {
        return;
    }
    if (vp_bitmap_shown_ != nullptr && vp_bitmap_shown_(vp_bitmap_shown_ctx_, vp, bitmap)) {
        if (screens_merged_ != nullptr) {
            screens_merged_(screens_merged_ctx_);
        }
        return;
    }
    const CopList* const made = cop_list(b.r32(vp + ndk::vp_DspIns));
    if (made == nullptr || made->viewport != vp) {
        return;
    }
    const CopList before = *made;
    if (build_vport_at(before.view, vp, before.rows, before.top, &before.bases) != kMvpOk) {
        return;
    }
    CopList* const now = cop_list(b.r32(vp + ndk::vp_DspIns));
    const CprList* const merged = before.merged != 0 ? cpr_list(before.merged) : nullptr;
    // A ViewPort whose mode changed as well has other registers to load, and
    // needs MrgCop.
    if (now == nullptr || merged == nullptr || now->colours != before.colours ||
        now->colours_at != before.colours_at) {
        return;
    }
    now->merged = before.merged;
    now->merged_at = before.merged_at;
    for (u32 i = 0; i < now->colours_at; ++i) {
        const u32 from = now->address + ndk::CopList_SIZEOF + i * ndk::CopIns_SIZEOF;
        b.w32(merged->start + (now->merged_at + i) * 4,
              (b.r16(from + ndk::ci_DestAddr) & 0x1FE) << 16 | b.r16(from + ndk::ci_DestData));
    }
}

// body of: MrgCop mrg_cop
u32 Graphics::mrg_cop_body(u32 view) {
    if (view == 0 || exec_ == nullptr) {
        return kMcopNop;
    }
    // The screens' View has a list only while the tables cannot show them.
    if (view == system_view_) {
        if (screens_merged_ != nullptr) {
            screens_merged_(screens_merged_ctx_);
        }
        return kMcopOk;
    }
    free_retired_lists();
    Bus b(*machine_);
    // The ViewPorts that show something, from the top of the display down.
    NothrowArray<Part> parts;
    bool room = true;
    bool made = false;
    ListLoop loop;
    for (u32 vp = b.r32(view + ndk::v_ViewPort); vp != 0 && b.ok() && !loop.met(vp);
         vp = b.r32(vp + ndk::vp_Next)) {
        const u32 list = b.r32(vp + ndk::vp_DspIns);
        const CopList* record = list != 0 ? cop_list(list) : nullptr;
        // Each ViewPort has a list of its own, so none comes twice.
        if (record == nullptr || record->viewport != vp) {
            continue;
        }
        made = true;
        if (record->colours != 0) {
            const u32 count = std::min(b.r16(list + ndk::cl_Count), record->capacity);
            room = room && parts.push_back(Part{list, sword(b, list + ndk::cl_DyOffset), 0, count,
                                                parts.size(), vp, record->top});
        }
    }
    if (!made || !b.ok()) {
        return kMcopNop;
    }
    if (!room) {
        return kMcopNoMem;
    }
    return merge_view(view, parts);
}

// Merges the parts' CopLists and the user copper lists of their ViewPorts
// into one list. For a View, view names where its LOFCprList goes; 0 for the
// screens, whose list is kept in screens_list_. The caller lets go of the
// one that was there.
u32 Graphics::merge_view(u32 view, NothrowArray<Part>& parts) {
    if (exec_ == nullptr) {
        return kMcopNop;
    }
    Bus b(*machine_);
    if (view == 0) {
        b.leave_run();
    }
    bool room = true;
    std::sort(parts.begin(), parts.end(), [](const Part& one, const Part& other) {
        return one.top != other.top ? one.top < other.top : one.order < other.order;
    });

    NothrowArray<UserMove> user;
    for (const Part& part : parts) {
        NothrowArray<UserCopIns> list;
        room = room && (part.user != nullptr || read_user_copper(part.vp, list)) &&
               place_user_moves(b, part.vp, part.view_top, parts[0].top,
                                part.user != nullptr ? *part.user : list, user);
    }
    if (!room) {
        return kMcopNoMem;
    }
    std::sort(user.begin(), user.end(), [](const UserMove& one, const UserMove& other) {
        return one.beam != other.beam ? one.beam < other.beam : one.order < other.order;
    });

    NothrowArray<u32> code;
    const auto put = [&code, &room](u32 instruction) {
        room = room && code.push_back(instruction);
    };
    i32 beam = kFrameStart;
    bool past_255 = false;
    const auto wait_for = [&](i32 at) {
        if (at <= beam) {
            return;
        }
        beam = at;
        // The copper compares the beam's low 8 bits only: past line 255 it
        // first waits for that line's end.
        if (at >= beam_at(256) && !past_255) {
            put(0xFFDFFFFE);
            past_255 = true;
        }
        put((static_cast<u32>(at) & 0xFFFF) << 16 | 0x0001FFFE);
    };
    // The programs' moves for a position come after the ViewPorts' own.
    u32 taken = 0;
    const auto user_moves_before = [&](i32 at) {
        for (; taken < user.size() && user[taken].beam < at; ++taken) {
            wait_for(user[taken].beam);
            put(user[taken].move);
        }
    };
    const auto go_to_line = [&](i32 line) {
        user_moves_before(beam_at(line));
        wait_for(beam_at(line));
    };
    const u32 planes_off = u32{CustomChips::BPLCON0} << 16 | kPlanesOff;
    // A View that shows nothing blanks the display.
    if (parts.empty()) {
        put(planes_off);
    }
    // The wait that turns the ViewPort above off, not written before it is
    // known where the next one's registers have to load.
    i32 off_line = -1;
    i32 last_top = 0;
    for (Part& part : parts) {
        const u32 from = part.list + ndk::CopList_SIZEOF;
        const u32 count = part.count;
        const auto word = [&b, from](u32 i, u32 field) {
            return b.r16(from + i * ndk::CopIns_SIZEOF + field);
        };
        u32 moves = 0;
        while (moves < count && word(moves, ndk::ci_OpCode) == ndk::COPPER_MOVE) {
            ++moves;
        }
        // The topmost ViewPort's registers load as the frame begins, so
        // that the border above it has its colour already.
        if (off_line >= 0) {
            const i32 load = std::max(part.top - static_cast<i32>(moves / kMovesPerLine + 1),
                                      last_top + 1);
            if (off_line < load) {
                go_to_line(off_line);
                put(planes_off);
            }
            go_to_line(load);
        } else {
            user_moves_before(beam_at(0));
        }
        part.at = code.size();
        off_line = -1;
        for (u32 i = 0; i < count; ++i) {
            const u32 opcode = word(i, ndk::ci_OpCode);
            if (opcode == ndk::COPPER_MOVE) {
                // The move after the last wait turns the planes off: it goes
                // where the next ViewPort allows.
                if (off_line < 0) {
                    put((word(i, ndk::ci_DestAddr) & 0x1FE) << 16 | word(i, ndk::ci_DestData));
                }
                continue;
            }
            const i32 line = static_cast<i16>(word(i, ndk::ci_VWaitPos));
            if (opcode != ndk::COPPER_WAIT || line >= kEndLine) {
                break;
            }
            if (line == 0) {
                go_to_line(part.top);
            } else {
                off_line = part.top + line;
            }
        }
        last_top = part.top;
    }
    if (off_line >= 0 && off_line < kFrameLines) {
        go_to_line(off_line);
        put(planes_off);
    }
    user_moves_before(beam_at(kFrameLines));
    put(0xFFFFFFFE);
    if (!room) {
        return kMcopNoMem;
    }
    if (!b.ok()) {
        return kMcopNop;
    }

    const u32 count = code.size();
    if (count > kMostInstructions) {
        return kMcopNoMem;
    }
    const u32 old = view != 0 ? b.r32(view + ndk::v_LOFCprList) : 0;
    CprList* record = old != 0 ? cpr_list(old) : nullptr;
    if (record == nullptr || record->capacity < count) {
        const u32 address = exec_->alloc_mem(ndk::cprlist_SIZEOF,
                                             ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        const u32 start = exec_->alloc_mem(count * 4, ndk::MEMF_CHIP);
        drop_address(cpr_lists_, address);
        if (address == 0 || start == 0 || !cpr_lists_.push_back(CprList{address, start, count})) {
            exec_->free_mem(address, ndk::cprlist_SIZEOF);
            exec_->free_mem(start, count * 4);
            return kMcopNoMem;
        }
        if (view != 0) {
            exec_->claim_for_program(address, ndk::cprlist_SIZEOF);
            exec_->claim_for_program(start, count * 4);
        }
        record = &cpr_lists_.back();
    }
    const CprList list = *record;
    for (u32 i = 0; i < count; ++i) {
        b.w32(list.start + i * 4, code[i]);
    }
    b.w32(list.address + ndk::crl_start, list.start);
    b.w16(list.address + ndk::crl_MaxCount, list.capacity);
    if (view != 0) {
        b.w32(view + ndk::v_LOFCprList, list.address);
    } else {
        screens_list_ = list;
    }
    forget_merged(list.address);
    for (const Part& part : parts) {
        // Allocating may have run patched guest code that freed it.
        CopList* const from = cop_list(part.list);
        if (from == nullptr) {
            continue;
        }
        const u32 start = list.start + part.at * 4;
        b.w32(part.list + ndk::cl_CopLStart, start);
        b.w32(part.list + ndk::cl_CopSStart, start);
        from->merged = list.address;
        from->merged_at = part.at;
    }
    if (view == 0) {
        return b.ok() ? kMcopOk : kMcopNop;
    }
    // The new list takes the place of one that was too short.
    if (list.address != old) {
        const CprList* const replaced = old != 0 ? cpr_list(old) : nullptr;
        if (replaced != nullptr && replaced->start == shown_list_) {
            show_list(list.start);
            retire_cpr_list(old);
        } else {
            free_cpr_list_body(old);
        }
    }
    return b.ok() ? kMcopOk : kMcopNop;
}

// Builds each screen's list for its rows and merges them into the screens'
// copper list. The parts are front to back: a screen shows from its top
// down, and the screens behind it only get the rows above its top.
bool Graphics::show_screens(const NothrowArray<ScreenPart>& screens) {
    if (machine_ == nullptr || exec_ == nullptr || system_view_ == 0) {
        return false;
    }
    free_retired_lists();
    Bus b(*machine_);
    const i32 view_dy = sword(b, system_view_ + ndk::v_DyOffset);
    NothrowArray<Part> parts;
    bool room = true;
    for (u32 i = 0; i < screens.size(); ++i) {
        const ScreenPart& part = screens[i];
        const bool lace = (b.r16(part.vp + ndk::vp_Modes) & kModeLace) != 0;
        const i32 step = lace ? 2 : 1;
        const i32 natural =
            view_dy + sword(b, part.vp + ndk::vp_DyOffset) / step;
        i32 top = natural;
        if (part.top != natural && part.top + view_dy != natural) {
            top = std::max(natural, part.top);
        }
        if (build_vport_at(system_view_, part.vp, part.rows, top) != kMvpOk) {
            return false;
        }
        const u32 list = b.r32(part.vp + ndk::vp_DspIns);
        const CopList* record = list != 0 ? cop_list(list) : nullptr;
        if (!b.ok() || record == nullptr || record->viewport != part.vp) {
            return false;
        }
        if (record->colours == 0) {
            continue;
        }
        const u32 count = std::min(b.r16(list + ndk::cl_Count), record->capacity);
        room = room && parts.push_back(Part{list, top, 0, count, parts.size(), part.vp,
                                            top, part.user});
    }
    if (!room) {
        return false;
    }
    const u32 previous = screens_list_.address;
    const bool made = merge_view(0, parts) == kMcopOk;
    if (screens_list_.address == previous) {
        return false;
    }
    // The copper goes to the new list before the old one is let go.
    if (shown_list_ == 0 && !program_list_shown() && view_loaded_ != nullptr) {
        view_loaded_(view_loaded_ctx_, 0);
    }
    if (previous != 0 && cpr_list(previous) != nullptr) {
        retire_cpr_list(previous);
    }
    if (!made) {
        drop_screens_list();
    }
    return made;
}

void Graphics::drop_screens_list() {
    if (screens_list_.address == 0) {
        return;
    }
    const CprList old = screens_list_;
    screens_list_ = CprList{};
    if (shown_list_ == 0 && !program_list_shown() && view_loaded_ != nullptr) {
        view_loaded_(view_loaded_ctx_, 0);
    }
    if (cpr_list(old.address) != nullptr) {
        retire_cpr_list(old.address);
    }
}

u32 Graphics::system_cop2_list() const {
    return screens_list_.start != 0 ? screens_list_.start : system_view_list();
}

bool Graphics::made_list(u32 list) const {
    return list != 0 && (list == screens_list_.start || list == shown_list_);
}

// Puts colour index of the ViewPort, its high and low halves, into the
// lists made for it, so that the display changes with no new MakeVPort.
void Graphics::set_view_colour(Bus& b, u32 vp, u32 index, u32 high, u32 low) {
    if (cop_lists_.empty()) {
        return;
    }
    const u32 address = b.r32(vp + ndk::vp_DspIns);
    const CopList* list = b.ok() && address != 0 ? cop_list(address) : nullptr;
    if (list == nullptr || list->viewport != vp || index >= list->colours) {
        return;
    }
    const CprList* merged = list->merged != 0 ? cpr_list(list->merged) : nullptr;
    const auto put = [&](u32 at, u32 value) {
        b.w16(address + ndk::CopList_SIZEOF + at * ndk::CopIns_SIZEOF + ndk::ci_DestData, value);
        if (merged != nullptr) {
            b.w16(merged->start + (list->merged_at + at) * 4 + 2, value);
        }
    };
    const u32 bank = index / kBankColours * kBankColours;
    if (b.r16(address + ndk::CopList_SIZEOF + list->colours_at * ndk::CopIns_SIZEOF +
              ndk::ci_DestAddr) != CustomChips::BPLCON3) {
        put(list->colours_at + index, high);
        return;
    }
    // Each bank is loaded twice, the high halves and then the low ones,
    // each time after a move that picks the bank and the half.
    const u32 count = std::min(list->colours - bank, kBankColours);
    const u32 at = list->colours_at + bank / kBankColours * 2 * (kBankColours + 1) + 1 +
                   (index - bank);
    put(at, high);
    put(at + count + 1, low);
}

void Graphics::show_view_colours(u32 vp) {
    if (machine_ == nullptr || vp == 0 || cop_lists_.empty()) {
        return;
    }
    Bus b(*machine_);
    b.leave_run();
    const ColorMapTables t = colormap_tables(b, b.r32(vp + ndk::vp_ColorMap));
    for (u32 i = 0; t.ok && i < t.limit; ++i) {
        const u32 high = b.r16(t.table + i * 2);
        set_view_colour(b, vp, i, high, t.low_table != 0 ? b.r16(t.low_table + i * 2) : high);
    }
}

// Has the copper run the list, 0 for the system's display.
void Graphics::show_list(u32 list) {
    shown_list_ = list;
    if (machine_ != nullptr && base_ != 0) {
        Bus b(*machine_);
        b.w32(base_ + gb_LOFlist, list != 0 ? list : system_view_list());
    }
    if (view_loaded_ != nullptr) {
        view_loaded_(view_loaded_ctx_, list);
    }
}

u32 Graphics::list_named_by(u32 lof) const {
    if (lof == system_view_list()) {
        return system_cop2_list();
    }
    const u32 chip_end = std::min<u32>(machine_->mem.ram_size, m68k::kChipBytes);
    const bool hardware = lof >= kHardwareStart && lof < kHardwareEnd;
    return (lof & 1) == 0 && lof < chip_end && !hardware ? lof : 0;
}

bool Graphics::program_list_shown() const {
    u32 lof = 0;
    return shown_list_ == 0 && machine_ != nullptr && base_ != 0 &&
           machine_->mem.read32(base_ + gb_LOFlist, lof) && lof != system_view_list() &&
           list_named_by(lof) != 0;
}

void Graphics::show_system_view() {
    if (machine_ == nullptr || base_ == 0) {
        return;
    }
    Bus b(*machine_);
    b.w32(base_ + gb_ActiView, system_view_);
    b.w16(base_ + gb_Modes, 0);
    show_list(0);
}

void Graphics::set_system_view(u32 view) {
    system_view_ = view;
    if (machine_ != nullptr && base_ != 0) {
        Bus b(*machine_);
        b.w32(base_ + gb_ActiView, view);
    }
}

// LoadView(view A1): shows the list MrgCop made for the view. For no view,
// for the system's and for one without a list the display shows the front
// screen: COP2LC goes back to the system's end, as LoadView writes it on an
// Amiga, so a program that put a list of its own there and gives the
// display back this way stops showing it.
void GraphicsNatives::load_view(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    g.free_retired_lists();
    Bus b(m);
    const u32 view = m.cpu.a[1];
    u32 list = 0;
    if (view != 0 && view != g.system_view_) {
        const Graphics::CprList* made = g.cpr_list(b.r32(view + ndk::v_LOFCprList));
        list = b.ok() && made != nullptr ? made->start : 0;
    }
    b.w32(g.base_ + gb_ActiView, view);
    b.w16(g.base_ + gb_Modes, list != 0 ? b.r16(view + ndk::v_Modes) : 0);
    if (view != 0) {
        const u32 shf = b.r32(view + ndk::v_SHFCprList);
        if (b.ok() && shf != 0) {
            u32 start = 0;
            if (m.mem.read32(native::guest_address(m, shf + ndk::crl_start), start)) {
                b.w32(g.base_ + gb_SHFlist, start);
            }
        }
    }
    if (list != 0 && g.exec_->note_view_shown() && g.own_view_shown_ != nullptr) {
        g.own_view_shown_(g.own_view_shown_ctx_);
    }
    g.show_list(list);
}

}
