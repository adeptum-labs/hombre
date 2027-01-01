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

#include "../../hardware/video_timing.hpp"
#include "../display_modes.hpp"
#include "../tags.hpp"

namespace hombre {

using namespace graphics_detail;

// The display mode of a ViewPort: the one registered for it, or the
// mode its vp_Modes word asks for. INVALID_ID for no ViewPort.
u32 GraphicsNatives::mode_id_of_viewport(Graphics& g, Bus& b, u32 vp) {
    if (vp == 0) {
        return 0xFFFFFFFF;
    }
    u32 id = 0;
    if (g.vp_mode_id(vp, id)) {
        return id;
    }
    return display_modes::from_view_modes(static_cast<u16>(b.r16(vp + ndk::vp_Modes)));
}

// GetVPModeID(vp A0): the display mode its vp_Modes word asks for, or
// the one registered for it.
void GraphicsNatives::get_vp_mode_id(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 id = mode_id_of_viewport(g, b, m.cpu.a[0]);
    native::set_result(m, b.ok() ? id : 0xFFFFFFFF);
}

namespace {

constexpr FunctionDef kVideoControl{graphics_lvo::VideoControl, "VideoControl",
                                    GraphicsNatives::video_control, 2, {Reg::A0, Reg::A1},
                                    false, 0, false};

// VideoControl's tags for a colour base, and where a ColorMap has it.
struct ColourBase {
    u32 get;
    u32 set;
    u32 field;
    u32 PlayfieldBases::*value;
};

constexpr ColourBase kColourBases[] = {
    {ndk::VTAG_PF1_BASE_GET, ndk::VTAG_PF1_BASE_SET, ndk::cm_Bp_0_base, &PlayfieldBases::first},
    {ndk::VTAG_PF2_BASE_GET, ndk::VTAG_PF2_BASE_SET, ndk::cm_Bp_1_base, &PlayfieldBases::second},
    {ndk::VTAG_SPEVEN_BASE_GET, ndk::VTAG_SPEVEN_BASE_SET, ndk::cm_SpriteBase_Even,
     &PlayfieldBases::sprite_even},
    {ndk::VTAG_SPODD_BASE_GET, ndk::VTAG_SPODD_BASE_SET, ndk::cm_SpriteBase_Odd,
     &PlayfieldBases::sprite_odd},
};

// The colour base a tag asks for or sets, null for any other tag.
const ColourBase* colour_base(u32 tag) {
    for (const ColourBase& base : kColourBases) {
        if (tag == base.get || tag == base.set) {
            return &base;
        }
    }
    return nullptr;
}

// The line a normal display starts on, on both standards: the top a
// ViewPort's DyOffset counts from.
constexpr u32 kFirstDisplayLine = 0x2C;

// The beam's line at the bottom of a ViewPort DyOffset and DHeight lines
// below the display's top, in the lines of its mode, which are half lines
// when it is interlaced. One that reaches past the frame ends on its last
// line.
u32 bottom_line(const StandardTiming& t, i32 dy_offset, i32 height, bool lace) {
    i32 rows = dy_offset + height;
    if (lace) {
        rows /= 2;
    }
    const i32 bottom = static_cast<i32>(kFirstDisplayLine) + rows;
    if (bottom <= 0) {
        return 0;
    }
    const u32 last = t.lines_per_frame - 1;
    return static_cast<u32>(bottom) < last ? static_cast<u32>(bottom) : last;
}

// The microseconds from now until line, a later line of the same frame,
// begins: rounded down, so a sleep that long can end just before it.
u64 us_until_line(const VideoNow& now, u32 line) {
    const StandardTiming& t = timing_of(now.standard);
    const u64 ahead = u64{line - now.line} * t.line_pair_clocks / 2;
    const u64 clocks = ahead > now.hpos ? ahead - now.hpos : 0;
    return clocks * 1000000 / t.colour_clock_hz;
}

}

// WaitBOVP(vp A0): returns once the beam has reached the bottom of the
// ViewPort, at once when it is there or below it already. It sleeps rather
// than watching the beam. A frame begun since the call has taken the beam
// past the bottom, so the wait ends then too.
void GraphicsNatives::wait_bovp(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Exec& exec = *g.exec_;
    const u32 vp = m.cpu.a[0];
    if (vp == 0) {
        return;
    }
    Bus b(m);
    const i32 dy_offset = static_cast<i16>(b.r16(vp + ndk::vp_DyOffset));
    const i32 height = static_cast<i16>(b.r16(vp + ndk::vp_DHeight));
    const u32 id = mode_id_of_viewport(g, b, vp);
    if (!b.ok()) {
        return;
    }
    // Hombre's own modes keep a depth code where an Amiga mode has its
    // interlace bit, and their lines are not the chip set's.
    const bool lace = !display_modes::is_hombre(id) && (id & display_modes::kLace) != 0;
    VideoNow now = g_video_timing.at(exec.now_us());
    const u64 frame = now.frames;
    const u32 bottom = bottom_line(timing_of(now.standard), dy_offset, height, lace);
    while (now.frames == frame && now.line < bottom) {
        const u64 wanted = us_until_line(now, bottom);
        const u64 asked = wanted != 0 ? wanted : 1;
        exec.sleep_us(asked);
        const u64 later = exec.now_us();
        // A sleep cut short, by an exit or for want of a clock or a task,
        // would make this loop spin: the wait ends instead.
        if (m.cpu.exit != m68k::ExitReason::None || later < now.now_us + asked) {
            return;
        }
        now = g_video_timing.at(later);
    }
}

// A MonitorSpec named name, with total_rows raster lines of colorclocks
// clocks, in a block of exec's memory; 0 if exec has no memory for it.
u32 GraphicsNatives::make_monitor_spec(Graphics& g, Bus& b, const char* name, u32 total_rows,
                                       u32 colorclocks) {
    u32 name_bytes = 1;
    while (name[name_bytes - 1] != 0) {
        ++name_bytes;
    }
    const u32 block = g.exec_->alloc_mem(kMonitorSpecBytes + name_bytes,
                                     ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return 0;
    }
    for (u32 i = 0; i < name_bytes; ++i) {
        b.w8(block + kMonitorSpecBytes + i, static_cast<u8>(name[i]));
    }
    b.w8(block + ndk::LN_TYPE, kNtGraphics);
    b.w32(block + ndk::LN_NAME, block + kMonitorSpecBytes);
    b.w8(block + xln_Subsystem, kSsGraphics);
    b.w8(block + xln_Subtype, kMonitorSpecType);
    b.w32(block + ms_ratioh, kRatioUnity);
    b.w32(block + ms_ratiov, kRatioUnity);
    b.w16(block + ms_total_rows, total_rows);
    b.w16(block + ms_total_colorclocks, colorclocks);
    return block;
}

// The MonitorSpec of the default, NTSC or PAL monitor, made on first
// use. The default monitor's is the one of the standard the machine runs
// at: its rows are set again each time it is handed out.
u32 GraphicsNatives::monitor_spec(Graphics& g, Bus& b, u32 monitor) {
    if (monitor == display_modes::kHombreMonitorId) {
        if (g.hombre_monitor_ == 0) {
            g.hombre_monitor_ = make_monitor_spec(g, b, "hombre.monitor", 1080, 226);
        }
        return g.hombre_monitor_;
    }
    const bool ntsc = monitor == display_modes::kNtscMonitorId;
    const bool pal = monitor == display_modes::kPalMonitorId;
    const bool pal_rows = pal || (!ntsc && g_video_timing.standard() == VideoStandard::Pal);
    u32& spec = pal ? g.pal_monitor_ : ntsc ? g.ntsc_monitor_ : g.monitor_;
    if (spec == 0) {
        spec = make_monitor_spec(
            g, b,
            pal ? "pal.monitor" : ntsc ? "ntsc.monitor" : "default.monitor",
            pal_rows ? 312 : 262, pal || ntsc ? 227 : 226);
    } else if (!pal && !ntsc) {
        b.w16(spec + ms_total_rows, pal_rows ? 312 : 262);
    }
    return spec;
}

// VideoControl's tags: the user copper clip flag, kept in the ColorMap's
// Flags, and the ViewPortExtra and the playfields' and sprites' colour
// bases, kept in the ColorMap. Every other request is accepted and a _GET
// tag reads back as not set. A tag naming the view port's mode reads back
// INVALID_ID.
// body of: VideoControl video_control
void Graphics::video_control_body(Bus& b, u32 map, u32 tags) {
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0) {
            break;
        }
        const u32 tag = b.r32(item);
        if (tag == ndk::VTAG_VIEWPORTEXTRA_GET) {
            b.w32(item, ndk::VTAG_VIEWPORTEXTRA_SET);
            b.w32(item + 4, map != 0 ? b.r32(map + ndk::cm_vpe) : 0);
        } else if (tag == ndk::VTAG_VIEWPORTEXTRA_SET) {
            if (map != 0) {
                b.w32(map + ndk::cm_vpe, b.r32(item + 4));
            }
        } else if (tag == ndk::VTAG_USERCLIP_SET) {
            if (map != 0) {
                b.w8(map + ndk::cm_Flags, b.r8(map + ndk::cm_Flags) | ndk::USER_COPPER_CLIP);
            }
        } else if (tag == ndk::VTAG_USERCLIP_CLR) {
            if (map != 0) {
                b.w8(map + ndk::cm_Flags,
                     b.r8(map + ndk::cm_Flags) & (0xFFu ^ ndk::USER_COPPER_CLIP));
            }
        } else if (tag == ndk::VTAG_USERCLIP_GET) {
            const bool clipped =
                map != 0 && (b.r8(map + ndk::cm_Flags) & ndk::USER_COPPER_CLIP) != 0;
            b.w32(item, clipped ? ndk::VTAG_USERCLIP_SET : ndk::VTAG_USERCLIP_CLR);
        } else if (const ColourBase* base = colour_base(tag); base != nullptr) {
            if (tag == base->set) {
                if (has_playfield_bases(b, map)) {
                    b.w16(map + base->field, b.r32(item + 4));
                }
            } else {
                const PlayfieldBases bases = playfield_bases(b, map);
                b.w32(item, base->set);
                b.w32(item + 4, bases.*base->value);
            }
        } else if (tag == 0x80000020) {
            b.w32(item + 4, 0xFFFFFFFF);
        } else if ((tag >= 0x80000000 && tag <= 0x8000003C) || tag >= 0x80000080) {
            const bool get = tag == 0x8000000F || tag == 0x80000011 ||
                             (tag >= 0x80000015 && tag <= 0x8000001D) ||
                             tag == 0x8000002E || tag == 0x80000032 || tag == 0x80000034 ||
                             tag == 0x80000036 || tag == 0x80000039 || tag == 0x8000003C ||
                             tag == 0x80000081 || tag == 0x80000083 || tag == 0x80000085;
            if (get) {
                b.w32(item + 4, 0);
            }
        }
    }
}

void Graphics::video_control(u32 map, u32 tags) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::VideoControl)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kVideoControl, base_, args_of<kVideoControl>(map, tags)).state !=
            CallState::Refused) {
        return;
    }
    if (machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    b.leave_run();
    video_control_body(b, map, tags);
}

// VideoControl(colorMap A0, tags A1)
void GraphicsNatives::video_control(void* ctx, Machine& m) {
    Bus b(m);
    of(ctx).video_control_body(b, m.cpu.a[0], m.cpu.a[1]);
    native::set_result(m, 0);
}

// OpenMonitor(name A1, displayID D0): the MonitorSpec of the monitor
// named or of the display ID's monitor, the default monitor's for
// anything else, its open count one up.
void GraphicsNatives::open_monitor(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 name = m.cpu.a[1];
    u32 monitor = display_modes::kDefaultMonitorId;
    if (name != 0) {
        if (b.equals(name, "ntsc.monitor")) {
            monitor = display_modes::kNtscMonitorId;
        } else if (b.equals(name, "pal.monitor")) {
            monitor = display_modes::kPalMonitorId;
        } else if (b.equals(name, "hombre.monitor")) {
            monitor = display_modes::kHombreMonitorId;
        }
    } else {
        const u32 display_monitor = m.cpu.d[0] & display_modes::kMonitorIdMask;
        if (display_monitor == display_modes::kNtscMonitorId ||
            display_monitor == display_modes::kPalMonitorId ||
            display_monitor == display_modes::kHombreMonitorId) {
            monitor = display_monitor;
        }
    }
    const u32 spec = monitor_spec(g, b, monitor);
    if (spec == 0) {
        native::set_result(m, 0);
        return;
    }
    b.w16(spec + ms_OpenCount, b.r16(spec + ms_OpenCount) + 1);
    native::set_result(m, b.ok() ? spec : 0);
}

// CloseMonitor(monitorSpec A0): its open count one down; the spec
// itself lives on. FALSE back, as for success.
void GraphicsNatives::close_monitor(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 spec = m.cpu.a[0];
    if (spec != 0 &&
        (spec == g.monitor_ || spec == g.ntsc_monitor_ || spec == g.pal_monitor_ ||
         spec == g.hombre_monitor_) &&
        b.r16(spec + ms_OpenCount) != 0) {
        b.w16(spec + ms_OpenCount, b.r16(spec + ms_OpenCount) - 1);
    }
    native::set_result(m, 0);
}

// The monitor a mode belongs to: HOMBRE, PAL, else NTSC, else the
// default one.
u32 GraphicsNatives::monitor_of(u32 id) {
    if (display_modes::is_hombre(id)) {
        return display_modes::kHombreMonitorId;
    }
    if ((id & display_modes::kPalMonitorId) == display_modes::kPalMonitorId) {
        return display_modes::kPalMonitorId;
    }
    if ((id & display_modes::kNtscMonitorId) == display_modes::kNtscMonitorId) {
        return display_modes::kNtscMonitorId;
    }
    return display_modes::kDefaultMonitorId;
}

void GraphicsNatives::set_chip_rev(void* ctx, Machine& m) {
    Bus b(m);
    native::set_result(m, b.r8(of(ctx).graphics_base() + gb_ChipRevBits0));
}

namespace {

constexpr u32 kDisplayHandleBase = 0x10000;
constexpr u32 kNameInfoTag = 0x80003000;
constexpr u32 kNameInfoName = 16;  // where a NameInfo has the name

// The mode a handle names, or the ID's without a handle; nullptr for none.
const display_modes::Mode* mode_asked_for(u32 handle, u32 id) {
    if (handle == 0) {
        return id != 0xFFFFFFFF ? display_modes::find(id) : nullptr;
    }
    return handle >= kDisplayHandleBase && handle - kDisplayHandleBase < display_modes::count()
               ? &display_modes::at(handle - kDisplayHandleBase)
               : nullptr;
}

}

// FindDisplayInfo(ID D0): the handle of a known display mode, 0 for
// any other.
void GraphicsNatives::find_display_info(void*, Machine& m) {
    const u32 index = display_modes::index_of(m.cpu.d[0]);
    native::set_result(m, index < display_modes::count() ? kDisplayHandleBase + index : 0);
}

// NextDisplayInfo(last ID D0): the display modes the chips can show in
// turn, then INVALID_ID for the end of the list.
void GraphicsNatives::next_display_info(void*, Machine& m) {
    constexpr u32 kInvalidId = 0xFFFFFFFF;
    const u32 last = m.cpu.d[0];
    u32 next = kInvalidId;
    // The modes of one HOMBRE format are known but not listed.
    u32 index = last == kInvalidId ? 0 : display_modes::index_of(last) + 1;
    while (index < display_modes::count() &&
           (!display_modes::at(index).listed ||
            !display_modes::available(display_modes::at(index)))) {
        ++index;
    }
    if (index < display_modes::count()) {
        next = display_modes::at(index).id;
    }
    native::set_result(m, next);
}

// AddDisplayInfoData and SetDisplayInfoData(handle A0, buf A1, size D0,
// tagID D1, ID D2): the monitor drivers in DEVS:Monitors tell what they know
// of a display mode, as GetDisplayInfoData gives it; the number of bytes
// taken, 0 for a mode there is not. The modes are our own, so of all that only
// the name is kept, which a driver has in the user's language.
void GraphicsNatives::set_display_info_data(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 buf = m.cpu.a[1];
    const u32 size = m.cpu.d[0];
    const display_modes::Mode* const mode = mode_asked_for(m.cpu.a[0], m.cpu.d[2]);
    if (mode == nullptr || buf == 0) {
        native::set_result(m, 0);
        return;
    }
    if (m.cpu.d[1] == kNameInfoTag && size > kNameInfoName) {
        Graphics::ModeName given;
        given.id = mode->id;
        const u32 room = size - kNameInfoName;
        for (u32 i = 0; i + 1 < sizeof given.name && i < room; ++i) {
            given.name[i] = b.r8(buf + kNameInfoName + i);
            if (given.name[i] == 0) {
                break;
            }
        }
        if (!b.ok()) {
            return;
        }
        for (Graphics::ModeName& known : g.mode_names_) {
            if (known.id == given.id) {
                known = given;
                native::set_result(m, size);
                return;
            }
        }
        g.mode_names_.push_back(given);
    }
    native::set_result(m, size);
}

// GetDisplayInfoData(handle A0, buf A1, size D0, tagID D1, ID D2): the
// DisplayInfo, DimensionInfo, MonitorInfo or NameInfo of the display
// mode, the handle's mode when ID is INVALID_ID; the number of bytes
// written, 0 for other tags or IDs.
void GraphicsNatives::get_display_info_data(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    constexpr u32 kDisp = 0x80000000;
    constexpr u32 kDims = 0x80001000;
    constexpr u32 kMntr = 0x80002000;
    const u32 buf = m.cpu.a[1];
    const u32 tag = m.cpu.d[1];
    // The handle names the record; the ID counts only without one.
    const display_modes::Mode* const mode = mode_asked_for(m.cpu.a[0], m.cpu.d[2]);
    if (mode == nullptr) {
        native::set_result(m, 0);
        return;
    }
    // The default monitor's modes have the lines, the names and the PAL flag
    // of the standard the machine runs at.
    const display_modes::Mode* sized = mode;
    if (monitor_of(mode->id) == display_modes::kDefaultMonitorId &&
        g_video_timing.standard() == VideoStandard::Pal) {
        const display_modes::Mode* pal =
            display_modes::find(mode->id | display_modes::kPalMonitorId);
        sized = pal != nullptr ? pal : mode;
    }
    u8 data[96] = {};
    u32 bytes = 0;
    const auto put16 = [&](u32 at, u32 v) {
        data[at] = static_cast<u8>(v >> 8);
        data[at + 1] = static_cast<u8>(v);
    };
    const auto put32 = [&](u32 at, u32 v) {
        put16(at, v >> 16);
        put16(at + 2, v & 0xFFFF);
    };
    const auto rect = [&](u32 at) {
        put16(at, 0);
        put16(at + 2, 0);
        put16(at + 4, sized->width - 1);
        put16(at + 6, sized->height - 1);
    };
    // The Amiga modes of an OCS or ECS machine have its 12-bit palette.
    const bool chip_palette = display_modes::chip_limit() != display_modes::ChipLimit::Aa &&
                              !display_modes::is_hombre(mode->id);
    constexpr u32 kDiAvailNoChips = 1;
    if (tag == kDisp) {
        bytes = 56;
        put16(16, display_modes::available(*mode) ? 0 : kDiAvailNoChips);  // NotAvailable
        put32(18, display_modes::property_flags(*sized));                    // PropertyFlags
        put16(22, mode->res_x);  // Resolution: ticks a pixel across
        put16(24, mode->res_y);  // and down
        const u32 pixel_speed = mode->width == 1280 ? 18 : mode->width == 640 ? 35 : 70;
        put16(26, pixel_speed);  // PixelSpeed, ns
        put16(28, 1);            // NumStdSprites
        put16(30, chip_palette ? 4096 : 0xFFFF);  // PaletteRange
        put16(32, 22);
        put16(34, 22);
        data[40] = chip_palette ? 4 : 8;  // RedBits
        data[41] = chip_palette ? 4 : 8;  // GreenBits
        data[42] = chip_palette ? 4 : 8;  // BlueBits
    } else if (tag == kDims) {
        bytes = 88;
        // A mode the chips lack keeps its own depth; NotAvailable says so.
        put16(16, display_modes::available(*mode) ? display_modes::depth_limit(*mode)
                                                  : mode->max_depth);  // MaxDepth
        put16(18, 16);               // MinRasterWidth
        put16(20, 16);               // MinRasterHeight
        put16(22, 16368);            // MaxRasterWidth
        put16(24, 16384);            // MaxRasterHeight
        rect(26);                    // Nominal
        rect(34);                    // MaxOScan
        rect(42);                    // VideoOScan
        rect(50);                    // TxtOScan
        rect(58);                    // StdOScan
    } else if (tag == kMntr) {
        const u32 monitor = monitor_of(mode->id);
        const u32 spec = monitor_spec(g, b, monitor);
        if (spec == 0 || !b.ok()) {
            native::set_result(m, 0);
            return;
        }
        // The default monitor is the one of the standard the machine
        // runs at.
        const bool pal = monitor == display_modes::kPalMonitorId ||
                         (monitor == display_modes::kDefaultMonitorId &&
                          g_video_timing.standard() == VideoStandard::Pal);
        const bool hombre = monitor == display_modes::kHombreMonitorId;
        bytes = 96;
        put32(16, spec);  // Mspc
        put16(24, 22);    // ViewResolution across
        put16(26, 22);    // and down
        // TotalRows: the lines of a frame; TotalColorClocks: a line's
        // length in 280 ns units, the standard monitors' 226.
        put16(36, hombre ? mode->height : pal ? 312 : 262);
        put16(38, 226);
        put16(40, hombre ? 0 : pal ? 29 : 21);                // MinRow
        put16(76, 1);                // MouseTicks across
        put16(78, 1);                // and down
        put32(84, hombre ? mode->id : display_modes::preferred(monitor));  // PreferredModeID
    } else if (tag == kNameInfoTag) {
        bytes = 56;
        for (u32 i = 0; sized->name[i] != '\0'; ++i) {
            data[kNameInfoName + i] = static_cast<u8>(sized->name[i]);
        }
        for (const Graphics::ModeName& given : g.mode_names_) {
            if (given.id == sized->id) {
                __builtin_memcpy(data + kNameInfoName, given.name, sizeof given.name);
            }
        }
    }
    if (bytes == 0 || buf == 0) {
        native::set_result(m, 0);
        return;
    }
    put32(0, tag);
    put32(4, mode->id);
    put32(8, 0);
    put32(12, (bytes + 7) / 8);  // QueryHeader Length, in double longwords
    const u32 n = m.cpu.d[0] < bytes ? m.cpu.d[0] : bytes;
    for (u32 i = 0; i < n && b.ok(); ++i) {
        b.w8(buf + i, data[i]);
    }
    native::set_result(m, n);
}

// BestModeIDA(tags A0): the display mode nearest the size, depth and
// property flags the tags ask for. INVALID_ID when no mode fits.
void GraphicsNatives::best_mode_id(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    constexpr u32 kInvalidId = 0xFFFFFFFF;
    constexpr u32 kMustHave = 0x80000001;
    constexpr u32 kMustNotHave = 0x80000002;
    constexpr u32 kViewPort = 0x80000003;
    constexpr u32 kNominalWidth = 0x80000004;
    constexpr u32 kNominalHeight = 0x80000005;
    constexpr u32 kDesiredWidth = 0x80000006;
    constexpr u32 kDesiredHeight = 0x80000007;
    constexpr u32 kDepth = 0x80000008;
    constexpr u32 kMonitorId = 0x80000009;
    constexpr u32 kSourceId = 0x8000000A;
    const u32 tag_list = m.cpu.a[0];
    const u32 nominal_width = tags::data(b, kNominalWidth, tag_list, 640);
    const u32 nominal_height = tags::data(b, kNominalHeight, tag_list, 200);
    const u32 desired_width = tags::data(b, kDesiredWidth, tag_list, nominal_width);
    const u32 desired_height = tags::data(b, kDesiredHeight, tag_list, nominal_height);
    const u32 depth = tags::data(b, kDepth, tag_list, 1);
    u32 must_have = tags::data(b, kMustHave, tag_list, 0);
    u32 source = tags::data(b, kSourceId, tag_list, kInvalidId);
    const u32 vp_item = tags::find(b, kViewPort, tag_list);
    if (vp_item != 0) {
        source = mode_id_of_viewport(g, b, b.r32(vp_item + 4));
    }
    u32 monitor = display_modes::kDefaultMonitorId;
    bool monitor_any = true;
    const u32 monitor_item = tags::find(b, kMonitorId, tag_list);
    if (monitor_item != 0) {
        monitor = monitor_of(b.r32(monitor_item + 4));
        monitor_any = false;
    }
    if (const display_modes::Mode* source_mode = display_modes::find(source)) {
        must_have |= source_mode->flags & (display_modes::kIsHam |
                                           display_modes::kIsExtraHalfBrite |
                                           display_modes::kIsLace);
        if (monitor_any) {
            monitor = monitor_of(source_mode->id);
            monitor_any = false;
        }
    }
    const u32 must_not = tags::data(
        b, kMustNotHave, tag_list,
        (display_modes::kIsHam | display_modes::kIsExtraHalfBrite) & ~must_have);
    const display_modes::Mode* best = nullptr;
    u32 best_area = 0;
    bool best_fits = false;
    for (u32 i = 0; i < display_modes::count(); ++i) {
        const display_modes::Mode& mode = display_modes::at(i);
        if (!mode.listed || !display_modes::available(mode)) {
            continue;
        }
        if (!monitor_any && monitor_of(mode.id) != monitor) {
            continue;
        }
        const u32 flags = display_modes::property_flags(mode);
        if ((flags & must_have) != must_have || (flags & must_not) != 0) {
            continue;
        }
        if (display_modes::depth_limit(mode) < depth) {
            continue;
        }
        const bool fits = mode.width >= desired_width && mode.height >= desired_height;
        const u32 area = static_cast<u32>(mode.width) * mode.height;
        if (best == nullptr || (fits && !best_fits) ||
            (fits == best_fits && (fits ? area < best_area : area > best_area))) {
            best = &mode;
            best_area = area;
            best_fits = fits;
        }
    }
    native::set_result(m, best != nullptr ? best->id : kInvalidId);
}

// ModeNotAvailable(modeID D0): 0 for a mode the chips show,
// DI_AVAIL_NOCHIPS for one they lack, DI_AVAIL_NOMONITOR for an unknown one.
void GraphicsNatives::mode_not_available(void*, Machine& m) {
    constexpr u32 kDiAvailNoChips = 1;
    constexpr u32 kDiAvailNoMonitor = 2;
    const display_modes::Mode* mode = display_modes::find(m.cpu.d[0]);
    native::set_result(m, mode == nullptr                    ? kDiAvailNoMonitor
                          : display_modes::available(*mode) ? 0
                                                            : kDiAvailNoChips);
}

void Graphics::set_vp_mode_id(u32 vp, u32 id) {
    if (vp == 0) {
        return;
    }
    for (VpModeId& pair : vp_mode_ids_) {
        if (pair.vp == vp) {
            pair.id = id;
            return;
        }
    }
    if (vp_mode_ids_.size() < kVpModeIds) {
        vp_mode_ids_.push_back(VpModeId{vp, id});
    }
}

void Graphics::clear_vp_mode_id(u32 vp) {
    std::erase_if(vp_mode_ids_, [vp](const VpModeId& pair) { return pair.vp == vp; });
}

bool Graphics::vp_mode_id(u32 vp, u32& id) const {
    if (vp == 0) {
        return false;
    }
    for (const VpModeId& pair : vp_mode_ids_) {
        if (pair.vp == vp) {
            id = pair.id;
            return true;
        }
    }
    return false;
}

}
