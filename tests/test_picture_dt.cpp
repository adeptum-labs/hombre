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

// picture.datatype between a subclass in 68000 code, which loads a picture
// the way ilbm.datatype does, and a datatypesclass that is 68000 code to
// BOOPSI: an A-line stub whose native keeps a DTSpecialInfo, a domain, a
// FrameInfo and a selection as datatypes.library's class does. A
// datatypes.library with a DoAsyncLayout that lays out at once, a
// dos.library whose Write keeps the bytes, and a clipboard.device that
// records its requests stand in for the libraries and device the class
// calls.

#include "gfx_rig.hpp"
#include "libs/display_modes.hpp"
#include "libs/picture_dt/picture_dt.hpp"
#include "image/ilbm.hpp"
#include "image/remap.hpp"

#include <cstring>
#include <functional>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using gfx_test::Base;
using gfx_test::GfxRig;
using gfx_test::kData;
using native::Bus;
namespace ilbm = image::ilbm;
namespace remap = image::remap;

namespace {

constexpr u32 kTags = kData;
constexpr u32 kStore = kData + 0x400;
constexpr u32 kMsg = kData + 0x500;
constexpr u32 kName = kData + 0x600;
constexpr u32 kPixels = kData + 0x2000;
constexpr u32 kPixels2 = kData + 0x2800;
constexpr u32 kCode = kData + 0x3000;
constexpr u32 kSuperCaller = kCode + 0x40;
constexpr u32 kStandInStub = kCode + 0x80;
constexpr u32 kStandInName = kCode + 0xC0;
constexpr u32 kMiB = 1024 * 1024;

constexpr u32 DTA_Dummy = 0x80001000;
constexpr u32 DTA_TopVert = DTA_Dummy + 11;
constexpr u32 DTA_TopHoriz = DTA_Dummy + 15;
constexpr u32 DTA_Title = DTA_Dummy + 20;
constexpr u32 DTA_Methods = DTA_Dummy + 24;
constexpr u32 DTA_Busy = DTA_Dummy + 28;
constexpr u32 DTA_ErrorLevel = DTA_Dummy + 32;
constexpr u32 DTA_ErrorNumber = DTA_Dummy + 33;
constexpr u32 DTA_Domain = DTA_Dummy + 104;
constexpr u32 DTA_ObjName = DTA_Dummy + 109;
constexpr u32 DTA_FrameInfo = DTA_Dummy + 116;
constexpr u32 DTA_SelectDomain = DTA_Dummy + 121;
constexpr u32 DTA_NominalVert = DTA_Dummy + 124;
constexpr u32 DTA_NominalHoriz = DTA_Dummy + 125;
constexpr u32 PDTA_ModeID = DTA_Dummy + 200;
constexpr u32 PDTA_BitMapHeader = DTA_Dummy + 201;
constexpr u32 PDTA_BitMap = DTA_Dummy + 202;
constexpr u32 PDTA_ColorRegisters = DTA_Dummy + 203;
constexpr u32 PDTA_CRegs = DTA_Dummy + 204;
constexpr u32 PDTA_GRegs = DTA_Dummy + 205;
constexpr u32 PDTA_ColorTable = DTA_Dummy + 206;
constexpr u32 PDTA_ColorTable2 = DTA_Dummy + 207;
constexpr u32 PDTA_NumColors = DTA_Dummy + 209;
constexpr u32 PDTA_NumAlloc = DTA_Dummy + 210;
constexpr u32 PDTA_Remap = DTA_Dummy + 211;
constexpr u32 PDTA_Screen = DTA_Dummy + 212;
constexpr u32 PDTA_FreeSourceBitMap = DTA_Dummy + 213;
constexpr u32 PDTA_Grab = DTA_Dummy + 214;
constexpr u32 PDTA_DestBitMap = DTA_Dummy + 215;
constexpr u32 PDTA_ClassBitMap = DTA_Dummy + 216;
constexpr u32 PDTA_NumSparse = DTA_Dummy + 217;
constexpr u32 PDTA_SparseTable = DTA_Dummy + 218;
constexpr u32 PDTA_SourceMode = DTA_Dummy + 250;
constexpr u32 PDTA_DestMode = DTA_Dummy + 251;
constexpr u32 PDTA_UseFriendBitMap = DTA_Dummy + 255;
constexpr u32 PDTA_AlphaChannel = DTA_Dummy + 256;
constexpr u32 PDTA_MaskPlane = DTA_Dummy + 258;
constexpr u32 PDTA_ObtainPixelBuffer = DTA_Dummy + 260;
constexpr u32 PDTA_SubClassRendersAll = DTA_Dummy + 261;
constexpr u32 PMODE_V42 = 0;
constexpr u32 PMODE_V43 = 1;
constexpr u32 PBPAFMT_RGB = 0;
constexpr u32 PBPAFMT_RGBA = 1;
constexpr u32 PBPAFMT_ARGB = 2;
constexpr u32 PBPAFMT_LUT8 = 3;
constexpr u32 PBPAFMT_GREY8 = 4;
constexpr u32 DTM_FRAMEBOX = 0x601;
constexpr u32 DTM_PROCLAYOUT = 0x602;
constexpr u32 DTM_ASYNCLAYOUT = 0x603;
constexpr u32 DTM_SELECT = 0x605;
constexpr u32 DTM_CLEARSELECTED = 0x606;
constexpr u32 DTM_COPY = 0x607;
constexpr u32 DTM_WRITE = 0x650;
constexpr u32 PDTM_WRITEPIXELARRAY = 0x660;
constexpr u32 PDTM_READPIXELARRAY = 0x661;

// The stand-in datatypesclass's instance data, laid out as the real one's.
constexpr u32 dt_Domain = 22;
constexpr u32 dt_Select = 30;

// struct IOClipReq (devices/clipboard.h).
constexpr u32 io_ClipID = 48;
constexpr u32 dt_NominalHoriz = 54;
constexpr u32 dt_NominalVert = 58;
constexpr u32 dt_ObjName = 62;
constexpr u32 dt_FrameInfo = 90;
constexpr u32 dt_Special = 130;
constexpr u32 kStandInBytes = 246;
constexpr u32 si_Lock = 0;
constexpr u32 si_Flags = 46;
constexpr u32 si_TopVert = 50;
constexpr u32 si_VisVert = 54;
constexpr u32 si_TotVert = 58;
constexpr u32 si_OTopVert = 62;
constexpr u32 si_VertUnit = 66;
constexpr u32 si_TopHoriz = 70;
constexpr u32 si_VisHoriz = 74;
constexpr u32 si_TotHoriz = 78;
constexpr u32 DTSIF_HIGHLIGHT = 0x10;

Machine* g_machine = nullptr;

struct Seen {
    u32 method = 0;
    u32 run_depth = 0;
};

// What reached the stand-in datatypesclass.
struct StandIn {
    Boopsi* bo = nullptr;
    Exec* exec = nullptr;
    u32 cl = 0;
    std::vector<Seen> methods;
    // The tag pairs of every OM_NOTIFY.
    std::vector<std::vector<std::pair<u32, u32>>> notifies;

    u32 data(u32 object) const {
        Bus b(*g_machine);
        return object + b.r16(cl + cl_InstOffset);
    }
    u32 count(u32 method) const {
        u32 n = 0;
        for (const Seen& s : methods) {
            n += s.method == method ? 1 : 0;
        }
        return n;
    }
};

StandIn* g_stand_in = nullptr;
// What the stand-in answers DTM_FRAMEBOX with: datatypes.library 40.6 leaves
// a register as it is, 0 in the traces.
u32 g_frame_box_result = 0;
// Set, the stand-in's OM_GET of DTA_ObjName ends the run with a bus error.
bool g_fail_obj_name = false;

u32 stand_in_dispatch(StandIn& s, Machine& m, u32 cl, u32 object, u32 msg) {
    Bus b(m);
    const u32 method = b.r32(msg);
    s.methods.push_back(Seen{method, m.jit->run_depth()});
    switch (method) {
    case OM_NEW: {
        const u32 made = s.bo->call_super(cl, object, msg);
        if (made != 0) {
            const u32 data = s.data(made);
            b.w32(made + gg_SpecialInfo, data + dt_Special);
            LibraryCall args;
            args.a[0] = data + dt_Special;
            u32 d0 = 0;
            CHECK(s.exec->call_library(s.exec->exec_base(), exec_lvo::InitSemaphore, args, d0));
        }
        return made;
    }
    case OM_GET: {
        const u32 data = s.data(object);
        const u32 si = data + dt_Special;
        const u32 id = b.r32(msg + 4);
        const u32 storage = b.r32(msg + 8);
        u32 value = 0;
        switch (id) {
        case DTA_Domain:
            value = data + dt_Domain;
            break;
        case DTA_SelectDomain:
            value = (b.r32(si + si_Flags) & DTSIF_HIGHLIGHT) != 0 ? data + dt_Select : 0;
            break;
        case DTA_FrameInfo:
            value = data + dt_FrameInfo;
            break;
        case DTA_ObjName:
            if (g_fail_obj_name) {
                m.cpu.exit = ExitReason::BusError;
                return 0;
            }
            value = b.r32(data + dt_ObjName);
            break;
        case DTA_NominalHoriz:
            value = b.r32(data + dt_NominalHoriz);
            break;
        default:
            return s.bo->call_super(cl, object, msg);
        }
        b.w32(storage, value);
        return 1;
    }
    case OM_SET:
    case OM_UPDATE: {
        const u32 result = s.bo->call_super(cl, object, msg);
        const u32 data = s.data(object);
        const u32 si = data + dt_Special;
        u32 changed = 0;
        for (u32 item = b.r32(msg + 4); b.r32(item) != 0; item += 8) {
            const u32 value = b.r32(item + 4);
            switch (b.r32(item)) {
            case DTA_ObjName:
                b.w32(data + dt_ObjName, value);
                break;
            case DTA_NominalHoriz:
                b.w32(data + dt_NominalHoriz, value);
                break;
            case DTA_NominalVert:
                b.w32(data + dt_NominalVert, value);
                break;
            case DTA_TopVert:
                changed |= b.r32(si + si_TopVert) != value ? 1 : 0;
                b.w32(si + si_TopVert, value);
                break;
            case DTA_TopHoriz:
                changed |= b.r32(si + si_TopHoriz) != value ? 1 : 0;
                b.w32(si + si_TopHoriz, value);
                break;
            default:
                break;
            }
        }
        return result + changed;
    }
    case GM_LAYOUT:
    case DTM_PROCLAYOUT: {
        const u32 data = s.data(object);
        for (u32 i = 0; i < 8; i += 2) {
            b.w16(data + dt_Domain + i, b.r16(object + gg_LeftEdge + i));
        }
        return 1;
    }
    case DTM_FRAMEBOX:
        return g_frame_box_result;
    case OM_NOTIFY: {
        std::vector<std::pair<u32, u32>> pairs;
        for (u32 item = b.r32(msg + 4); b.r32(item) != 0; item += 8) {
            pairs.emplace_back(b.r32(item), b.r32(item + 4));
        }
        s.notifies.push_back(pairs);
        return s.bo->call_super(cl, object, msg);
    }
    default:
        return s.bo->call_super(cl, object, msg);
    }
}

void stand_in_entry(void* ctx, Machine& m) {
    StandIn& s = *static_cast<StandIn*>(ctx);
    const u32 result = stand_in_dispatch(s, m, m.cpu.a[0], m.cpu.a[2], m.cpu.a[1]);
    native::set_result(m, result);
}

// datatypes.library's DoAsyncLayout, done at once in the caller's task:
// DTM_ASYNCLAYOUT with the gpLayout's GadgetInfo and gpl_Initial.
u32 g_async_layouts = 0;
void do_async_layout(void*, Machine& m) {
    ++g_async_layouts;
    Bus b(m);
    const u32 object = m.cpu.a[0];
    const u32 layout = m.cpu.a[1];
    const u32 msg[] = {DTM_ASYNCLAYOUT, b.r32(layout + 4), b.r32(layout + 8)};
    Boopsi& bo = *g_stand_in->bo;
    bo.send(bo.class_of(object), object, msg, 3);
    native::set_result(m, 1);
}

// dos.library's Write(file D1, buffer D2, length D3), into g_written.
// g_during_write, when set, runs once at the next Write, as another task
// would while the file's handler takes the bytes.
std::vector<u8> g_written;
std::function<void()> g_during_write;
u32 g_write_file = 0;
// The lock dos_write finds held, as SS_NESTCOUNT of the semaphore here.
u32 g_watched_lock = 0;
u32 g_lock_nest_seen = 0;
void dos_write(void*, Machine& m) {
    Bus b(m);
    g_write_file = m.cpu.d[1];
    if (g_watched_lock != 0) {
        g_lock_nest_seen = b.r16(g_watched_lock + SS_NESTCOUNT);
    }
    for (u32 i = 0; i < m.cpu.d[3]; ++i) {
        g_written.push_back(static_cast<u8>(b.r8(m.cpu.d[2] + i)));
    }
    if (g_during_write) {
        const std::function<void()> during = std::move(g_during_write);
        g_during_write = nullptr;
        during();
    }
    native::set_result(m, m.cpu.d[3]);
}

// A stand-in clipboard.device: every request it takes is recorded, the
// bytes a CMD_WRITE puts at io_Offset are kept in one stream, and it
// completes at once, as the quick flag it was given says.
struct ClipState {
    struct Request {
        u16 command = 0;
        u32 offset = 0;
        u32 length = 0;
        u32 clip_id = 0;
    };
    std::vector<Request> requests;
    std::vector<u8> stream;
    u32 writes = 0;
    u32 fail_write = 0;  // the write to fail, counting from 1; 0 for none
    u32 open_calls = 0;
    u32 close_calls = 0;
    u32 last_unit = 0xFFFFFFFF;
    // The semaphore whose nest count each request records, 0 for none.
    u32 lock = 0;
    std::vector<i16> nests;
    bool open_fails = false;    // Open sets io_Error
    bool update_fails = false;  // CMD_UPDATE sets io_Error
    bool short_writes = false;  // CMD_WRITE takes a byte less than it is given
    bool end_in_open = false;   // Open ends the run
    bool end_in_io = false;     // BeginIO ends the run, holding the request
    std::function<void()> during_open;
};

void clip_open(void* ctx, Machine& m) {
    ClipState& s = *static_cast<ClipState*>(ctx);
    ++s.open_calls;
    s.last_unit = m.cpu.d[0];
    native::Bus b(m);
    if (s.during_open) {
        const std::function<void()> action = std::move(s.during_open);
        s.during_open = nullptr;
        action();
    }
    if (s.end_in_open) {
        m.cpu.exit = ExitReason::BusError;
        return;
    }
    b.w8(m.cpu.a[1] + io_Error, s.open_fails ? static_cast<u8>(IOERR_OPENFAIL) : 0);
}

void clip_close(void* ctx, Machine& m) {
    ClipState& s = *static_cast<ClipState*>(ctx);
    ++s.close_calls;
    native::set_result(m, 0);
}

void clip_begin_io(void* ctx, Machine& m) {
    ClipState& s = *static_cast<ClipState*>(ctx);
    native::Bus b(m);
    const u32 req = m.cpu.a[1];
    const u16 cmd = static_cast<u16>(b.r16(req + io_Command));
    const u32 offset = b.r32(req + io_Offset);
    u32 length = b.r32(req + io_Length);
    s.requests.push_back(ClipState::Request{cmd, offset, length,
                                            b.r32(req + io_ClipID)});
    if (s.lock != 0) {
        s.nests.push_back(static_cast<i16>(b.r16(s.lock + SS_NESTCOUNT)));
    }
    if (s.end_in_io) {
        m.cpu.exit = ExitReason::BusError;
        return;
    }
    if (cmd == CMD_WRITE) {
        ++s.writes;
        if (s.writes == s.fail_write) {
            b.w8(req + io_Error, 5);
            return;
        }
        if (s.short_writes && length != 0) {
            --length;
        }
        if (s.stream.size() < offset + length) {
            s.stream.resize(offset + length);
        }
        const u32 data = b.r32(req + io_Data);
        for (u32 i = 0; i < length; ++i) {
            s.stream[offset + i] = static_cast<u8>(b.r8(data + i));
        }
        b.w32(req + io_Actual, length);
        b.w32(req + io_Offset, offset + length);
        if (b.r32(req + io_ClipID) == 0) {
            b.w32(req + io_ClipID, s.requests.size());
        }
        b.w8(req + io_Error, 0);
        return;
    }
    b.w8(req + io_Error, cmd == CMD_UPDATE ? (s.update_fails ? 5 : 0)
                                           : static_cast<u8>(IOERR_NOCMD));
}

void make_clipboard(Exec& exec, ClipState& state) {
    static const NativeVector fns[] = {
        {clip_open, "Open"},   {clip_close, "Close"},     {nullptr, "Expunge"},
        {nullptr, "Reserved"}, {clip_begin_io, "BeginIO"}, {nullptr, "AbortIO"},
    };
    CHECK(exec.make_native_device("clipboard.device", 40, fns, 6, &state) != 0);
}

void put_code(GfxRig& r, u32 at, std::initializer_list<u16> words) {
    u32 p = at;
    for (const u16 w : words) {
        r.put16(p, w);
        p += 2;
    }
    r.jit.flush();
}

// The rig with the stand-ins, picture.datatype opened as datatypes.library
// opens a subclass's superclass, and a subclass in 68000 code that sends
// every method on with a JSR to its superclass's h_Entry.
struct Rig {
    GfxRig r;
    StandIn s;
    PictureDataType picture;
    u32 base = 0;
    u32 picture_class = 0;
    u32 sub = 0;

    explicit Rig(bool with_datatypes = true) {
        g_machine = &r.machine;
        g_stand_in = &s;
        g_async_layouts = 0;
        g_written.clear();
        Boopsi& bo = r.intuition.boopsi();
        s.bo = &bo;
        s.exec = &r.exec;
        if (with_datatypes) {
            const u16 id = r.jit.add_native(stand_in_entry, &s, "datatypesclass");
            put_code(r, kStandInStub, {static_cast<u16>(0xA000 | id), 0x4E75});
            r.str(kStandInName, "datatypesclass");
            s.cl = bo.make_class(kStandInName, 0, bo.gadget_class(), kStandInBytes, 0);
            r.put32(s.cl + h_Entry, kStandInStub);
            bo.add_class(s.cl);
            static NativeVector datatypes_fns[14] = {};
            datatypes_fns[13] = NativeVector{do_async_layout, "DoAsyncLayout"};
            CHECK(r.exec.make_native_library("datatypes.library", 40, datatypes_fns, 14) != 0);
        }
        static NativeVector dos_fns[8] = {};
        dos_fns[7] = NativeVector{dos_write, "Write"};
        CHECK(r.exec.make_native_library("dos.library", 40, dos_fns, 8) != 0);
        CHECK(picture.init(r.machine, r.exec, r.graphics, r.intuition));
        base = r.exec.open_library("datatypes/picture.datatype", 0);
        if (base == 0) {
            return;
        }
        picture_class = picture.class_ptr();
        put_code(r, kSuperCaller, {
                                      0x2F0B,          // move.l a3,-(sp)
                                      0x2068, 0x0018,  // movea.l cl_Super(a0),a0
                                      0x2668, 0x0008,  // movea.l h_Entry(a0),a3
                                      0x4E93,          // jsr (a3)
                                      0x265F,          // movea.l (sp)+,a3
                                      0x4E75,          // rts
                                  });
        sub = bo.make_class(0, 0, picture_class, 0, 0);
        r.put32(sub + h_Entry, kSuperCaller);
    }

    Boopsi& bo() { return r.intuition.boopsi(); }

    u32 get(u32 object, u32 attr) {
        r.put32(kStore, 0xDEADBEEF);
        CHECK(bo().get_attr(attr, object, kStore) != 0);
        return r.get32(kStore);
    }

    u32 set(u32 object, std::initializer_list<std::pair<u32, u32>> items, u32 ginfo = 0) {
        std::vector<std::pair<u32, u32>> all(items);
        all.emplace_back(0, 0);
        u32 at = kTags + 0x200;
        for (const auto& [tag, data] : all) {
            r.put32(at, tag);
            r.put32(at + 4, data);
            at += 8;
        }
        return bo().set_attrs(object, kTags + 0x200, ginfo);
    }

    u32 send(u32 object, std::initializer_list<u32> longs) {
        std::vector<u32> v(longs);
        return bo().send(bo().class_of(object), object, v.data(), static_cast<u32>(v.size()));
    }

    u32 alloc_bitmap(u32 width, u32 height, u32 depth, u32 friend_bm = 0) {
        r.cpu().d[0] = width;
        r.cpu().d[1] = height;
        r.cpu().d[2] = depth;
        r.cpu().d[3] = 1;
        r.cpu().a[0] = friend_bm;
        return r.result(Base::Graphics, graphics_lvo::AllocBitMap);
    }

    // A picture of width by height pixels and depth planes, made the way
    // ilbm.datatype makes one: pixel (x, y) is colour (x / 2 + y) mod
    // colours, whose colour is colours[i].
    u32 load(u32 width, u32 height, u32 depth, const std::vector<u32>& colours,
             u32 left = 0, u32 top = 0, u32* bitmap_out = nullptr) {
        r.str(kName, "pic");
        const u32 tags = r.tags(kTags, {{GA_Left, left}, {GA_Top, top}, {GA_Width, 200},
                                        {GA_Height, 100}, {GA_ID, 7}, {0, 0}});
        const u32 object = bo().new_object(sub, 0, tags);
        CHECK(object != 0);
        const u32 bmh = get(object, PDTA_BitMapHeader);
        CHECK(bmh != 0);
        r.put16(bmh, width);
        r.put16(bmh + 2, height);
        r.put8(bmh + 8, depth);
        r.put8(bmh + 10, 1);
        r.put8(bmh + 14, 10);
        r.put8(bmh + 15, 11);
        r.put16(bmh + 16, 320);
        r.put16(bmh + 18, 200);
        const u32 bm = alloc_bitmap(width, height, depth);
        CHECK(bm != 0);
        if (bitmap_out != nullptr) {
            *bitmap_out = bm;
        }
        const u32 bpr = r.get16(bm + bm_BytesPerRow);
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                const u32 index = (x / 2 + y) % colours.size();
                for (u32 plane = 0; plane < depth; ++plane) {
                    if (((index >> plane) & 1) != 0) {
                        const u32 at = r.get32(bm + bm_Planes + plane * 4) + y * bpr + x / 8;
                        r.put8(at, r.get8(at) | (0x80 >> (x & 7)));
                    }
                }
            }
        }
        set(object, {{DTA_ObjName, kName}, {DTA_NominalHoriz, width}, {DTA_NominalVert, height},
                     {PDTA_BitMap, bm}, {PDTA_ModeID, 0x8000}});
        set(object, {{PDTA_NumColors, static_cast<u32>(colours.size())}});
        set_palette(object, colours);
        return object;
    }

    void set_palette(u32 object, const std::vector<u32>& colours) {
        set(object, {{PDTA_NumColors, static_cast<u32>(colours.size())}});
        const u32 cmap = get(object, PDTA_ColorRegisters);
        const u32 cregs = get(object, PDTA_CRegs);
        CHECK(cmap != 0);
        CHECK(cregs != 0);
        for (u32 i = 0; i < colours.size(); ++i) {
            for (u32 k = 0; k < 3; ++k) {
                const u32 c = (colours[i] >> (16 - 8 * k)) & 0xFF;
                r.put8(cmap + i * 3 + k, c);
                r.put32(cregs + i * 12 + k * 4, c * 0x01010101u);
            }
        }
    }

    // A picture object for a subclass that sends its pixels, its header
    // filled in as ilbm.datatype does.
    u32 create(u32 width, u32 height, u32 depth, u32 masking = 0) {
        r.str(kName, "pic");
        const u32 tags = r.tags(kTags, {{GA_Left, 0}, {GA_Top, 0}, {GA_Width, 320},
                                        {GA_Height, 200}, {GA_ID, 7}, {0, 0}});
        const u32 object = bo().new_object(sub, 0, tags);
        CHECK(object != 0);
        const u32 bmh = get(object, PDTA_BitMapHeader);
        CHECK(bmh != 0);
        r.put16(bmh, width);
        r.put16(bmh + 2, height);
        r.put8(bmh + 8, depth);
        r.put8(bmh + 9, masking);
        r.put8(bmh + 10, 1);
        r.put8(bmh + 14, 10);
        r.put8(bmh + 15, 11);
        r.put16(bmh + 16, 320);
        r.put16(bmh + 18, 200);
        set(object, {{DTA_ObjName, kName}, {DTA_NominalHoriz, width},
                     {DTA_NominalVert, height}});
        return object;
    }

    u32 create_v43(u32 width, u32 height, u32 depth, u32 masking = 0) {
        const u32 object = create(width, height, depth, masking);
        set(object, {{PDTA_SourceMode, PMODE_V43}});
        return object;
    }

    u32 write_pixels(u32 object, u32 data, u32 format, u32 mod, u32 left, u32 top, u32 width,
                     u32 height) {
        return send(object, {PDTM_WRITEPIXELARRAY, data, format, mod, left, top, width, height});
    }

    u32 read_pixels(u32 object, u32 data, u32 format, u32 mod, u32 left, u32 top, u32 width,
                    u32 height) {
        return send(object, {PDTM_READPIXELARRAY, data, format, mod, left, top, width, height});
    }
};

u32 open_planar_screen(GfxRig& r, u32 depth) {
    const u32 tags = r.tags(kTags + 0x100, {{SA_Width, 320}, {SA_Height, 200}, {SA_Depth, depth},
                                            {0, 0}});
    const u32 screen = r.intuition.open_screen(0, tags);
    CHECK(screen != 0);
    return screen;
}

u32 open_window(GfxRig& r, u32 screen) {
    const u32 tags = r.tags(kTags + 0x180, {{WA_Left, 0}, {WA_Top, 0}, {WA_Width, 320},
                                            {WA_Height, 200}, {WA_CustomScreen, screen},
                                            {WA_Borderless, 1}, {0, 0}});
    const u32 window = r.intuition.open_window(0, tags);
    CHECK(window != 0);
    return window;
}

void set_colour(GfxRig& r, u32 screen, u32 pen, u32 rgb) {
    r.cpu().a[0] = screen + sc_ViewPort;
    r.cpu().d[0] = pen;
    r.cpu().d[1] = ((rgb >> 16) & 0xFF) * 0x01010101u;
    r.cpu().d[2] = ((rgb >> 8) & 0xFF) * 0x01010101u;
    r.cpu().d[3] = (rgb & 0xFF) * 0x01010101u;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetRGB32), ExitReason::Halt);
}

u32 planar_pixel(GfxRig& r, u32 bitmap, u32 x, u32 y) {
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    u32 pen = 0;
    for (u32 plane = 0; plane < r.get8(bitmap + bm_Depth); ++plane) {
        const u32 at = r.get32(bitmap + bm_Planes + plane * 4) + y * bpr + x / 8;
        pen |= ((r.get8(at) >> (7 - (x & 7))) & 1) << plane;
    }
    return pen;
}

u32 read_pixel(GfxRig& r, u32 rp, u32 x, u32 y) {
    r.cpu().a[1] = rp;
    r.cpu().d[0] = x;
    r.cpu().d[1] = y;
    return r.result(Base::Graphics, graphics_lvo::ReadPixel);
}

bool notified(const StandIn& s, u32 tag, u32 value) {
    for (const auto& pairs : s.notifies) {
        for (const auto& [t, v] : pairs) {
            if (t == tag && v == value) {
                return true;
            }
        }
    }
    return false;
}

// GM_LAYOUT as Intuition sends it, through the window's GadgetInfo.
u32 lay_out(Rig& t, u32 object, u32 window, u32 initial) {
    const u32 info = t.r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    const u32 result = t.send(object, {GM_LAYOUT, info, initial});
    t.r.intuition.free_gadget_info(info);
    return result;
}

void opens_as_the_class_datatypes_library_asks_for() {
    Rig t;
    CHECK(t.base != 0);
    CHECK_EQ(t.r.get16(t.base + LIB_VERSION), 60u);
    CHECK(t.r.read_str(t.r.get32(t.base + LN_NAME)) == "picture.datatype");
    CHECK(t.picture_class != 0);
    CHECK_EQ(t.bo().find_class_named("picture.datatype"), t.picture_class);
    CHECK_EQ(t.r.get32(t.picture_class + cl_Super), t.s.cl);
    CHECK_EQ(t.r.get32(t.picture_class + cl_UserData), t.base);
    CHECK_EQ(t.r.get16(t.picture_class + cl_InstOffset),
             ExtGadget_SIZEOF + kStandInBytes);
    // ObtainEngine, LVO -30, hands out the class.
    CHECK_EQ(t.r.call_at(t.base, 30), ExitReason::Halt);
    CHECK_EQ(t.r.cpu().d[0], t.picture_class);
    // Opened again, by its plain name too, it is the same library.
    CHECK_EQ(t.r.exec.open_library("PICTURE.DATATYPE", 0), t.base);
    CHECK_EQ(t.picture.class_ptr(), t.picture_class);
    CHECK_EQ(t.r.get16(t.base + LIB_OPENCNT), 2u);
}

void does_not_open_without_datatypesclass() {
    Rig t(false);
    CHECK_EQ(t.base, 0u);
    CHECK(gfx_test::logged("picture.datatype: no datatypesclass"));
}

void new_object_has_storage_for_its_subclass() {
    Rig t;
    const u32 tags = t.r.tags(kTags, {{0, 0}});
    const u32 object = t.bo().new_object(t.sub, 0, tags);
    CHECK(object != 0);
    const u32 bmh = t.get(object, PDTA_BitMapHeader);
    const u32 grab = t.get(object, PDTA_Grab);
    CHECK(bmh != 0);
    CHECK(grab != 0);
    CHECK(grab >= bmh + 20 || grab + 4 <= bmh);
    CHECK_EQ(t.get(object, PDTA_ModeID), 0xFFFFFFFFu);
    CHECK_EQ(t.get(object, PDTA_NumColors), 0u);
    CHECK_EQ(t.get(object, PDTA_BitMap), 0u);
    const u32 si = t.r.get32(object + gg_SpecialInfo);
    CHECK_EQ(t.r.get32(si + si_VertUnit), 1u);
    CHECK_EQ(t.r.get32(si + si_OTopVert), 0xFFFFFFFFu);
    // The methods it answers: no print yet.
    const u32 methods = t.get(object, DTA_Methods);
    std::vector<u32> list;
    for (u32 at = methods; t.r.get32(at) != 0xFFFFFFFF; at += 4) {
        list.push_back(t.r.get32(at));
    }
    CHECK_EQ(list.size(), 17u);
    CHECK_EQ(list.front(), OM_NEW);
    CHECK_EQ(list.back(), PDTM_READPIXELARRAY);
    bool copies = false;
    bool writes = false;
    bool reads = false;
    for (const u32 m : list) {
        copies = copies || m == DTM_COPY;
        writes = writes || m == PDTM_WRITEPIXELARRAY;
        reads = reads || m == PDTM_READPIXELARRAY;
    }
    CHECK(copies);
    CHECK(writes);
    CHECK(reads);
    // The V43 tags start at their V42 defaults.
    CHECK_EQ(t.get(object, PDTA_SourceMode), PMODE_V42);
    CHECK_EQ(t.get(object, PDTA_DestMode), PMODE_V42);
    CHECK_EQ(t.get(object, PDTA_UseFriendBitMap), 1u);
    CHECK_EQ(t.get(object, PDTA_MaskPlane), 0u);
    CHECK_EQ(t.get(object, PDTA_AlphaChannel), 0u);
    // The colour tables come with the number of colours, apart.
    t.set(object, {{PDTA_NumColors, 32}});
    CHECK_EQ(t.get(object, PDTA_NumColors), 32u);
    const u32 cmap = t.get(object, PDTA_ColorRegisters);
    const u32 cregs = t.get(object, PDTA_CRegs);
    const u32 gregs = t.get(object, PDTA_GRegs);
    CHECK(cmap != 0);
    CHECK(cregs >= cmap + 96);
    CHECK(gregs >= cregs + 384);
    CHECK(t.get(object, PDTA_ColorTable) >= gregs + 384);
    CHECK_EQ(t.r.get32(t.s.data(object) + dt_FrameInfo + 28), cregs);
    // A bitmap sets the frame's size and depth.
    const u32 bm = t.alloc_bitmap(48, 20, 3);
    t.set(object, {{PDTA_BitMap, bm}});
    const u32 info = t.s.data(object) + dt_FrameInfo;
    CHECK_EQ(t.r.get32(info + 12), 48u);
    CHECK_EQ(t.r.get32(info + 16), 20u);
    CHECK_EQ(t.r.get32(info + 20), 3u);
    t.bo().dispose_object(object);
}

// A method the class leaves to datatypesclass reaches it in the run of the
// 68000 code that sent it, one it answers after datatypesclass's answer
// in a run of its own.
void methods_it_leaves_go_on_without_a_run_of_their_own() {
    Rig t;
    const u32 object = t.bo().new_object(t.sub, 0, t.r.tags(kTags, {{0, 0}}));
    CHECK(object != 0);
    t.s.methods.clear();
    CHECK_EQ(t.get(object, DTA_Domain), t.s.data(object) + dt_Domain);
    CHECK_EQ(t.s.methods.size(), 1u);
    const u32 passed = t.s.methods.back().run_depth;
    t.r.put32(kMsg, 0);
    t.send(object, {DTM_FRAMEBOX, 0, 0, kMsg, 36, 0});
    CHECK(t.s.methods.size() >= 2);
    CHECK_EQ(t.s.methods[1].method, DTM_FRAMEBOX);
    CHECK_EQ(t.s.methods[1].run_depth, passed + 1);
    t.bo().dispose_object(object);
    CHECK_EQ(t.s.methods.back().method, OM_DISPOSE);
    CHECK_EQ(t.s.methods.back().run_depth, passed);
}

void first_layout_remaps_for_a_planar_screen() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 palette[] = {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00,
                           0x0000FF, 0x808080, 0xFFFF00, 0x00FFFF};
    for (u32 i = 0; i < 8; ++i) {
        set_colour(t.r, screen, i, palette[i]);
    }
    // Four colours: white, blue, a dark red between red and black, black.
    const u32 object = t.load(40, 10, 2, {0xFFFFFF, 0x0000FF, 0x900000, 0x000000});
    t.s.notifies.clear();
    CHECK(lay_out(t, object, window, 1) != 0);
    CHECK_EQ(g_async_layouts, 1u);
    CHECK_EQ(t.s.count(GM_LAYOUT), 1u);
    // Busy first, then the result of the layout.
    CHECK(t.s.notifies.size() >= 2);
    CHECK(t.s.notifies[0][0] == std::make_pair(GA_ID, 7u));
    CHECK(t.s.notifies[0][1] == std::make_pair(DTA_Busy, 1u));
    CHECK(notified(t.s, DTA_NominalVert, 10));
    CHECK(notified(t.s, DTA_NominalHoriz, 40));
    CHECK(notified(t.s, DTA_ErrorLevel, 0));
    CHECK(notified(t.s, DTA_Title, kName));
    const u32 dest = t.get(object, PDTA_DestBitMap);
    CHECK(dest != 0);
    CHECK_EQ(t.get(object, PDTA_BitMap), dest);
    CHECK_EQ(t.r.get8(dest + bm_Depth), 3u);
    const u32 table = t.get(object, PDTA_ColorTable);
    const u32 table2 = t.get(object, PDTA_ColorTable2);
    CHECK_EQ(t.r.get8(table), 1u);
    CHECK_EQ(t.r.get8(table + 1), 4u);
    CHECK_EQ(t.r.get8(table + 3), 0u);
    CHECK_EQ(t.get(object, PDTA_NumAlloc), 4u);
    // The dark red is far from every pen: its second pen mixes with red.
    const u32 red = t.r.get8(table + 2);
    const u32 red2 = t.r.get8(table2 + 2);
    CHECK(red == 0 || red == 2);
    CHECK(red2 == 0 || red2 == 2);
    CHECK(red != red2);
    CHECK_EQ(t.r.get8(table2), 1u);
    // GRegs holds the colour each index became.
    const u32 gregs = t.get(object, PDTA_GRegs);
    CHECK_EQ(t.r.get32(gregs + 12 * 1 + 8), 0xFFFFFFFFu);
    CHECK_EQ(t.r.get32(gregs + 12 * 1), 0u);
    // The pixels: the first pen on even squares, the second on odd ones.
    CHECK_EQ(planar_pixel(t.r, dest, 0, 0), 1u);
    CHECK_EQ(planar_pixel(t.r, dest, 2, 0), 4u);
    CHECK_EQ(planar_pixel(t.r, dest, 4, 0), red);
    CHECK_EQ(planar_pixel(t.r, dest, 5, 0), red2);
    CHECK_EQ(planar_pixel(t.r, dest, 6, 0), 0u);
    const u32 si = t.r.get32(object + gg_SpecialInfo);
    CHECK_EQ(t.r.get32(si + si_VisVert), 100u);
    CHECK_EQ(t.r.get32(si + si_TotVert), 10u);
    CHECK_EQ(t.r.get32(si + si_VisHoriz), 200u);
    CHECK_EQ(t.r.get32(si + si_TotHoriz), 40u);
    CHECK(gfx_test::logged("picture.datatype: 40x10x2 on 3 planes, 4 pens"));

    // A later layout keeps the remapped picture and sizes the view again.
    t.r.put16(object + gg_Height, 50);
    t.s.notifies.clear();
    lay_out(t, object, window, 0);
    CHECK_EQ(t.get(object, PDTA_DestBitMap), dest);
    CHECK_EQ(t.r.get32(si + si_VisVert), 50u);
    CHECK(!notified(t.s, DTA_NominalVert, 10));
    const u32 before = t.r.exec.free_bytes();
    t.bo().dispose_object(object);
    CHECK(t.r.exec.free_bytes() > before);
}

void sparse_table_limits_the_pens() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    set_colour(t.r, screen, 5, 0xFF0000);
    set_colour(t.r, screen, 6, 0x0000FF);
    const u32 object = t.load(16, 4, 1, {0xF00000, 0x0000E0});
    t.r.put8(kStore + 0x20, 6);
    t.r.put8(kStore + 0x21, 5);
    t.set(object, {{PDTA_NumSparse, 2}, {PDTA_SparseTable, kStore + 0x20}});
    lay_out(t, object, window, 1);
    const u32 table = t.get(object, PDTA_ColorTable);
    CHECK_EQ(t.r.get8(table), 5u);
    CHECK_EQ(t.r.get8(table + 1), 6u);
    CHECK_EQ(t.get(object, PDTA_NumAlloc), 0u);
    t.bo().dispose_object(object);
}

void without_remap_the_source_is_shown() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 object = t.load(16, 4, 2, {0, 0xFFFFFF, 0xFF0000, 0x00FF00});
    t.set(object, {{PDTA_Remap, 0}});
    lay_out(t, object, window, 1);
    const u32 dest = t.get(object, PDTA_DestBitMap);
    CHECK(dest != 0);
    CHECK_EQ(t.r.get8(dest + bm_Depth), 2u);
    CHECK_EQ(t.get(object, PDTA_NumAlloc), 0u);
    const u32 before = t.r.exec.free_bytes();
    t.bo().dispose_object(object);
    CHECK(t.r.exec.free_bytes() > before);
}

void render_draws_from_the_scroll_offsets_and_marks_the_selection() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 rp = t.r.get32(window + wd_RPort);
    const u32 palette[] = {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00};
    for (u32 i = 0; i < 4; ++i) {
        set_colour(t.r, screen, i, palette[i]);
    }
    const u32 object = t.load(64, 32, 2, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00}, 10, 20);
    // A domain smaller than the picture, which can scroll in it.
    t.r.put16(object + gg_Width, 32);
    t.r.put16(object + gg_Height, 16);
    lay_out(t, object, window, 1);
    const u32 si = t.r.get32(object + gg_SpecialInfo);
    t.r.put32(si + si_TopHoriz, 2);
    t.r.put32(si + si_TopVert, 1);
    const u32 info = t.r.intuition.make_gadget_info(window);
    t.s.methods.clear();
    t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
    CHECK_EQ(t.s.count(GM_RENDER), 1u);
    // Picture pixel (2, 1) is colour (1 + 1) = 2, at the domain's corner.
    CHECK_EQ(read_pixel(t.r, rp, 10, 20), 2u);
    CHECK_EQ(read_pixel(t.r, rp, 12, 20), 3u);
    CHECK_EQ(t.r.get32(si + si_OTopVert), 1u);
    // Offsets past the picture's edge stay inside it: the 32 by 16 domain
    // shows columns 32 to 63 and rows 16 to 31.
    t.r.put32(si + si_TopHoriz, 1000);
    t.r.put32(si + si_TopVert, 1000);
    t.send(object, {GM_RENDER, info, rp, GREDRAW_UPDATE});
    for (u32 y = 0; y < 16; ++y) {
        for (u32 x = 0; x < 32; ++x) {
            CHECK_EQ(read_pixel(t.r, rp, 10 + x, 20 + y), ((32 + x) / 2 + 16 + y) % 4);
        }
    }
    CHECK_EQ(read_pixel(t.r, rp, 42, 20), 0u);
    CHECK_EQ(read_pixel(t.r, rp, 10, 36), 0u);
    // The selection: pen 2 on one pixel in four, the pen and mode put back.
    t.r.put32(si + si_TopHoriz, 0);
    t.r.put32(si + si_TopVert, 0);
    const u32 data = t.s.data(object);
    t.r.put16(data + dt_Select, 4);
    t.r.put16(data + dt_Select + 2, 0);
    t.r.put16(data + dt_Select + 4, 8);
    t.r.put16(data + dt_Select + 6, 4);
    t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
    std::vector<u32> before;
    for (u32 y = 18; y < 26; ++y) {
        for (u32 x = 12; x < 24; ++x) {
            before.push_back(read_pixel(t.r, rp, x, y));
        }
    }
    t.r.put32(si + si_Flags, DTSIF_HIGHLIGHT);
    t.r.put8(rp + rp_FgPen, 1);
    t.send(object, {DTM_SELECT, info, 0, 0});
    // The box covers columns 14 to 21 and rows 20 to 23 of the window; the
    // stipple's rows alternate $4444 and $1111 from row 0 of the RastPort.
    u32 at = 0;
    for (u32 y = 18; y < 26; ++y) {
        for (u32 x = 12; x < 24; ++x, ++at) {
            const bool inside = x >= 14 && x < 22 && y >= 20 && y < 24;
            const bool dot = (y % 2 == 0 ? x % 4 == 1 : x % 4 == 3);
            CHECK_EQ(read_pixel(t.r, rp, x, y), inside && dot ? 2u : before[at]);
        }
    }
    CHECK_EQ(t.r.get8(rp + rp_FgPen), 1u);
    CHECK_EQ(t.r.get32(rp + rp_AreaPtrn), 0u);
    // Cleared, the picture is drawn again without it.
    t.send(object, {DTM_CLEARSELECTED, info});
    CHECK_EQ(t.r.get32(si + si_Flags) & DTSIF_HIGHLIGHT, 0u);
    at = 0;
    for (u32 y = 18; y < 26; ++y) {
        for (u32 x = 12; x < 24; ++x, ++at) {
            CHECK_EQ(read_pixel(t.r, rp, x, y), before[at]);
        }
    }
    // Neither goes to datatypesclass.
    CHECK_EQ(t.s.count(DTM_SELECT), 0u);
    t.r.intuition.free_gadget_info(info);
    t.bo().dispose_object(object);
}

void set_renders_when_the_view_moves_and_answers_0() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 object = t.load(64, 32, 2, {0, 0xFFFFFF, 0xFF0000, 0x00FF00});
    lay_out(t, object, window, 1);
    const u32 info = t.r.intuition.make_gadget_info(window);
    t.s.methods.clear();
    CHECK_EQ(t.set(object, {{DTA_TopVert, 3}}, info), 0u);
    CHECK_EQ(t.s.count(GM_RENDER), 1u);
    CHECK_EQ(t.set(object, {{DTA_TopVert, 3}}, info), 0u);
    CHECK_EQ(t.s.count(GM_RENDER), 1u);
    t.r.intuition.free_gadget_info(info);
    t.bo().dispose_object(object);
}

void frame_box_copies_the_frame_info() {
    Rig t;
    const u32 object = t.load(64, 32, 2, {0, 0xFFFFFF, 0xFF0000, 0x00FF00});
    for (u32 i = 0; i < 40; ++i) {
        t.r.put8(kMsg + 0x40 + i, 0xAA);
    }
    // datatypesclass's answer plus one, as the disk's class gives it.
    CHECK_EQ(t.send(object, {DTM_FRAMEBOX, 0, 0, kMsg + 0x40, 36, 0}), 1u);
    g_frame_box_result = 4;
    CHECK_EQ(t.send(object, {DTM_FRAMEBOX, 0, 0, kMsg + 0x40, 36, 0}), 5u);
    g_frame_box_result = 0;
    CHECK_EQ(t.r.get32(kMsg + 0x40 + 12), 64u);
    CHECK_EQ(t.r.get32(kMsg + 0x40 + 20), 2u);
    CHECK_EQ(t.r.get8(kMsg + 0x40 + 36), 0xAAu);
    for (u32 i = 0; i < 36; ++i) {
        t.r.put8(kMsg + 0x40 + i, 0xAA);
    }
    CHECK_EQ(t.send(object, {DTM_FRAMEBOX, 0, 0, kMsg + 0x40, 36, 1}), 1u);
    CHECK_EQ(t.r.get32(kMsg + 0x40 + 12), 0xAAAAAAAAu);
    t.bo().dispose_object(object);
}

void deep_screen_gets_the_colours_themselves() {
    Rig t;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 tags = t.r.tags(kTags + 0x100, {{SA_DisplayID, display_modes::hombre_id(0, 2)},
                                              {SA_Depth, 24}, {0, 0}});
    const u32 screen = t.r.intuition.open_screen(0, tags);
    CHECK(screen != 0);
    const u32 window = open_window(t.r, screen);
    const u32 object = t.load(40, 10, 2, {0x102030, 0xFFFFFF, 0x900000, 0x00FF00});
    lay_out(t, object, window, 1);
    const u32 dest = t.get(object, PDTA_DestBitMap);
    const DeepBitmap* deep = t.r.graphics.deep(dest);
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Argb32);
    CHECK_EQ(t.r.get32(deep->pixels), 0xFF102030u);
    CHECK_EQ(t.r.get32(deep->pixels + 4 * 4), 0xFF900000u);
    CHECK_EQ(t.r.get32(deep->pixels + 4 * 5), 0xFF900000u);
    CHECK_EQ(t.r.get32(deep->pixels + deep->bytes_per_row), 0xFFFFFFFFu);
    CHECK_EQ(t.get(object, PDTA_NumAlloc), 0u);
    const u32 gregs = t.get(object, PDTA_GRegs);
    CHECK_EQ(t.r.get32(gregs + 24), 0x90909090u);
    CHECK(gfx_test::logged("picture.datatype: 40x10x2 on a deep bitmap of 32 bits"));
    // Drawn into the deep window.
    const u32 rp = t.r.get32(window + wd_RPort);
    const u32 info = t.r.intuition.make_gadget_info(window);
    t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
    const DeepBitmap* shown = t.r.graphics.deep(t.r.get32(rp + rp_BitMap));
    CHECK(shown != nullptr);
    CHECK_EQ(t.r.get32(shown->pixels) & 0xFFFFFF, 0x102030u);
    t.r.intuition.free_gadget_info(info);
    t.bo().dispose_object(object);
    display_modes::configure_hombre(0, 0, 0);
}

u32 be32(const std::vector<u8>& v, u32 at) {
    return (u32{v[at]} << 24) | (u32{v[at + 1]} << 16) | (u32{v[at + 2]} << 8) | v[at + 3];
}

// The offset of a chunk's data in an ILBM file, 0 if it has none.
u32 chunk(const std::vector<u8>& file, const char* id, u32& size) {
    for (u32 at = 12; at + 8 <= file.size();) {
        size = be32(file, at + 4);
        if (std::memcmp(&file[at], id, 4) == 0) {
            return at + 8;
        }
        at += 8 + size + (size & 1);
    }
    return 0;
}

// A true colour ILBM read back plane by plane: its header's corner and
// size, its pixels as RGBA and its mask rows, when it has them.
struct TrueColour {
    u32 width = 0;
    u32 height = 0;
    u32 left = 0;
    u32 top = 0;
    bool masked = false;
    std::vector<u8> mask;
    std::vector<u8> rgba;
};

TrueColour read_true_colour(const std::vector<u8>& file) {
    TrueColour out;
    ilbm::Reader reader;
    CHECK(ilbm::open(file.data(), file.size(), reader));
    CHECK(reader.true_colour());
    out.width = reader.header.width;
    out.height = reader.header.height;
    out.left = static_cast<u32>(reader.header.left);
    out.top = static_cast<u32>(reader.header.top);
    out.masked = reader.header.masking == ilbm::kMaskHasMask;
    const u32 row_bytes = reader.row_bytes();
    out.mask.assign(out.height * row_bytes, 0);
    out.rgba.assign(out.width * out.height * 4, 255);
    std::vector<u8> planes(24 * row_bytes);
    for (u32 y = 0; y < out.height; ++y) {
        for (u32 plane = 0; plane < 24; ++plane) {
            u8* mask = out.masked && plane == 23 ? out.mask.data() + y * row_bytes : nullptr;
            CHECK(reader.read_row(planes.data() + plane * row_bytes, mask));
        }
        for (u32 x = 0; x < out.width; ++x) {
            u32 red = 0;
            u32 green = 0;
            u32 blue = 0;
            const u32 shift = 7 - (x & 7);
            for (u32 plane = 0; plane < 8; ++plane) {
                red |= ((planes[plane * row_bytes + x / 8] >> shift) & 1u) << plane;
                green |= ((planes[(8 + plane) * row_bytes + x / 8] >> shift) & 1u) << plane;
                blue |= ((planes[(16 + plane) * row_bytes + x / 8] >> shift) & 1u) << plane;
            }
            u8* pixel = out.rgba.data() + (static_cast<usize>(y) * out.width + x) * 4;
            pixel[0] = static_cast<u8>(red);
            pixel[1] = static_cast<u8>(green);
            pixel[2] = static_cast<u8>(blue);
            if (out.masked) {
                const bool set = ((out.mask[y * row_bytes + x / 8] >> (7 - (x & 7))) & 1u) != 0;
                pixel[3] = set ? 255 : 0;
            }
        }
    }
    return out;
}

void write_saves_an_ilbm_of_the_source() {
    Rig t;
    const u32 object = t.load(20, 3, 2, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00});
    CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 1u);
    CHECK_EQ(g_write_file, 0x1234u);
    CHECK(gfx_test::logged("picture.datatype: wrote 20x3x2"));
    const std::vector<u8>& f = g_written;
    CHECK(f.size() > 12);
    CHECK_EQ(be32(f, 0), 0x464F524Du);
    CHECK_EQ(be32(f, 4), f.size() - 8);
    CHECK_EQ(be32(f, 12), 0x424D4844u);  // BMHD first
    u32 size = 0;
    const u32 bmhd = chunk(f, "BMHD", size);
    CHECK_EQ(f[bmhd + 1], 20u);
    CHECK_EQ(f[bmhd + 3], 3u);
    CHECK_EQ(f[bmhd + 8], 2u);
    CHECK_EQ(f[bmhd + 10], 1u);
    CHECK_EQ(f[bmhd + 14], 10u);
    const u32 camg = chunk(f, "CAMG", size);
    CHECK(camg != 0);
    CHECK_EQ(be32(f, camg), 0x8000u);
    const u32 cmap = chunk(f, "CMAP", size);
    CHECK_EQ(size, 12u);
    CHECK_EQ(f[cmap + 3], 0xFFu);
    CHECK_EQ(f[cmap + 6], 0xFFu);
    const u32 name = chunk(f, "NAME", size);
    CHECK_EQ(size, 4u);
    CHECK(std::memcmp(&f[name], "pic", 4) == 0);
    const u32 body = chunk(f, "BODY", size);
    CHECK(body != 0);
    // Row 0, plane 0: colours 0 0 1 1 2 2 3 3 ...: bits 0011 0011 ...
    std::vector<u8> unpacked;
    for (u32 i = body; i < body + size;) {
        const i8 n = static_cast<i8>(f[i++]);
        if (n >= 0) {
            for (i32 k = 0; k <= n; ++k) {
                unpacked.push_back(f[i++]);
            }
        } else {
            for (i32 k = 0; k < 1 - n; ++k) {
                unpacked.push_back(f[i]);
            }
            ++i;
        }
    }
    CHECK_EQ(unpacked.size(), 3u * 2u * 4u);
    CHECK_EQ(unpacked[0], 0x33u);
    CHECK_EQ(unpacked[4], 0x0Fu);  // plane 1 of row 0

    // A selection is written alone.
    g_written.clear();
    const u32 si = t.r.get32(object + gg_SpecialInfo);
    const u32 data = t.s.data(object);
    t.r.put16(data + dt_Select, 2);
    t.r.put16(data + dt_Select + 2, 1);
    t.r.put16(data + dt_Select + 4, 8);
    t.r.put16(data + dt_Select + 6, 2);
    t.r.put32(si + si_Flags, DTSIF_HIGHLIGHT);
    CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 1u);
    const u32 cut = chunk(g_written, "BMHD", size);
    CHECK_EQ(g_written[cut + 1], 8u);
    CHECK_EQ(g_written[cut + 3], 2u);
    t.bo().dispose_object(object);
}

void copy_writes_the_selected_ilbm_to_the_clipboard() {
    Rig t;
    ClipState clip;
    make_clipboard(t.r.exec, clip);
    const u32 object = t.load(20, 3, 2, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00});
    const u32 before = t.r.exec.free_bytes();
    // The DTSpecialInfo's lock is held, shared, while the clip is written,
    // and given back after.
    const u32 lock = t.r.get32(object + gg_SpecialInfo) + si_Lock;
    clip.lock = lock;
    CHECK_EQ(t.send(object, {DTM_COPY, 0}), 1u);
    CHECK(gfx_test::logged("picture.datatype: copied 20x3x2"));
    CHECK_EQ(clip.nests.size(), 2u);
    for (const i16 nest : clip.nests) {
        CHECK(nest >= 1);
    }
    CHECK_EQ(t.r.get16(lock + SS_NESTCOUNT), 0u);
    clip.lock = 0;
    CHECK_EQ(clip.open_calls, 1u);
    CHECK_EQ(clip.last_unit, 0u);
    CHECK_EQ(clip.close_calls, 1u);
    // One buffer of ILBM, then the update that ends the clip.
    CHECK_EQ(clip.requests.size(), 2u);
    CHECK_EQ(clip.requests[0].command, static_cast<u16>(CMD_WRITE));
    CHECK_EQ(clip.requests[0].offset, 0u);
    CHECK_EQ(clip.requests[0].clip_id, 0u);
    CHECK_EQ(clip.requests[0].length, clip.stream.size());
    CHECK_EQ(clip.requests[1].command, static_cast<u16>(CMD_UPDATE));
    CHECK(clip.requests[1].clip_id != 0u);
    ilbm::Reader reader;
    CHECK(ilbm::open(clip.stream.data(), clip.stream.size(), reader));
    CHECK_EQ(reader.header.width, 20u);
    CHECK_EQ(reader.header.height, 3u);
    CHECK_EQ(reader.header.depth, 2u);
    CHECK_EQ(reader.header.left, 0);
    CHECK_EQ(reader.header.top, 0);
    CHECK_EQ(reader.colour_count, 4u);
    // Row 0, plane 0: colours 0 0 1 1 2 2 3 3 ...
    u8 row[ilbm::row_bytes(20)];
    CHECK(reader.read_row(row));
    CHECK_EQ(row[0], 0x33u);
    // A selection is written alone, with its corner in the header.
    clip.requests.clear();
    clip.stream.clear();
    clip.writes = 0;
    const u32 si = t.r.get32(object + gg_SpecialInfo);
    const u32 data = t.s.data(object);
    t.r.put16(data + dt_Select, 2);
    t.r.put16(data + dt_Select + 2, 1);
    t.r.put16(data + dt_Select + 4, 8);
    t.r.put16(data + dt_Select + 6, 2);
    t.r.put32(si + si_Flags, DTSIF_HIGHLIGHT);
    CHECK_EQ(t.send(object, {DTM_COPY, 0}), 1u);
    CHECK(gfx_test::logged("picture.datatype: copied 8x2x2"));
    ilbm::Reader cut;
    CHECK(ilbm::open(clip.stream.data(), clip.stream.size(), cut));
    CHECK_EQ(cut.header.width, 8u);
    CHECK_EQ(cut.header.height, 2u);
    CHECK_EQ(cut.header.left, 2);
    CHECK_EQ(cut.header.top, 1);
    CHECK_EQ(t.r.exec.free_bytes(), before);
    t.bo().dispose_object(object);
}

void copy_writes_every_source_kind() {
    {
        Rig t;
        ClipState clip;
        make_clipboard(t.r.exec, clip);
        const u32 object = t.create_v43(20, 3, 2);
        t.set_palette(object, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00});
        for (u32 y = 0; y < 3; ++y) {
            for (u32 x = 0; x < 20; ++x) {
                t.r.put8(kPixels + y * 20 + x, static_cast<u8>((x / 2 + y) % 4));
            }
        }
        CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 20, 0, 0, 20, 3), 1u);
        CHECK_EQ(t.send(object, {DTM_COPY, 0}), 1u);
        CHECK(gfx_test::logged("picture.datatype: copied 20x3x2"));
        ilbm::Reader reader;
        CHECK(ilbm::open(clip.stream.data(), clip.stream.size(), reader));
        CHECK_EQ(reader.header.depth, 2u);
        CHECK_EQ(reader.colour_count, 4u);
        u8 row[ilbm::row_bytes(20)];
        CHECK(reader.read_row(row));
        CHECK_EQ(row[0], 0x33u);
        t.bo().dispose_object(object);
    }
    {
        Rig t;
        ClipState clip;
        make_clipboard(t.r.exec, clip);
        constexpr u32 kW = 9;
        constexpr u32 kH = 3;
        const u32 object = t.create_v43(kW, kH, 24, 4);
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                const u32 at = (y * kW + x) * 4;
                t.r.put8(kPixels + at, x == 2 && y == 1 ? 0 : 255);
                t.r.put8(kPixels + at + 1, static_cast<u8>(x * 23 + y * 5));
                t.r.put8(kPixels + at + 2, static_cast<u8>(y * 41 + x * 7));
                t.r.put8(kPixels + at + 3, static_cast<u8>(x * 13 + y * 29));
            }
        }
        CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, kW * 4, 0, 0, kW, kH), 1u);
        const u32 before = t.r.exec.free_bytes();
        CHECK_EQ(t.send(object, {DTM_COPY, 0}), 1u);
        CHECK(gfx_test::logged("picture.datatype: copied 9x3x24"));
        ilbm::Reader reader;
        CHECK(ilbm::open(clip.stream.data(), clip.stream.size(), reader));
        CHECK(reader.true_colour());
        CHECK_EQ(reader.header.masking, 1u);
        u8 row[ilbm::row_bytes(kW)];
        u8 mask[ilbm::row_bytes(kW)];
        for (u32 y = 0; y < kH; ++y) {
            for (u32 plane = 0; plane < ilbm::kTrueColourDepth; ++plane) {
                CHECK(reader.read_row(row, mask));
            }
        }
        CHECK_EQ(t.r.exec.free_bytes(), before);
        t.bo().dispose_object(object);
    }
}

void copy_without_a_clipboard_device_fails() {
    Rig t;
    const u32 object = t.load(20, 3, 2, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00});
    const u32 before = t.r.exec.free_bytes();
    CHECK_EQ(t.send(object, {DTM_COPY, 0}), 0u);
    CHECK(gfx_test::logged("picture.datatype: could not write, no clipboard.device"));
    CHECK(gfx_test::logged("exec: no device clipboard.device"));
    CHECK_EQ(t.r.exec.free_bytes(), before);
    t.bo().dispose_object(object);
}

void a_clipboard_write_that_fails_still_ends_the_clip() {
    Rig t;
    ClipState clip;
    make_clipboard(t.r.exec, clip);
    std::vector<u32> colours(256);
    for (u32 i = 0; i < colours.size(); ++i) {
        colours[i] = i * 0x010101;
    }
    u32 bitmap = 0;
    const u32 object = t.load(400, 200, 8, colours, 0, 0, &bitmap);
    // Bytes no run compresses: the ILBM takes several buffers.
    const u32 bpr = t.r.get16(bitmap + bm_BytesPerRow);
    u32 seed = 0x12345678;
    for (u32 plane = 0; plane < 8; ++plane) {
        const u32 at = t.r.get32(bitmap + bm_Planes + plane * 4);
        for (u32 i = 0; i < bpr * 200; ++i) {
            seed = seed * 1103515245u + 12345u;
            t.r.put8(at + i, seed >> 24);
        }
    }
    const u32 before = t.r.exec.free_bytes();
    clip.fail_write = 2;
    CHECK_EQ(t.send(object, {DTM_COPY, 0}), 0u);
    CHECK(gfx_test::logged("picture.datatype: could not write, a clipboard write failed"));
    CHECK(clip.requests.size() > 2u);
    CHECK_EQ(clip.requests[0].command, static_cast<u16>(CMD_WRITE));
    CHECK_EQ(clip.requests[1].command, static_cast<u16>(CMD_WRITE));
    CHECK_EQ(clip.requests[1].offset, clip.requests[0].length);
    CHECK_EQ(clip.requests.back().command, static_cast<u16>(CMD_UPDATE));
    CHECK_EQ(clip.stream.size(), clip.requests[0].length);
    // A first write that fails leaves no clip to end.
    clip.requests.clear();
    clip.stream.clear();
    clip.writes = 0;
    clip.fail_write = 1;
    gfx_test::g_lines.clear();
    CHECK_EQ(t.send(object, {DTM_COPY, 0}), 0u);
    CHECK(gfx_test::logged("picture.datatype: could not write, a clipboard write failed"));
    CHECK_EQ(clip.requests.size(), 1u);
    CHECK_EQ(clip.requests[0].command, static_cast<u16>(CMD_WRITE));
    CHECK_EQ(t.r.exec.free_bytes(), before);
    t.bo().dispose_object(object);
}

// The source is read once clipboard.device is open: one replaced while
// the device opened, by another task, is copied as it is now.
void copy_reads_the_source_once_the_clipboard_is_open() {
    Rig t;
    ClipState clip;
    make_clipboard(t.r.exec, clip);
    const u32 object = t.create_v43(20, 3, 2);
    t.set_palette(object, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00});
    for (u32 i = 0; i < 20 * 3; ++i) {
        t.r.put8(kPixels + i, 1);
        t.r.put8(kPixels2 + i, 3);
    }
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 20, 0, 0, 20, 3), 1u);
    // The freed buffer is had again at once and filled.
    u32 again = 0;
    clip.during_open = [&] {
        t.set(object, {{PDTA_SourceMode, PMODE_V42}});
        t.set(object, {{PDTA_SourceMode, PMODE_V43}});
        again = t.r.exec.raw_alloc(20 * 3, MEMF_CLEAR);
        for (u32 i = 0; again != 0 && i < 20 * 3; ++i) {
            t.r.put8(again + i, 0x5A);
        }
        CHECK_EQ(t.write_pixels(object, kPixels2, PBPAFMT_LUT8, 20, 0, 0, 20, 3), 1u);
    };
    CHECK_EQ(t.send(object, {DTM_COPY, 0}), 1u);
    CHECK(!clip.during_open);
    CHECK(again != 0);
    CHECK(gfx_test::logged("picture.datatype: copied 20x3x2"));
    ilbm::Reader reader;
    CHECK(ilbm::open(clip.stream.data(), clip.stream.size(), reader));
    u8 row[ilbm::row_bytes(20)];
    for (u32 plane = 0; plane < 2; ++plane) {
        CHECK(reader.read_row(row));
        CHECK_EQ(row[0], 0xFFu);
        CHECK_EQ(row[1], 0xFFu);
    }
    t.r.exec.raw_free(again, 20 * 3);
    t.bo().dispose_object(object);
}

// A clipboard.device that refuses the open is not closed; an update or a
// write that fails, a write the device takes only part of, or an open
// that could not be made, fails the copy with its reason.
void a_clipboard_that_fails_fails_the_copy() {
    const auto run = [](void (*setup)(ClipState&), const char* why, u32 closes) {
        Rig t;
        ClipState clip;
        make_clipboard(t.r.exec, clip);
        const u32 object = t.load(20, 3, 2, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00});
        const u32 lock = t.r.get32(object + gg_SpecialInfo) + si_Lock;
        const u32 before = t.r.exec.free_bytes();
        setup(clip);
        gfx_test::g_lines.clear();
        CHECK_EQ(t.send(object, {DTM_COPY, 0}), 0u);
        CHECK(gfx_test::logged(why));
        CHECK(!gfx_test::logged("picture.datatype: copied 20x3x2"));
        CHECK_EQ(clip.close_calls, closes);
        CHECK_EQ(t.r.get16(lock + SS_NESTCOUNT), 0u);
        CHECK_EQ(t.r.exec.free_bytes(), before);
        t.bo().dispose_object(object);
        return clip;
    };
    const ClipState refused = run([](ClipState& c) { c.open_fails = true; },
                                  "picture.datatype: could not write, no clipboard.device", 0);
    CHECK(refused.requests.empty());
    const ClipState update = run([](ClipState& c) { c.update_fails = true; },
                                 "picture.datatype: could not write, the clipboard update failed",
                                 1);
    CHECK_EQ(update.requests.size(), 2u);
    CHECK_EQ(update.requests.back().command, static_cast<u16>(CMD_UPDATE));
    const ClipState part = run([](ClipState& c) { c.short_writes = true; },
                               "picture.datatype: could not write, a clipboard write failed", 1);
    // The clip it started is ended all the same.
    CHECK_EQ(part.requests.size(), 2u);
    CHECK_EQ(part.requests.back().command, static_cast<u16>(CMD_UPDATE));
}

// A run that ends in clipboard.device leaves it alone: no close, and the
// request and port that the device may hold stay where they are.
void a_run_that_ends_in_the_clipboard_leaves_its_request() {
    for (const bool in_open : {true, false}) {
        Rig t;
        ClipState clip;
        make_clipboard(t.r.exec, clip);
        const u32 object = t.load(20, 3, 2, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00});
        const u32 before = t.r.exec.free_bytes();
        clip.end_in_open = in_open;
        clip.end_in_io = !in_open;
        gfx_test::g_lines.clear();
        CHECK_EQ(t.send(object, {DTM_COPY, 0}), 0u);
        CHECK_EQ(t.r.cpu().exit, ExitReason::BusError);
        CHECK_EQ(clip.close_calls, 0u);
        if (in_open) {
            CHECK(gfx_test::logged(
                "picture.datatype: could not write, clipboard.device could not be opened"));
        }
        // The IOClipReq at least is still taken.
        CHECK(before - t.r.exec.free_bytes() >= 52u);
    }
}

void dispose_gives_back_what_the_object_took() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    // One object made, laid out and freed first, so that what stays (the
    // class's own memory, the screen's DrawInfo) is out of the count.
    const u32 first = t.load(8, 2, 1, {0, 0xFFFFFF});
    lay_out(t, first, window, 1);
    t.bo().dispose_object(first);
    const u32 before = t.r.exec.free_bytes();
    const u32 object = t.load(64, 32, 2, {0, 0xFFFFFF, 0x900000, 0x00FF00});
    lay_out(t, object, window, 1);
    CHECK(t.get(object, PDTA_NumAlloc) != 0);
    t.bo().dispose_object(object);
    CHECK_EQ(t.r.exec.free_bytes(), before);
}


// A picture neither laid out yet nor drawn while the layout holds it: the
// DTSIF_LAYOUT flag or the lock held by another task leaves the window as
// it is, and GM_RENDER still reaches datatypesclass.
void drawing_waits_for_no_layout() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 rp = t.r.get32(window + wd_RPort);
    const u32 object = t.load(64, 32, 2, {0, 0xFFFFFF, 0xFF0000, 0x00FF00}, 10, 20);
    lay_out(t, object, window, 1);
    const u32 si = t.r.get32(object + gg_SpecialInfo);
    const u32 info = t.r.intuition.make_gadget_info(window);
    const u32 pen = planar_pixel(t.r, t.get(object, PDTA_DestBitMap), 2, 0);
    CHECK(pen != 0);
    t.s.methods.clear();
    t.r.put32(si + si_Flags, 1);
    t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
    CHECK_EQ(read_pixel(t.r, rp, 12, 20), 0u);
    t.r.put32(si + si_Flags, 0);
    t.r.put32(si + SS_OWNER, 0x7000);
    t.r.put16(si + SS_NESTCOUNT, 1);
    t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
    CHECK_EQ(read_pixel(t.r, rp, 12, 20), 0u);
    CHECK_EQ(t.s.count(GM_RENDER), 2u);
    t.r.put32(si + SS_OWNER, 0);
    t.r.put16(si + SS_NESTCOUNT, 0);
    t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
    CHECK_EQ(read_pixel(t.r, rp, 12, 20), pen);
    CHECK_EQ(t.r.get16(si + SS_NESTCOUNT), 0u);
    // DTM_WRITE holds the lock while it writes, so that no layout frees
    // the source under it.
    g_watched_lock = si;
    CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 1u);
    g_watched_lock = 0;
    CHECK_EQ(g_lock_nest_seen, 1u);
    CHECK_EQ(t.r.get16(si + SS_NESTCOUNT), 0u);
    t.r.intuition.free_gadget_info(info);
    t.bo().dispose_object(object);
}

// A destination that cannot be had leaves the picture unremapped and says
// so in the layout's notification.
void a_failed_remap_is_reported() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 object = t.load(40, 10, 2, {0, 0xFFFFFF, 0x900000, 0x00FF00});
    const u32 bmh = t.get(object, PDTA_BitMapHeader);
    t.r.put16(bmh, 0x7FFF);
    t.r.put16(bmh + 2, 0x7FFF);
    t.s.notifies.clear();
    lay_out(t, object, window, 1);
    CHECK_EQ(t.get(object, PDTA_DestBitMap), 0u);
    CHECK(notified(t.s, DTA_ErrorLevel, 20));
    CHECK(notified(t.s, DTA_ErrorNumber, 103));
    CHECK(gfx_test::logged("picture.datatype: 32767x32767x2 not remapped, error 103"));
    // A layout without the GadgetInfo's screen and with PDTA_Remap set
    // makes nothing and reports nothing wrong.
    const u32 info = t.r.intuition.make_gadget_info(window);
    t.r.put16(bmh, 40);
    t.r.put16(bmh + 2, 10);
    t.s.notifies.clear();
    CHECK_EQ(t.send(object, {DTM_ASYNCLAYOUT, 0, 1}), 1u);
    CHECK_EQ(t.get(object, PDTA_DestBitMap), 0u);
    CHECK(notified(t.s, DTA_ErrorLevel, 0));
    t.r.intuition.free_gadget_info(info);
    t.bo().dispose_object(object);
}

void free_source_bitmap_frees_the_source_after_the_remap() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 first = t.load(8, 2, 1, {0, 0xFFFFFF});
    lay_out(t, first, window, 1);
    t.bo().dispose_object(first);
    const u32 before = t.r.exec.free_bytes();
    const u32 object = t.load(64, 32, 2, {0, 0xFFFFFF, 0x900000, 0x00FF00});
    t.set(object, {{PDTA_FreeSourceBitMap, 1}});
    const u32 holding = t.r.exec.free_bytes();
    lay_out(t, object, window, 1);
    const u32 dest = t.get(object, PDTA_DestBitMap);
    CHECK(dest != 0);
    // The source's two planes and its BitMap went; the destination's three
    // planes came.
    CHECK(t.r.exec.free_bytes() < holding);
    // Nothing is left to save.
    CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 0u);
    CHECK(gfx_test::logged("picture.datatype: could not write, no planar source bitmap"));
    // A second first layout has no source to remap and keeps what it has.
    lay_out(t, object, window, 1);
    CHECK_EQ(t.get(object, PDTA_DestBitMap), dest);
    t.bo().dispose_object(object);
    CHECK_EQ(t.r.exec.free_bytes(), before);
}

// Without remapping, a PDTA_Screen deeper than the picture gets a copy of
// the screen's depth; the picture's own pens stay.
void without_remap_a_deeper_screen_gets_a_copy() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 object = t.load(16, 4, 2, {0, 0xFFFFFF, 0xFF0000, 0x00FF00});
    t.set(object, {{PDTA_Remap, 0}, {PDTA_Screen, screen}});
    lay_out(t, object, window, 1);
    const u32 dest = t.get(object, PDTA_DestBitMap);
    CHECK(dest != 0);
    CHECK_EQ(t.r.get8(dest + bm_Depth), 3u);
    for (u32 x = 0; x < 16; ++x) {
        CHECK_EQ(planar_pixel(t.r, dest, x, 1), (x / 2 + 1) % 4);
    }
    CHECK_EQ(t.get(object, PDTA_NumAlloc), 0u);
    t.bo().dispose_object(object);
}

u32 open_hombre_screen(Rig& t, u32 depth_code) {
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 tags = t.r.tags(kTags + 0x100,
                              {{SA_DisplayID, display_modes::hombre_id(0, depth_code)},
                               {SA_Depth, 8}, {0, 0}});
    const u32 screen = t.r.intuition.open_screen(0, tags);
    CHECK(screen != 0);
    return screen;
}

// A chunky screen of pens gets pens; one of 16 bits each pixel's colour.
void lut8_and_rgb16_screens() {
    {
        Rig t;
        const u32 screen = open_hombre_screen(t, 0);
        const u32 window = open_window(t.r, screen);
        const u32 object = t.load(40, 10, 2, {0x102030, 0xFFFFFF, 0x900000, 0x00FF00});
        lay_out(t, object, window, 1);
        const DeepBitmap* deep = t.r.graphics.deep(t.get(object, PDTA_DestBitMap));
        CHECK(deep != nullptr);
        CHECK(deep->fmt == PixFmt::Lut8);
        CHECK(t.get(object, PDTA_NumAlloc) != 0);
        const u32 table = t.get(object, PDTA_ColorTable);
        CHECK_EQ(t.r.get8(deep->pixels), t.r.get8(table));
        CHECK_EQ(t.r.get8(deep->pixels + 2), t.r.get8(table + 1));
        t.bo().dispose_object(object);
        display_modes::configure_hombre(0, 0, 0);
    }
    {
        Rig t;
        const u32 screen = open_hombre_screen(t, 1);
        const u32 window = open_window(t.r, screen);
        const u32 object = t.load(40, 10, 2, {0x102030, 0xFFFFFF, 0x900000, 0x00FF00});
        lay_out(t, object, window, 1);
        const DeepBitmap* deep = t.r.graphics.deep(t.get(object, PDTA_DestBitMap));
        CHECK(deep != nullptr);
        CHECK(deep->fmt == PixFmt::Rgb16);
        CHECK_EQ(t.r.get16(deep->pixels), encode_rgb(PixFmt::Rgb16, 0x10, 0x20, 0x30));
        CHECK_EQ(t.r.get16(deep->pixels + 2 * 4), encode_rgb(PixFmt::Rgb16, 0x90, 0, 0));
        CHECK_EQ(t.get(object, PDTA_NumAlloc), 0u);
        CHECK(gfx_test::logged("picture.datatype: 40x10x2 on a deep bitmap of 16 bits"));
        t.bo().dispose_object(object);
        display_modes::configure_hombre(0, 0, 0);
    }
}

// A picture with a mask plane is written without one, and a selection
// keeps its corner in the header.
void write_drops_the_mask_and_keeps_the_corner() {
    Rig t;
    const u32 object = t.load(20, 3, 2, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00});
    t.r.put8(t.get(object, PDTA_BitMapHeader) + 9, 1);
    const u32 si = t.r.get32(object + gg_SpecialInfo);
    const u32 data = t.s.data(object);
    t.r.put16(data + dt_Select, 3);
    t.r.put16(data + dt_Select + 2, 1);
    t.r.put16(data + dt_Select + 4, 5);
    t.r.put16(data + dt_Select + 6, 2);
    t.r.put32(si + si_Flags, DTSIF_HIGHLIGHT);
    CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 1u);
    u32 size = 0;
    const u32 bmhd = chunk(g_written, "BMHD", size);
    CHECK_EQ(g_written[bmhd + 1], 5u);
    CHECK_EQ(g_written[bmhd + 3], 2u);
    CHECK_EQ(g_written[bmhd + 5], 3u);
    CHECK_EQ(g_written[bmhd + 7], 1u);
    CHECK_EQ(g_written[bmhd + 9], 0u);
    const u32 body = chunk(g_written, "BODY", size);
    std::vector<u8> rows;
    for (u32 i = body; i < body + size;) {
        const i8 n = static_cast<i8>(g_written[i++]);
        if (n >= 0) {
            for (i32 k = 0; k <= n; ++k) {
                rows.push_back(g_written[i++]);
            }
        } else {
            for (i32 k = 0; k < 1 - n; ++k) {
                rows.push_back(g_written[i]);
            }
            ++i;
        }
    }
    CHECK_EQ(rows.size(), 8u);
    for (u32 y = 0; y < 2; ++y) {
        for (u32 x = 0; x < 5; ++x) {
            u32 index = 0;
            for (u32 plane = 0; plane < 2; ++plane) {
                index |= ((rows[(y * 2 + plane) * 2 + x / 8] >> (7 - (x & 7))) & 1) << plane;
            }
            CHECK_EQ(index, ((x + 3) / 2 + y + 1) % 4);
        }
    }
    t.bo().dispose_object(object);
}

// A true colour source is written as twenty-four planes of red, green and
// blue, with a mask plane only when the written rectangle has a pixel below
// half alpha; a selection writes its own corner and size.
void write_saves_a_true_colour_ilbm() {
    constexpr u32 kW = 9;
    constexpr u32 kH = 3;
    const auto colour = [](u32 x, u32 y) {
        return (u32{x * 23 + y * 5} << 16) | (u32{y * 41 + x * 7} << 8) |
               u32{x * 13 + y * 29};
    };
    const auto alpha_at = [](u32 x, u32 y) {
        if (x == 2 && y == 1) {
            return 0u;
        }
        if (x == 5 && y == 0) {
            return 64u;
        }
        if (x == 7 && y == 2) {
            return 192u;
        }
        return 255u;
    };
    for (const bool clear : {false, true}) {
        Rig t;
        const u32 object = t.create_v43(kW, kH, 24, 4);
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                const u32 at = (y * kW + x) * 4;
                const u32 rgb = colour(x, y);
                t.r.put8(kPixels + at, static_cast<u8>(clear ? alpha_at(x, y) : 255u));
                t.r.put8(kPixels + at + 1, static_cast<u8>(rgb >> 16));
                t.r.put8(kPixels + at + 2, static_cast<u8>(rgb >> 8));
                t.r.put8(kPixels + at + 3, static_cast<u8>(rgb));
            }
        }
        CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, kW * 4, 0, 0, kW, kH), 1u);
        g_written.clear();
        CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 1u);
        CHECK(gfx_test::logged("picture.datatype: wrote 9x3x24"));
        u32 size = 0;
        const u32 bmhd = chunk(g_written, "BMHD", size);
        CHECK_EQ(g_written[bmhd + 8], 24u);
        CHECK_EQ(g_written[bmhd + 9], clear ? 1u : 0u);
        CHECK_EQ(chunk(g_written, "CMAP", size), 0u);
        const TrueColour read = read_true_colour(g_written);
        CHECK_EQ(read.width, kW);
        CHECK_EQ(read.height, kH);
        CHECK_EQ(read.left, 0u);
        CHECK_EQ(read.top, 0u);
        CHECK_EQ(read.masked, clear);
        const u32 row_bytes = ilbm::row_bytes(kW);
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                const u32 at = (y * kW + x) * 4;
                const u32 rgb = colour(x, y);
                CHECK_EQ(read.rgba[at], static_cast<u8>(rgb >> 16));
                CHECK_EQ(read.rgba[at + 1], static_cast<u8>(rgb >> 8));
                CHECK_EQ(read.rgba[at + 2], static_cast<u8>(rgb));
                const u32 alpha = clear ? alpha_at(x, y) : 255u;
                CHECK_EQ(read.rgba[at + 3], alpha >= 128 ? 255u : 0u);
                if (clear) {
                    const bool set =
                        ((read.mask[y * row_bytes + x / 8] >> (7 - (x & 7))) & 1u) != 0;
                    CHECK_EQ(set, alpha >= 128);
                }
            }
        }
        CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0, 0, 0}), 0u);
        CHECK(gfx_test::logged("picture.datatype: could not write, no file"));
        t.bo().dispose_object(object);
    }

    // A selection writes only its part, and a clear pixel outside it makes
    // no mask plane; one inside does.
    Rig t;
    constexpr u32 sW = 8;
    constexpr u32 sH = 4;
    const u32 object = t.create_v43(sW, sH, 24, 4);
    for (u32 y = 0; y < sH; ++y) {
        for (u32 x = 0; x < sW; ++x) {
            const u32 at = (y * sW + x) * 4;
            const u32 rgb = colour(x, y);
            t.r.put8(kPixels + at, x == 0 && y == 0 ? 0u : 255u);
            t.r.put8(kPixels + at + 1, static_cast<u8>(rgb >> 16));
            t.r.put8(kPixels + at + 2, static_cast<u8>(rgb >> 8));
            t.r.put8(kPixels + at + 3, static_cast<u8>(rgb));
        }
    }
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, sW * 4, 0, 0, sW, sH), 1u);
    const u32 data = t.s.data(object);
    t.r.put16(data + dt_Select, 2);
    t.r.put16(data + dt_Select + 2, 1);
    t.r.put16(data + dt_Select + 4, 4);
    t.r.put16(data + dt_Select + 6, 2);
    const u32 si = t.r.get32(object + gg_SpecialInfo);
    t.r.put32(si + si_Flags, DTSIF_HIGHLIGHT);
    g_written.clear();
    CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 1u);
    TrueColour read = read_true_colour(g_written);
    CHECK_EQ(read.left, 2u);
    CHECK_EQ(read.top, 1u);
    CHECK_EQ(read.width, 4u);
    CHECK_EQ(read.height, 2u);
    CHECK(!read.masked);
    for (u32 y = 0; y < 2; ++y) {
        for (u32 x = 0; x < 4; ++x) {
            const u32 at = (y * 4 + x) * 4;
            const u32 rgb = colour(2 + x, 1 + y);
            CHECK_EQ(read.rgba[at], static_cast<u8>(rgb >> 16));
            CHECK_EQ(read.rgba[at + 1], static_cast<u8>(rgb >> 8));
            CHECK_EQ(read.rgba[at + 2], static_cast<u8>(rgb));
            CHECK_EQ(read.rgba[at + 3], 255u);
        }
    }
    // Pixel (3, 2) lies in the selection and becomes clear.
    t.r.put8(kPixels + (2 * sW + 3) * 4, 0);
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, sW * 4, 0, 0, sW, sH), 1u);
    g_written.clear();
    CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 1u);
    read = read_true_colour(g_written);
    CHECK(read.masked);
    CHECK_EQ(read.rgba[(1 * 4 + 1) * 4 + 3], 0u);
    CHECK_EQ(read.rgba[0 * 4 + 3], 255u);
    t.bo().dispose_object(object);
}

// A display mode the database does not have becomes the best one that
// shows the picture; the frame takes its properties.
void an_unknown_mode_becomes_the_best_one() {
    Rig t;
    const u32 object = t.load(40, 10, 2, {0, 0xFFFFFF, 0xFF0000, 0x00FF00});
    t.set(object, {{PDTA_ModeID, 0x7FF00000}});
    const u32 mode = t.get(object, PDTA_ModeID);
    CHECK(mode != 0x7FF00000u);
    CHECK(mode != 0xFFFFFFFFu);
    const u32 info = t.s.data(object) + dt_FrameInfo;
    CHECK(t.r.get32(info + 4) != 0);  // fri_Resolution
    t.bo().dispose_object(object);
}

void a_replaced_bitmap_is_freed() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 first = t.load(8, 2, 1, {0, 0xFFFFFF});
    lay_out(t, first, window, 1);
    t.bo().dispose_object(first);
    const u32 before = t.r.exec.free_bytes();
    const u32 object = t.load(64, 32, 2, {0, 0xFFFFFF, 0x900000, 0x00FF00});
    // Shown as it is, the destination is the bitmap that goes.
    t.set(object, {{PDTA_Remap, 0}});
    lay_out(t, object, window, 1);
    CHECK(t.get(object, PDTA_DestBitMap) != 0);
    t.set(object, {{PDTA_BitMap, t.alloc_bitmap(64, 32, 2)}});
    CHECK_EQ(t.get(object, PDTA_DestBitMap), 0u);
    t.bo().dispose_object(object);
    CHECK_EQ(t.r.exec.free_bytes(), before);
}

// A run that ends inside a call the class makes stays ended: nothing the
// class does after it runs, and nothing is notified.
void an_ended_run_stays_ended() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 object = t.load(16, 4, 1, {0, 0xFFFFFF});
    const u32 info = t.r.intuition.make_gadget_info(window);
    g_fail_obj_name = true;
    t.s.notifies.clear();
    t.s.methods.clear();
    CHECK_EQ(t.send(object, {DTM_ASYNCLAYOUT, info, 1}), 0u);
    g_fail_obj_name = false;
    CHECK_EQ(t.r.cpu().exit, ExitReason::BusError);
    CHECK_EQ(t.s.notifies.size(), 0u);
    CHECK_EQ(t.s.count(OM_GET), 1u);
    CHECK_EQ(t.get(object, PDTA_DestBitMap), 0u);
    t.r.intuition.free_gadget_info(info);
}

void put_bytes(GfxRig& r, u32 at, std::initializer_list<u8> bytes) {
    for (const u8 byte : bytes) {
        r.put8(at++, byte);
    }
}

void v43_attributes_are_stored_and_answered() {
    Rig t;
    const u32 object = t.create(4, 4, 8);
    CHECK_EQ(t.get(object, PDTA_SourceMode), PMODE_V42);
    CHECK_EQ(t.get(object, PDTA_DestMode), PMODE_V42);
    CHECK_EQ(t.get(object, PDTA_UseFriendBitMap), 1u);
    t.set(object, {{PDTA_SourceMode, PMODE_V43}, {PDTA_DestMode, PMODE_V43},
                   {PDTA_UseFriendBitMap, 0}});
    CHECK_EQ(t.get(object, PDTA_SourceMode), PMODE_V43);
    CHECK_EQ(t.get(object, PDTA_DestMode), PMODE_V43);
    CHECK_EQ(t.get(object, PDTA_UseFriendBitMap), 0u);
    // OM_UPDATE stores them too.
    const u32 tags = t.r.tags(kTags + 0x100, {{PDTA_DestMode, PMODE_V42}, {0, 0}});
    t.send(object, {OM_UPDATE, tags, 0});
    CHECK_EQ(t.get(object, PDTA_DestMode), PMODE_V42);
    // The direct pixel buffer and the dirty frame tags are ignored.
    t.set(object, {{PDTA_ObtainPixelBuffer, kPixels}, {PDTA_SubClassRendersAll, 1}});
    CHECK_EQ(t.get(object, PDTA_SourceMode), PMODE_V43);
    t.bo().dispose_object(object);
}

void pixel_writes_need_v43_and_stay_inside() {
    Rig t;
    const u32 object = t.create(4, 2, 8);
    for (u32 i = 0; i < 8; ++i) {
        t.r.put8(kPixels + i, static_cast<u8>(i));
    }
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 2), 0u);
    CHECK_EQ(t.get(object, PDTA_NumColors), 0u);
    t.set(object, {{PDTA_SourceMode, PMODE_V43}});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 2), 1u);
    // The first indexed write made the 256 colours, and the frame is the
    // buffer's.
    CHECK_EQ(t.get(object, PDTA_NumColors), 256u);
    const u32 info = t.s.data(object) + dt_FrameInfo;
    CHECK_EQ(t.r.get32(info + 12), 4u);
    CHECK_EQ(t.r.get32(info + 16), 2u);
    CHECK_EQ(t.r.get32(info + 20), 8u);
    // RGB has no place in indexed storage.
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_RGB, 12, 0, 0, 4, 2), 0u);
    // The rectangle and its rows stay inside the buffer.
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 1, 0, 4, 2), 0u);
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 2, 0, 0, 4, 2), 0u);
    CHECK_EQ(t.write_pixels(object, 0, PBPAFMT_LUT8, 4, 0, 0, 4, 2), 0u);
    t.bo().dispose_object(object);
}

void indexed_writes_keep_indexes_and_make_a_grey_palette() {
    Rig t;
    const u32 object = t.create_v43(4, 2, 8);
    t.set_palette(object, {0x000000, 0xFF0000, 0x00FF00, 0xFFFFFF});
    put_bytes(t.r, kPixels, {0, 1, 2, 3, 3, 2, 1, 0});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 2), 1u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 4, 0, 0, 4, 2), 1u);
    for (u32 i = 0; i < 8; ++i) {
        CHECK_EQ(t.r.get8(kPixels2 + i), t.r.get8(kPixels + i));
    }
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGBA, 16, 0, 0, 4, 2), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 0u);          // index 0, black
    CHECK_EQ(t.r.get8(kPixels2 + 4), 0xFFu);   // index 1, red
    CHECK_EQ(t.r.get8(kPixels2 + 8), 0u);      // index 2, green
    CHECK_EQ(t.r.get8(kPixels2 + 9), 0xFFu);
    CHECK_EQ(t.r.get8(kPixels2 + 12), 0xFFu);  // index 3, white
    CHECK_EQ(t.r.get8(kPixels2 + 7), 0xFFu);   // alpha
    // A first GREY8 write makes the indexed source a 256 grey ramp.
    put_bytes(t.r, kPixels, {0, 64, 128, 255, 255, 128, 64, 0});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_GREY8, 4, 0, 0, 4, 2), 1u);
    CHECK_EQ(t.get(object, PDTA_NumColors), 256u);
    const u32 cmap = t.get(object, PDTA_ColorRegisters);
    CHECK_EQ(t.r.get8(cmap), 0u);
    CHECK_EQ(t.r.get8(cmap + 64 * 3), 64u);
    CHECK_EQ(t.r.get8(cmap + 128 * 3 + 2), 128u);
    CHECK_EQ(t.r.get8(cmap + 255 * 3 + 1), 255u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 4, 0, 0, 4, 2), 1u);
    CHECK_EQ(t.r.get8(kPixels2 + 1), 64u);
    t.bo().dispose_object(object);
}

void true_colour_writes_store_argb() {
    Rig t;
    const u32 object = t.create_v43(4, 1, 24, 4);
    put_bytes(t.r, kPixels, {10, 20, 30, 40, 50, 60, 70, 80, 90, 1, 2, 3});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_RGB, 12, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_ARGB, 16, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 0xFFu);
    CHECK_EQ(t.r.get8(kPixels2 + 1), 10u);
    CHECK_EQ(t.r.get8(kPixels2 + 3), 30u);
    CHECK_EQ(t.r.get8(kPixels2 + 15), 3u);
    // RGBA keeps its alpha, ARGB its own order.
    put_bytes(t.r, kPixels, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_RGBA, 16, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGBA, 16, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2 + 3), 4u);
    CHECK_EQ(t.r.get8(kPixels2 + 7), 8u);
    put_bytes(t.r, kPixels, {9, 11, 12, 13, 10, 21, 22, 23, 11, 31, 32, 33, 12, 41, 42, 43});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, 16, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_ARGB, 16, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 9u);
    CHECK_EQ(t.r.get8(kPixels2 + 4), 10u);
    CHECK_EQ(t.r.get8(kPixels2 + 8), 11u);
    // LUT8 goes through the colour registers, GREY8 through grey.
    t.set_palette(object, {0x112233, 0x445566, 0x778899, 0xAABBCC});
    put_bytes(t.r, kPixels, {0, 1, 2, 3});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGB, 12, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 0x11u);
    CHECK_EQ(t.r.get8(kPixels2 + 3), 0x44u);
    CHECK_EQ(t.r.get8(kPixels2 + 6), 0x77u);
    put_bytes(t.r, kPixels, {0, 85, 170, 255});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_GREY8, 4, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGB, 12, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 0u);
    CHECK_EQ(t.r.get8(kPixels2 + 3), 85u);
    CHECK_EQ(t.r.get8(kPixels2 + 6), 170u);
    CHECK_EQ(t.r.get8(kPixels2 + 11), 255u);
    t.bo().dispose_object(object);
}

void header_changes_reallocate_the_buffer() {
    Rig t;
    const u32 object = t.create_v43(2, 2, 8);
    put_bytes(t.r, kPixels, {0, 1, 2, 3});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 2, 0, 0, 2, 2), 1u);
    const u32 info = t.s.data(object) + dt_FrameInfo;
    CHECK_EQ(t.r.get32(info + 12), 2u);
    const u32 bmh = t.get(object, PDTA_BitMapHeader);
    t.r.put16(bmh, 4);
    t.r.put16(bmh + 2, 4);
    for (u32 i = 0; i < 16; ++i) {
        t.r.put8(kPixels + i, static_cast<u8>(i));
    }
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 4), 1u);
    CHECK_EQ(t.r.get32(info + 12), 4u);
    CHECK_EQ(t.r.get32(info + 16), 4u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 4, 0, 0, 4, 4), 1u);
    CHECK_EQ(t.r.get8(kPixels2 + 15), 15u);
    // Deeper, the same write makes ARGB storage.
    t.r.put8(bmh + 8, 24);
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_RGB, 12, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get32(info + 20), 24u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGBA, 16, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2 + 3), 0xFFu);
    // A buffer that cannot be had, or would not fit its arithmetic.
    t.r.put16(bmh, 0xFFFF);
    t.r.put16(bmh + 2, 0xFFFF);
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 0, 0, 1, 1), 0u);
    t.r.put16(bmh, 0x4000);
    t.r.put16(bmh + 2, 0x4000);
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 0, 0, 1, 1), 0u);
    t.bo().dispose_object(object);
}

void writes_and_reads_refuse_unreadable_memory() {
    {
        Rig t;
        const u32 object = t.create_v43(4, 1, 8);
        CHECK_EQ(t.write_pixels(object, kTestGuestBytes - 2, PBPAFMT_LUT8, 4, 0, 0, 4, 1),
                 0u);
        CHECK_EQ(t.r.cpu().exit, ExitReason::BusError);
    }
    {
        Rig t;
        const u32 object = t.create_v43(4, 1, 8);
        put_bytes(t.r, kPixels, {0, 1, 2, 3});
        CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 1), 1u);
        CHECK_EQ(t.read_pixels(object, kTestGuestBytes - 1, PBPAFMT_LUT8, 4, 0, 0, 4, 1),
                 0u);
        CHECK_EQ(t.r.cpu().exit, ExitReason::BusError);
    }
}

void reads_need_a_source_and_stay_inside() {
    Rig t;
    const u32 object = t.create(4, 4, 8);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGB, 12, 0, 0, 4, 4), 0u);
    t.set(object, {{PDTA_SourceMode, PMODE_V43}});
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGB, 12, 0, 0, 4, 4), 0u);
    for (u32 i = 0; i < 16; ++i) {
        t.r.put8(kPixels + i, static_cast<u8>(i));
    }
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 4), 1u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 4, 0, 0, 4, 4), 1u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 4, 1, 0, 4, 4), 0u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 4, 0, 1, 4, 4), 0u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 2, 0, 0, 4, 4), 0u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGB, 12, 0, 0, 4, 4), 1u);
    // A true colour source has no index to give.
    const u32 argb = t.create_v43(4, 1, 24);
    put_bytes(t.r, kPixels, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
    CHECK_EQ(t.write_pixels(argb, kPixels, PBPAFMT_RGB, 12, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.read_pixels(argb, kPixels2, PBPAFMT_LUT8, 4, 0, 0, 4, 1), 0u);
    CHECK_EQ(t.read_pixels(argb, kPixels2, PBPAFMT_GREY8, 4, 0, 0, 4, 1), 1u);
    t.bo().dispose_object(argb);
    t.bo().dispose_object(object);
}

// The caller's array starts at the rectangle's first pixel, wherever in
// the picture the rectangle lies.
void pixel_arrays_start_at_the_rectangle() {
    Rig t;
    const u32 object = t.create_v43(4, 4, 8);
    put_bytes(t.r, kPixels, {1, 2, 0, 0, 3, 4});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 1, 2, 2, 2), 1u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 4, 0, 0, 4, 4), 1u);
    for (u32 i = 0; i < 16; ++i) {
        const u32 expected = i == 9 ? 1u : i == 10 ? 2u : i == 13 ? 3u : i == 14 ? 4u : 0u;
        CHECK_EQ(t.r.get8(kPixels2 + i), expected);
    }
    t.r.put32(kPixels2, 0);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 0, 1, 3, 2, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 3u);
    CHECK_EQ(t.r.get8(kPixels2 + 1), 4u);
    t.bo().dispose_object(object);
}

void planar_reads_use_the_colour_registers_and_alpha() {
    Rig t;
    const u32 object = t.load(4, 2, 2, {0x112233, 0x445566, 0x778899, 0xAABBCC});
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGB, 12, 0, 0, 4, 2), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 0x11u);
    CHECK_EQ(t.r.get8(kPixels2 + 6), 0x44u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGB, 12, 0, 1, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 0x44u);
    CHECK_EQ(t.r.get8(kPixels2 + 6), 0x77u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_GREY8, 4, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 30u);
    CHECK_EQ(t.r.get8(kPixels2 + 1), 30u);
    CHECK_EQ(t.r.get8(kPixels2 + 2), 81u);
    CHECK_EQ(t.r.get8(kPixels2 + 3), 81u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 4, 0, 0, 4, 2), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 0u);
    CHECK_EQ(t.r.get8(kPixels2 + 2), 1u);
    // A transparent index is see-through.
    const u32 bmh = t.get(object, PDTA_BitMapHeader);
    t.r.put8(bmh + 9, 2);
    t.r.put16(bmh + 12, 1);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGBA, 16, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2 + 3), 0xFFu);
    CHECK_EQ(t.r.get8(kPixels2 + 11), 0u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_ARGB, 16, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2), 0xFFu);
    CHECK_EQ(t.r.get8(kPixels2 + 8), 0u);
    // No source at all.
    t.set(object, {{PDTA_ClassBitMap, 0}});
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGB, 12, 0, 0, 4, 1), 0u);
    t.bo().dispose_object(object);
}

void a_true_colour_picture_lays_out_on_argb32() {
    Rig t;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 tags = t.r.tags(kTags + 0x100, {{SA_DisplayID, display_modes::hombre_id(0, 2)},
                                              {SA_Depth, 24}, {0, 0}});
    const u32 screen = t.r.intuition.open_screen(0, tags);
    CHECK(screen != 0);
    set_colour(t.r, screen, 0, 0x0000FF);
    const u32 window = open_window(t.r, screen);
    const u32 object = t.create_v43(4, 2, 24, 4);
    put_bytes(t.r, kPixels,
              {0x80, 0x11, 0x22, 0x33, 0x00, 0x44, 0x55, 0x66, 0xFF, 0x77, 0x88, 0x99, 0x40,
               0xAA, 0xBB, 0xCC, 0xFF, 0x01, 0x02, 0x03, 0x80, 0xFF, 0xFF, 0xFF, 0x00, 0x00,
               0x00, 0x00, 0xFF, 0x80, 0x80, 0x80});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, 16, 0, 0, 4, 2), 1u);
    CHECK_EQ(t.get(object, PDTA_AlphaChannel), 1u);
    lay_out(t, object, window, 1);
    const DeepBitmap* deep = t.r.graphics.deep(t.get(object, PDTA_DestBitMap));
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Argb32);
    CHECK_EQ(t.r.get32(deep->pixels), 0x80112233u);
    CHECK_EQ(t.r.get32(deep->pixels + 4), 0x00445566u);
    CHECK_EQ(t.r.get32(deep->pixels + 8), 0xFF778899u);
    CHECK_EQ(t.r.get32(deep->pixels + 12), 0x40AABBCCu);
    CHECK_EQ(t.get(object, PDTA_NumAlloc), 0u);
    // The alpha is kept in the destination; the mask plane, for those who
    // draw the picture themselves, has the pixels of at least half alpha.
    const u32 mask = t.get(object, PDTA_MaskPlane);
    CHECK(mask != 0);
    CHECK_EQ(t.r.get8(mask), 0xA0u);
    CHECK_EQ(t.r.get8(mask + 2), 0xD0u);
    // Rendering blends the destination over the window, which was erased
    // to pen 0 first.
    const u32 rp = t.r.get32(window + wd_RPort);
    const u32 info = t.r.intuition.make_gadget_info(window);
    t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
    const DeepBitmap* shown = t.r.graphics.deep(t.r.get32(rp + rp_BitMap));
    CHECK(shown != nullptr);
    CHECK_EQ(t.r.get32(shown->pixels), 0xFF091199u);
    CHECK_EQ(t.r.get32(shown->pixels + 4), 0xFF0000FFu);
    CHECK_EQ(t.r.get32(shown->pixels + 8), 0xFF778899u);
    CHECK_EQ(t.r.get32(shown->pixels + 12), 0xFF2B2FF2u);
    t.r.intuition.free_gadget_info(info);
    t.bo().dispose_object(object);
    display_modes::configure_hombre(0, 0, 0);
}

void a_true_colour_picture_lays_out_on_rgb16() {
    Rig t;
    const u32 screen = open_hombre_screen(t, 1);
    const u32 window = open_window(t.r, screen);
    const u32 object = t.create_v43(4, 1, 24);
    put_bytes(t.r, kPixels, {0x11, 0x22, 0x33, 0x80, 0x40, 0x80, 0xFF, 0xFF, 0xFF, 0x00,
                             0x00, 0x00});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_RGB, 12, 0, 0, 4, 1), 1u);
    lay_out(t, object, window, 1);
    const DeepBitmap* deep = t.r.graphics.deep(t.get(object, PDTA_DestBitMap));
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Rgb16);
    CHECK_EQ(t.r.get16(deep->pixels), remap::rgb16(0x11, 0x22, 0x33, 0, 0));
    CHECK_EQ(t.r.get16(deep->pixels + 2), remap::rgb16(0x80, 0x40, 0x80, 1, 0));
    CHECK_EQ(t.r.get16(deep->pixels + 4), remap::rgb16(0xFF, 0xFF, 0xFF, 2, 0));
    CHECK_EQ(t.r.get16(deep->pixels + 6), remap::rgb16(0x00, 0x00, 0x00, 3, 0));
    t.bo().dispose_object(object);
    display_modes::configure_hombre(0, 0, 0);
}

void a_true_colour_picture_lays_out_on_palette_screens() {
    for (const u32 depth : {8u, 2u}) {
        Rig t;
        const u32 screen = open_planar_screen(t.r, depth);
        const u32 window = open_window(t.r, screen);
        const u32 object = t.create_v43(4, 2, 24);
        put_bytes(t.r, kPixels,
                  {0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0xFF, 0x00,
                   0x00, 0x00, 0xFF, 0x12, 0x34, 0x56, 0x80, 0x80, 0x80, 0x11, 0x22, 0x33});
        CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_RGB, 12, 0, 0, 4, 2), 1u);
        lay_out(t, object, window, 1);
        const u32 dest = t.get(object, PDTA_DestBitMap);
        CHECK_EQ(t.r.get8(dest + bm_Depth), depth);
        const u32 levels = remap::levels(depth);
        CHECK_EQ(t.get(object, PDTA_NumColors), levels * levels * levels);
        const u32 info = t.s.data(object) + dt_FrameInfo;
        CHECK_EQ(t.r.get32(info + 28), t.get(object, PDTA_CRegs));
        const u32 cregs = t.get(object, PDTA_CRegs);
        for (u32 i = 0; i < levels * levels * levels; ++i) {
            u8 red = 0, green = 0, blue = 0;
            remap::cube_colour(i, levels, red, green, blue);
            CHECK_EQ(t.r.get32(cregs + i * 12) >> 24, static_cast<u32>(red));
            CHECK_EQ(t.r.get32(cregs + i * 12 + 4) >> 24, static_cast<u32>(green));
            CHECK_EQ(t.r.get32(cregs + i * 12 + 8) >> 24, static_cast<u32>(blue));
        }
        const u32 table = t.get(object, PDTA_ColorTable);
        const u32 table2 = t.get(object, PDTA_ColorTable2);
        for (u32 y = 0; y < 2; ++y) {
            for (u32 x = 0; x < 4; ++x) {
                const u32 at = (y * 4 + x) * 3;
                const u32 index =
                    remap::cube_index(t.r.get8(kPixels + at), t.r.get8(kPixels + at + 1),
                                      t.r.get8(kPixels + at + 2), x, y, levels);
                CHECK_EQ(planar_pixel(t.r, dest, x, y), t.r.get8(table + index));
                CHECK_EQ(t.r.get8(table2 + index), t.r.get8(table + index));
            }
        }
        t.bo().dispose_object(object);
    }
}

void an_indexed_chunky_picture_lays_out_like_a_planar_one() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 palette[] = {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00,
                           0x0000FF, 0x808080, 0xFFFF00, 0x00FFFF};
    for (u32 i = 0; i < 8; ++i) {
        set_colour(t.r, screen, i, palette[i]);
    }
    // White, blue, a dark red between red and black, black.
    const u32 object = t.create_v43(40, 10, 2);
    t.set_palette(object, {0xFFFFFF, 0x0000FF, 0x900000, 0x000000});
    for (u32 y = 0; y < 10; ++y) {
        for (u32 x = 0; x < 40; ++x) {
            t.r.put8(kPixels + y * 40 + x, static_cast<u8>((x / 2 + y) % 4));
        }
    }
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 40, 0, 0, 40, 10), 1u);
    t.s.notifies.clear();
    CHECK(lay_out(t, object, window, 1) != 0);
    const u32 dest = t.get(object, PDTA_DestBitMap);
    CHECK_EQ(t.r.get8(dest + bm_Depth), 3u);
    const u32 info = t.s.data(object) + dt_FrameInfo;
    CHECK_EQ(t.r.get32(info + 12), 40u);
    CHECK_EQ(t.r.get32(info + 16), 10u);
    CHECK_EQ(t.r.get32(info + 20), 2u);
    const u32 table = t.get(object, PDTA_ColorTable);
    const u32 table2 = t.get(object, PDTA_ColorTable2);
    CHECK_EQ(t.r.get8(table), 1u);
    CHECK_EQ(t.r.get8(table + 1), 4u);
    CHECK_EQ(t.r.get8(table + 3), 0u);
    const u32 red = t.r.get8(table + 2);
    CHECK(red == 0 || red == 2);
    CHECK(t.r.get8(table2 + 2) != red);
    CHECK_EQ(t.get(object, PDTA_NumAlloc), 4u);
    CHECK_EQ(planar_pixel(t.r, dest, 0, 0), 1u);
    CHECK_EQ(planar_pixel(t.r, dest, 2, 0), 4u);
    CHECK_EQ(planar_pixel(t.r, dest, 4, 0), red);
    CHECK_EQ(planar_pixel(t.r, dest, 6, 0), 0u);
    CHECK(gfx_test::logged("picture.datatype: 40x10x2 on 3 planes, 4 pens"));
    t.bo().dispose_object(object);
}

void a_transparent_index_masks_the_render() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 rp = t.r.get32(window + wd_RPort);
    for (u32 i = 0; i < 4; ++i) {
        set_colour(t.r, screen, i, i == 0 ? 0x000000 : 0xFFFFFF);
    }
    const u32 object = t.create_v43(4, 3, 8, 2);
    const u32 bmh = t.get(object, PDTA_BitMapHeader);
    t.r.put16(bmh + 12, 0);
    t.set_palette(object, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00});
    put_bytes(t.r, kPixels, {0, 1, 2, 3, 1, 1, 1, 1, 0, 0, 0, 0});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 3), 1u);
    CHECK_EQ(t.get(object, PDTA_AlphaChannel), 0u);
    lay_out(t, object, window, 1);
    const u32 dest = t.get(object, PDTA_DestBitMap);
    CHECK_EQ(t.r.get8(dest + bm_Depth), 8u);
    const u32 mask = t.get(object, PDTA_MaskPlane);
    CHECK(mask != 0);
    const u32 stride = t.r.get16(dest + bm_BytesPerRow);
    CHECK_EQ(t.r.get8(mask), 0x70u);
    CHECK_EQ(t.r.get8(mask + stride), 0xF0u);
    CHECK_EQ(t.r.get8(mask + stride * 2), 0x00u);
    const u32 table = t.get(object, PDTA_ColorTable);
    const u32 pen1 = t.r.get8(table + 1);
    const u32 pen2 = t.r.get8(table + 2);
    // The window starts in pen 3; the render clears the picture's area and
    // draws only what the mask lets through.
    t.r.graphics.set_pens(rp, 3, 0, JAM2);
    t.r.graphics.rect_fill(rp, 0, 0, 3, 2);
    const u32 info = t.r.intuition.make_gadget_info(window);
    t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
    CHECK_EQ(read_pixel(t.r, rp, 0, 0), 0u);
    CHECK_EQ(read_pixel(t.r, rp, 1, 0), pen1);
    CHECK_EQ(read_pixel(t.r, rp, 2, 0), pen2);
    CHECK_EQ(read_pixel(t.r, rp, 1, 1), pen1);
    CHECK_EQ(read_pixel(t.r, rp, 0, 2), 0u);
    t.r.intuition.free_gadget_info(info);
    t.bo().dispose_object(object);
}

void an_alpha_channel_thresholds_a_mask_and_blends() {
    Rig t;
    const u32 screen = open_hombre_screen(t, 1);
    set_colour(t.r, screen, 0, 0x0000FF);
    const u32 window = open_window(t.r, screen);
    const u32 rp = t.r.get32(window + wd_RPort);
    const u32 object = t.create_v43(4, 1, 24, 4);
    put_bytes(t.r, kPixels,
              {0x00, 0xFF, 0x00, 0x00, 0x40, 0x00, 0xFF, 0x00, 0x80, 0x00, 0x00, 0xFF,
               0xFF, 0xFF, 0xFF, 0x00});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, 16, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.get(object, PDTA_AlphaChannel), 1u);
    lay_out(t, object, window, 1);
    const u32 mask = t.get(object, PDTA_MaskPlane);
    CHECK(mask != 0);
    CHECK_EQ(t.r.get8(mask), 0x30u);
    const u32 info = t.r.intuition.make_gadget_info(window);
    t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
    const DeepBitmap* shown = t.r.graphics.deep(t.r.get32(rp + rp_BitMap));
    CHECK(shown != nullptr);
    // The transparent half was erased to pen 0, which is blue; the opaque
    // half was copied as its dithered colour.
    CHECK_EQ(t.r.get16(shown->pixels), 0x001Fu);
    CHECK_EQ(t.r.get16(shown->pixels + 2), 0x001Fu);
    CHECK_EQ(t.r.get16(shown->pixels + 4), remap::rgb16(0x00, 0x00, 0xFF, 2, 0));
    CHECK_EQ(t.r.get16(shown->pixels + 6), remap::rgb16(0xFF, 0xFF, 0x00, 3, 0));
    t.r.intuition.free_gadget_info(info);
    t.bo().dispose_object(object);
    display_modes::configure_hombre(0, 0, 0);
}

void a_chunky_picture_writes_as_an_ilbm() {
    Rig t;
    const u32 object = t.create_v43(20, 3, 2);
    t.set_palette(object, {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00});
    for (u32 y = 0; y < 3; ++y) {
        for (u32 x = 0; x < 20; ++x) {
            t.r.put8(kPixels + y * 20 + x, static_cast<u8>((x / 2 + y) % 4));
        }
    }
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 20, 0, 0, 20, 3), 1u);
    CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 1u);
    u32 size = 0;
    const u32 bmhd = chunk(g_written, "BMHD", size);
    CHECK_EQ(g_written[bmhd + 1], 20u);
    CHECK_EQ(g_written[bmhd + 3], 3u);
    CHECK_EQ(g_written[bmhd + 8], 2u);
    const u32 body = chunk(g_written, "BODY", size);
    std::vector<u8> rows;
    for (u32 i = body; i < body + size;) {
        const i8 n = static_cast<i8>(g_written[i++]);
        if (n >= 0) {
            for (i32 k = 0; k <= n; ++k) {
                rows.push_back(g_written[i++]);
            }
        } else {
            for (i32 k = 0; k < 1 - n; ++k) {
                rows.push_back(g_written[i]);
            }
            ++i;
        }
    }
    for (u32 y = 0; y < 3; ++y) {
        for (u32 x = 0; x < 20; ++x) {
            u32 index = 0;
            for (u32 plane = 0; plane < 2; ++plane) {
                index |= ((rows[(y * 2 + plane) * 4 + x / 8] >> (7 - (x & 7))) & 1) << plane;
            }
            CHECK_EQ(index, (x / 2 + y) % 4);
        }
    }
    t.bo().dispose_object(object);
}

void chunky_sources_are_freed_when_they_should_be() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const u32 first = t.create_v43(8, 2, 8);
    for (u32 i = 0; i < 16; ++i) {
        t.r.put8(kPixels + i, static_cast<u8>(i));
    }
    CHECK_EQ(t.write_pixels(first, kPixels, PBPAFMT_LUT8, 8, 0, 0, 8, 2), 1u);
    // A first layout, so that what the screen makes once is already there.
    lay_out(t, first, window, 1);
    t.bo().dispose_object(first);
    const u32 before = t.r.exec.free_bytes();
    const u32 object = t.create_v43(8, 2, 8);
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 8, 0, 0, 8, 2), 1u);
    // A change back to V42 drops the buffer.
    t.set(object, {{PDTA_SourceMode, PMODE_V42}});
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 8, 0, 0, 8, 2), 0u);
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 8, 0, 0, 8, 2), 0u);
    t.set(object, {{PDTA_SourceMode, PMODE_V43}});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 8, 0, 0, 8, 2), 1u);
    // PDTA_FreeSourceBitMap frees it after the first layout.
    t.set(object, {{PDTA_FreeSourceBitMap, 1}});
    lay_out(t, object, window, 1);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_LUT8, 8, 0, 0, 8, 2), 0u);
    t.bo().dispose_object(object);
    CHECK_EQ(t.r.exec.free_bytes(), before);
}

// Without a screen, a true colour picture gets an ARGB32 destination of
// its own pixels, and an indexed one, whatever PDTA_Remap says, a planar
// destination of the header's depth that holds its indexes.
void chunky_pictures_without_a_screen_keep_their_pixels() {
    Rig t;
    const u32 ar = t.create_v43(2, 2, 24);
    put_bytes(t.r, kPixels, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
    CHECK_EQ(t.write_pixels(ar, kPixels, PBPAFMT_RGB, 6, 0, 0, 2, 2), 1u);
    t.s.notifies.clear();
    CHECK_EQ(t.send(ar, {DTM_ASYNCLAYOUT, 0, 1}), 1u);
    const DeepBitmap* deep = t.r.graphics.deep(t.get(ar, PDTA_DestBitMap));
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Argb32);
    CHECK_EQ(t.r.get32(deep->pixels), 0xFF010203u);
    CHECK_EQ(t.r.get32(deep->pixels + 4), 0xFF040506u);
    CHECK_EQ(t.r.get32(deep->pixels + deep->bytes_per_row), 0xFF070809u);
    CHECK_EQ(t.r.get32(deep->pixels + deep->bytes_per_row + 4), 0xFF0A0B0Cu);
    CHECK_EQ(t.get(ar, PDTA_NumAlloc), 0u);
    CHECK_EQ(t.get(ar, PDTA_MaskPlane), 0u);
    CHECK(gfx_test::logged("picture.datatype: 2x2x24 on a deep bitmap of 32 bits"));
    for (const u32 remap : {1u, 0u}) {
        const u32 indexed = t.create_v43(4, 2, 3);
        t.set_palette(indexed, {0, 0x111111, 0x222222, 0x333333, 0x444444, 0x555555,
                                0x666666, 0x777777});
        put_bytes(t.r, kPixels, {0, 1, 2, 3, 4, 5, 6, 7});
        CHECK_EQ(t.write_pixels(indexed, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 2), 1u);
        t.set(indexed, {{PDTA_Remap, remap}});
        CHECK_EQ(t.send(indexed, {DTM_ASYNCLAYOUT, 0, 1}), 1u);
        const u32 dest = t.get(indexed, PDTA_DestBitMap);
        CHECK(dest != 0);
        CHECK(t.r.graphics.deep(dest) == nullptr);
        CHECK_EQ(t.r.get8(dest + bm_Depth), 3u);
        for (u32 i = 0; i < 8; ++i) {
            CHECK_EQ(planar_pixel(t.r, dest, i % 4, i / 4), i);
        }
        CHECK_EQ(t.get(indexed, PDTA_NumAlloc), 0u);
        t.bo().dispose_object(indexed);
    }
    t.bo().dispose_object(ar);
}

// With PDTA_Remap off an indexed picture keeps its indexes on a screen too,
// planar of the header's depth or LUT8 on a deep screen, and takes no pens;
// a true colour one on a palette screen is still dithered into the cube.
void chunky_pictures_without_remap() {
    {
        Rig t;
        const u32 screen = open_planar_screen(t.r, 8);
        const u32 window = open_window(t.r, screen);
        const u32 indexed = t.create_v43(4, 2, 3);
        t.set_palette(indexed, {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF, 0, 0x808080,
                                0xFFFF00, 0x00FFFF});
        put_bytes(t.r, kPixels, {0, 1, 2, 3, 4, 5, 6, 7});
        CHECK_EQ(t.write_pixels(indexed, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 2), 1u);
        t.set(indexed, {{PDTA_Remap, 0}});
        CHECK(lay_out(t, indexed, window, 1) != 0);
        const u32 dest = t.get(indexed, PDTA_DestBitMap);
        CHECK(dest != 0);
        CHECK(t.r.graphics.deep(dest) == nullptr);
        CHECK_EQ(t.r.get8(dest + bm_Depth), 3u);
        for (u32 i = 0; i < 8; ++i) {
            CHECK_EQ(planar_pixel(t.r, dest, i % 4, i / 4), i);
        }
        CHECK_EQ(t.get(indexed, PDTA_NumAlloc), 0u);
        // The cube of a true colour picture, as with PDTA_Remap on.
        const u32 ar = t.create_v43(4, 1, 24);
        put_bytes(t.r, kPixels, {0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0x12, 0x34, 0x56});
        CHECK_EQ(t.write_pixels(ar, kPixels, PBPAFMT_RGB, 12, 0, 0, 4, 1), 1u);
        t.set(ar, {{PDTA_Remap, 0}});
        CHECK(lay_out(t, ar, window, 1) != 0);
        const u32 cube = t.get(ar, PDTA_DestBitMap);
        CHECK(t.r.graphics.deep(cube) == nullptr);
        CHECK_EQ(t.r.get8(cube + bm_Depth), 8u);
        const u32 levels = remap::levels(8);
        CHECK_EQ(t.get(ar, PDTA_NumColors), levels * levels * levels);
        const u32 table = t.get(ar, PDTA_ColorTable);
        for (u32 x = 0; x < 4; ++x) {
            const u32 index =
                remap::cube_index(t.r.get8(kPixels + x * 3), t.r.get8(kPixels + x * 3 + 1),
                                  t.r.get8(kPixels + x * 3 + 2), x, 0, levels);
            CHECK_EQ(planar_pixel(t.r, cube, x, 0), t.r.get8(table + index));
        }
        t.bo().dispose_object(ar);
        t.bo().dispose_object(indexed);
    }
    {
        Rig t;
        const u32 screen = open_hombre_screen(t, 1);
        const u32 window = open_window(t.r, screen);
        const u32 indexed = t.create_v43(4, 2, 3);
        put_bytes(t.r, kPixels, {0, 1, 2, 3, 4, 5, 6, 7});
        CHECK_EQ(t.write_pixels(indexed, kPixels, PBPAFMT_LUT8, 4, 0, 0, 4, 2), 1u);
        t.set(indexed, {{PDTA_Remap, 0}});
        CHECK(lay_out(t, indexed, window, 1) != 0);
        const DeepBitmap* deep = t.r.graphics.deep(t.get(indexed, PDTA_DestBitMap));
        CHECK(deep != nullptr);
        CHECK(deep->fmt == PixFmt::Lut8);
        for (u32 i = 0; i < 8; ++i) {
            CHECK_EQ(t.r.get8(deep->pixels + (i / 4) * deep->bytes_per_row + i % 4), i);
        }
        CHECK_EQ(t.get(indexed, PDTA_NumAlloc), 0u);
        // It shows in the screen's colours of those pens.
        CHECK(deep->palette == t.r.graphics.deep(screen + sc_BitMap)->palette);
        t.bo().dispose_object(indexed);
        display_modes::configure_hombre(0, 0, 0);
    }
}

// graphics.library's EraseRect, counted instead of done.
void count_call(void* ctx, Machine&) { ++*static_cast<u32*>(ctx); }

struct Patch {
    GfxRig& r;
    u32 at;
    u32 saved;
    Patch(GfxRig& rig, u32 base, u32 lvo, u32& count) : r(rig), at(base - lvo) {
        saved = r.get32(at);
        const u16 id = r.jit.add_native(count_call, &count, "counted");
        r.put16(at, static_cast<u16>(0xA000 | id));
        r.put16(at + 2, 0x4E75);
        r.jit.flush();
    }
    ~Patch() {
        r.put32(at, saved);
        r.jit.flush();
    }
};

// What the first layout found is kept: PDTA_AlphaChannel answers from it
// after the source is gone, a translucent picture on ARGB32 has a mask
// plane besides its alpha, and an opaque one is drawn without an erase.
void translucency_is_recorded_at_the_layout() {
    {
        Rig t;
        const u32 screen = open_planar_screen(t.r, 3);
        const u32 window = open_window(t.r, screen);
        const u32 object = t.create_v43(4, 1, 24, 4);
        put_bytes(t.r, kPixels, {0xFF, 1, 2, 3, 0x10, 4, 5, 6, 0xFF, 7, 8, 9, 0xFF, 1, 1, 1});
        CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, 16, 0, 0, 4, 1), 1u);
        t.set(object, {{PDTA_FreeSourceBitMap, 1}});
        CHECK(lay_out(t, object, window, 1) != 0);
        CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGBA, 16, 0, 0, 4, 1), 0u);
        CHECK_EQ(t.get(object, PDTA_AlphaChannel), 1u);
        CHECK(t.get(object, PDTA_MaskPlane) != 0);
        t.bo().dispose_object(object);
    }
    Rig t;
    display_modes::configure_hombre(1280, 800, 8 * kMiB);
    const u32 tags = t.r.tags(kTags + 0x100, {{SA_DisplayID, display_modes::hombre_id(0, 2)},
                                              {SA_Depth, 24}, {0, 0}});
    const u32 screen = t.r.intuition.open_screen(0, tags);
    CHECK(screen != 0);
    const u32 window = open_window(t.r, screen);
    const u32 rp = t.r.get32(window + wd_RPort);
    u32 erased = 0;
    for (const u32 alpha : {0xFFu, 0x40u}) {
        const u32 object = t.create_v43(4, 1, 24, 4);
        put_bytes(t.r, kPixels, {0xFF, 1, 2, 3, 0xFF, 4, 5, 6, 0xFF, 7, 8, 9,
                                 static_cast<u8>(alpha), 0xFF, 0xFF, 0xFF});
        CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, 16, 0, 0, 4, 1), 1u);
        CHECK(lay_out(t, object, window, 1) != 0);
        CHECK_EQ(t.get(object, PDTA_AlphaChannel), 1u);
        const u32 mask = t.get(object, PDTA_MaskPlane);
        CHECK_EQ(mask != 0, alpha != 0xFF);
        if (mask != 0) {
            CHECK_EQ(t.r.get8(mask), 0xE0u);
        }
        erased = 0;
        {
            Patch patch(t.r, t.r.graphics.graphics_base(), graphics_lvo::EraseRect, erased);
            const u32 info = t.r.intuition.make_gadget_info(window);
            t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
            t.r.intuition.free_gadget_info(info);
        }
        CHECK_EQ(erased, alpha == 0xFF ? 0u : 1u);
        const DeepBitmap* shown = t.r.graphics.deep(t.r.get32(rp + rp_BitMap));
        CHECK_EQ(t.r.get32(shown->pixels) & 0xFFFFFF, 0x010203u);
        CHECK_EQ(t.r.get32(shown->pixels + 8) & 0xFFFFFF, 0x070809u);
        t.bo().dispose_object(object);
    }
    display_modes::configure_hombre(0, 0, 0);
}

// The 256 greys are made again after the colour tables were.
void a_grey_palette_follows_new_colour_tables() {
    Rig t;
    const u32 object = t.create_v43(4, 1, 8);
    put_bytes(t.r, kPixels, {0, 85, 170, 255});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_GREY8, 4, 0, 0, 4, 1), 1u);
    t.set(object, {{PDTA_NumColors, 16}});
    t.set(object, {{PDTA_NumColors, 256}});
    CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_GREY8, 4, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.read_pixels(object, kPixels2, PBPAFMT_RGB, 12, 0, 0, 4, 1), 1u);
    CHECK_EQ(t.r.get8(kPixels2 + 3), 85u);
    CHECK_EQ(t.r.get8(kPixels2 + 9), 255u);
    CHECK_EQ(t.r.get8(kPixels2 + 11), 255u);
    t.bo().dispose_object(object);
}

// Another task runs while a large picture is worked on: a task host whose
// switch does what the other task would, once, and switches straight back.
// The action runs at the switch act_at counts to, the first by default.
struct Yielder {
    Exec* exec = nullptr;
    std::function<void()> action;
    bool back = false;
    u32 switches = 0;
    u32 act_at = 0;
};

bool yield_create(void*, u32) { return true; }
void yield_destroy(void*, u32) {}
void yield_switch(void* ctx, u32, u32) {
    Yielder& y = *static_cast<Yielder*>(ctx);
    if (y.back) {
        return;
    }
    ++y.switches;
    if (y.action && y.switches >= y.act_at) {
        const std::function<void()> action = std::move(y.action);
        y.action = nullptr;
        action();
    }
    y.back = true;
    y.exec->yield_in_native();
    y.back = false;
}

constexpr u32 kOtherTask = kData + 0x4000;
constexpr u32 kOtherStack = kData + 0x6000;

void start_yielder(Rig& t, Yielder& y) {
    y.exec = &t.r.exec;
    t.r.exec.set_task_host(TaskHost{yield_create, yield_switch, yield_destroy, nullptr,
                                    nullptr, nullptr, nullptr, &y});
    for (u32 i = 0; i < TC_SIZE; ++i) {
        t.r.put8(kOtherTask + i, 0);
    }
    t.r.put32(kOtherTask + TC_SPLOWER, kOtherStack - 0x1000);
    t.r.put32(kOtherTask + TC_SPUPPER, kOtherStack);
    t.r.put32(kOtherTask + TC_SPREG, kOtherStack);
    CHECK_EQ(t.r.exec.spawn_native(kOtherTask, [](void*) {}, nullptr, 0, false), kOtherTask);
}

// A source that goes while other tasks have their turn is not touched
// after it: pixel array writes and reads and layouts give up.
void a_source_that_goes_meanwhile_is_left_alone() {
    constexpr u32 kWidth = 64;
    constexpr u32 kHeight = 2048;
    const auto drop = [](Rig& t, u32 object) {
        t.set(object, {{PDTA_SourceMode, PMODE_V42}});
        t.set(object, {{PDTA_SourceMode, PMODE_V43}});
    };
    {
        Rig t;
        Yielder y;
        start_yielder(t, y);
        const u32 object = t.create_v43(kWidth, kHeight, 8);
        const u32 pixels = t.r.exec.raw_alloc(kWidth * kHeight, MEMF_CLEAR);
        CHECK(pixels != 0);
        CHECK_EQ(t.write_pixels(object, pixels, PBPAFMT_LUT8, kWidth, 0, 0, 1, 1), 1u);
        // The freed buffer is had again at once and must stay as it is.
        u32 again = 0;
        y.action = [&] {
            drop(t, object);
            again = t.r.exec.raw_alloc(kWidth * kHeight, MEMF_CLEAR);
            for (u32 i = 0; i < kWidth * kHeight; ++i) {
                t.r.put8(again + i, 0x5A);
            }
        };
        for (u32 i = 0; i < kWidth * kHeight; ++i) {
            t.r.put8(pixels + i, 7);
        }
        CHECK_EQ(t.write_pixels(object, pixels, PBPAFMT_LUT8, kWidth, 0, 0, kWidth, kHeight),
                 0u);
        CHECK(y.switches != 0);
        CHECK(again != 0);
        u32 changed = 0;
        for (u32 i = 0; i < kWidth * kHeight; ++i) {
            changed += t.r.get8(again + i) != 0x5A ? 1 : 0;
        }
        CHECK_EQ(changed, 0u);
        // A read gives up the same way.
        CHECK_EQ(t.write_pixels(object, pixels, PBPAFMT_LUT8, kWidth, 0, 0, kWidth, kHeight),
                 1u);
        const u32 out = t.r.exec.raw_alloc(kWidth * 3 * 1100, MEMF_CLEAR);
        CHECK(out != 0);
        y.action = [&] { drop(t, object); };
        CHECK_EQ(t.read_pixels(object, out, PBPAFMT_RGB, kWidth * 3, 0, 0, kWidth, 1100), 0u);
        t.r.exec.set_task_host(TaskHost{});
    }
    {
        Rig t;
        const u32 screen = open_planar_screen(t.r, 3);
        const u32 window = open_window(t.r, screen);
        Yielder y;
        start_yielder(t, y);
        const u32 object = t.create_v43(kWidth, kHeight, 8);
        const u32 pixels = t.r.exec.raw_alloc(kWidth * kHeight, MEMF_CLEAR);
        CHECK(pixels != 0);
        CHECK_EQ(t.write_pixels(object, pixels, PBPAFMT_LUT8, kWidth, 0, 0, kWidth, kHeight),
                 1u);
        y.action = [&] { drop(t, object); };
        t.s.notifies.clear();
        lay_out(t, object, window, 1);
        CHECK(y.switches != 0);
        CHECK(notified(t.s, DTA_ErrorLevel, 20));
        t.bo().dispose_object(object);
        // A planar source that PDTA_BitMap replaces.
        const u32 planar = t.load(kWidth, kHeight, 3, {0, 0xFFFFFF, 0xFF0000, 0x00FF00});
        const u32 replacement = t.alloc_bitmap(8, 8, 3);
        y.action = [&] { t.set(planar, {{PDTA_BitMap, replacement}}); };
        t.s.notifies.clear();
        lay_out(t, planar, window, 1);
        CHECK(notified(t.s, DTA_ErrorLevel, 20));
        t.bo().dispose_object(planar);
        t.r.exec.set_task_host(TaskHost{});
    }
}

// A true colour source that goes while the mask is scanned is left alone.
void a_true_colour_source_that_goes_meanwhile_is_left_alone() {
    Rig t;
    Yielder y;
    start_yielder(t, y);
    constexpr u32 kWidth = 64;
    constexpr u32 kHeight = 2048;
    const u32 object = t.create_v43(kWidth, kHeight, 24, 4);
    // Every pixel opaque, so the scan for a clear one goes through them all.
    const u32 pixels = t.r.exec.raw_alloc(kWidth * kHeight * 4, MEMF_CLEAR);
    CHECK(pixels != 0);
    for (u32 i = 0; i < kWidth * kHeight; ++i) {
        t.r.put8(pixels + i * 4, 0xFF);
    }
    CHECK_EQ(t.write_pixels(object, pixels, PBPAFMT_ARGB, kWidth * 4, 0, 0, kWidth, kHeight), 1u);
    y.switches = 0;
    y.action = [&] {
        t.set(object, {{PDTA_SourceMode, PMODE_V42}});
        t.set(object, {{PDTA_SourceMode, PMODE_V43}});
    };
    g_written.clear();
    CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 0u);
    CHECK(y.switches != 0);
    CHECK(gfx_test::logged("picture.datatype: could not write, reading the source failed"));
    t.r.exec.set_task_host(TaskHost{});
    t.bo().dispose_object(object);
}

// A true colour source of noise, which ByteRun1 packs to rows of many sizes.
u32 noise_source(Rig& t, u32 object, u32 width, u32 height) {
    const u32 pixels = t.r.exec.raw_alloc(width * height * 4, MEMF_CLEAR);
    CHECK(pixels != 0);
    u32 seed = 99;
    for (u32 i = 0; i < width * height * 4; ++i) {
        seed = seed * 1103515245u + 12345u;
        t.r.put8(pixels + i, static_cast<u8>(seed >> 16));
    }
    CHECK_EQ(t.write_pixels(object, pixels, PBPAFMT_ARGB, width * 4, 0, 0, width, height), 1u);
    return pixels;
}

// The writer reads the rows of a true colour source twice, once to size
// BODY and once to write it, and lets other tasks run in both. Pixels that
// another task writes in the first leave the two passes alike; in the
// second they would leave a file whose FORM and BODY sizes are not what
// follows them, so the write fails.
void a_true_colour_write_fails_on_pixels_that_change_meanwhile() {
    constexpr u32 kWidth = 64;
    constexpr u32 kHeight = 2048;
    for (const u32 act_at : {1u, 2u}) {
        Rig t;
        Yielder y;
        start_yielder(t, y);
        const u32 object = t.create_v43(kWidth, kHeight, 24, 0);
        const u32 pixels = t.r.exec.raw_alloc(kWidth * kHeight * 4, MEMF_CLEAR);
        CHECK(pixels != 0);
        for (u32 i = 0; i < kWidth * kHeight; ++i) {
            t.r.put8(pixels + i * 4, 0xFF);
        }
        CHECK_EQ(t.write_pixels(object, pixels, PBPAFMT_ARGB, kWidth * 4, 0, 0, kWidth, kHeight),
                 1u);
        // Noise for rows past the yield of each pass, a row at a time so
        // that its own write does not yield.
        const u32 noise = t.r.exec.raw_alloc(kWidth * 3, MEMF_CLEAR);
        CHECK(noise != 0);
        u32 seed = 12345;
        for (u32 i = 0; i < kWidth * 3; ++i) {
            seed = seed * 1103515245u + 12345u;
            t.r.put8(noise + i, static_cast<u8>(seed >> 16));
        }
        y.switches = 0;
        y.act_at = act_at;
        y.action = [&] {
            for (u32 row = 1500; row < 1600; ++row) {
                CHECK_EQ(t.write_pixels(object, noise, PBPAFMT_RGB, kWidth * 3, 0, row, kWidth, 1),
                         1u);
            }
        };
        g_written.clear();
        const u32 result = t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0});
        CHECK_EQ(y.switches, 2u);
        if (act_at == 1) {
            CHECK_EQ(result, 1u);
            CHECK_EQ(be32(g_written, 4), g_written.size() - 8);
            const TrueColour read = read_true_colour(g_written);
            for (u32 x = 0; x < kWidth; ++x) {
                const u8* pixel = read.rgba.data() + (1550 * kWidth + x) * 4;
                for (u32 c = 0; c < 3; ++c) {
                    CHECK_EQ(pixel[c], t.r.get8(noise + x * 3 + c));
                }
            }
        } else {
            CHECK_EQ(result, 0u);
            CHECK(gfx_test::logged("picture.datatype: could not write, writing failed"));
        }
        t.r.exec.set_task_host(TaskHost{});
        t.bo().dispose_object(object);
    }
}

// A true colour source that goes while the writer builds its rows, in
// either pass, is not read again, and the write gives its memory back.
void a_true_colour_source_that_goes_while_rows_are_built() {
    constexpr u32 kWidth = 64;
    constexpr u32 kHeight = 2048;
    for (const u32 act_at : {1u, 2u}) {
        Rig t;
        Yielder y;
        start_yielder(t, y);
        const u32 object = t.create_v43(kWidth, kHeight, 24, 0);
        noise_source(t, object, kWidth, kHeight);
        u32 left = 0;
        y.switches = 0;
        y.act_at = act_at;
        y.action = [&] {
            t.set(object, {{PDTA_SourceMode, PMODE_V42}});
            t.set(object, {{PDTA_SourceMode, PMODE_V43}});
            left = t.r.exec.free_bytes();
        };
        g_written.clear();
        gfx_test::g_lines.clear();
        CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 0u);
        CHECK_EQ(y.switches, act_at);
        CHECK(gfx_test::logged("picture.datatype: could not write, the source went away"));
        // The first pass writes nothing; the second had written some.
        CHECK_EQ(g_written.empty(), act_at == 1);
        // What the write held at the switch went back.
        CHECK(t.r.exec.free_bytes() > left);
        t.r.exec.set_task_host(TaskHost{});
        t.bo().dispose_object(object);
    }
}

// Write lets other tasks run while the file takes the bytes. A source
// that goes then is not read again, even on rows where the writer itself
// does not yield: a picture too small to yield at all, true colour and
// indexed.
void a_source_that_goes_while_the_file_is_written() {
    constexpr u32 kWidth = 64;
    constexpr u32 kHeight = 1000;
    for (const bool true_colour : {true, false}) {
        Rig t;
        const u32 object = t.create_v43(kWidth, kHeight, true_colour ? 24 : 8, 0);
        const u32 bytes = kWidth * kHeight * (true_colour ? 4 : 1);
        if (true_colour) {
            noise_source(t, object, kWidth, kHeight);
        } else {
            const u32 pixels = t.r.exec.raw_alloc(bytes, MEMF_CLEAR);
            CHECK(pixels != 0);
            u32 seed = 7;
            for (u32 i = 0; i < bytes; ++i) {
                seed = seed * 1103515245u + 12345u;
                t.r.put8(pixels + i, static_cast<u8>(seed >> 16));
            }
            CHECK_EQ(t.write_pixels(object, pixels, PBPAFMT_LUT8, kWidth, 0, 0, kWidth, kHeight),
                     1u);
        }
        // The freed buffer is had again at once and filled.
        u32 again = 0;
        g_during_write = [&] {
            t.set(object, {{PDTA_SourceMode, PMODE_V42}});
            t.set(object, {{PDTA_SourceMode, PMODE_V43}});
            again = t.r.exec.raw_alloc(bytes, MEMF_CLEAR);
            for (u32 i = 0; i < bytes; ++i) {
                t.r.put8(again + i, 0x5A);
            }
        };
        g_written.clear();
        gfx_test::g_lines.clear();
        CHECK_EQ(t.send(object, {DTM_WRITE, 0, 0x1234, 0, 0}), 0u);
        CHECK(!g_during_write);
        CHECK(again != 0);
        CHECK(gfx_test::logged("picture.datatype: could not write, the source went away"));
        // One buffer went out before the source went, none after it.
        CHECK_EQ(g_written.size(), 16384u);
        t.r.exec.raw_free(again, bytes);
        t.bo().dispose_object(object);
    }
}

// The mask follows the scroll offsets: the picture's pixel at the offset
// is drawn at the domain's corner, on planar and LUT8 screens.
void a_masked_render_follows_the_scroll_offsets() {
    for (const bool deep : {false, true}) {
        Rig t;
        const u32 screen = deep ? open_hombre_screen(t, 0) : open_planar_screen(t.r, 3);
        for (u32 i = 0; i < 8; ++i) {
            set_colour(t.r, screen, i, i * 0x242424);
        }
        const u32 window = open_window(t.r, screen);
        const u32 rp = t.r.get32(window + wd_RPort);
        constexpr u32 kW = 100;
        constexpr u32 kH = 20;
        const u32 object = t.create_v43(kW, kH, 8, 2);
        t.r.put16(t.get(object, PDTA_BitMapHeader) + 12, 0);
        std::vector<u32> palette(8);
        for (u32 i = 0; i < 8; ++i) {
            palette[i] = i * 0x242424;
        }
        t.set_palette(object, palette);
        const auto index_of = [](u32 x, u32 y) {
            return (x + y) % 5 == 0 ? 0u : 1u + (x * 3 + y) % 7;
        };
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                t.r.put8(kPixels + y * kW + x, static_cast<u8>(index_of(x, y)));
            }
        }
        CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, kW, 0, 0, kW, kH), 1u);
        t.r.put16(object + gg_LeftEdge + 4, 32);
        t.r.put16(object + gg_LeftEdge + 6, 10);
        CHECK(lay_out(t, object, window, 1) != 0);
        CHECK(t.get(object, PDTA_MaskPlane) != 0);
        const u32 table = t.get(object, PDTA_ColorTable);
        const u32 si = t.r.get32(object + gg_SpecialInfo);
        for (const auto& [sx, sy] : {std::pair<u32, u32>{3, 0}, {0, 2}, {13, 7}, {68, 10}}) {
            t.r.put32(si + si_TopHoriz, sx);
            t.r.put32(si + si_TopVert, sy);
            t.r.graphics.set_pens(rp, 3, 0, JAM2);
            t.r.graphics.rect_fill(rp, 0, 0, 40, 15);
            const u32 info = t.r.intuition.make_gadget_info(window);
            t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
            t.r.intuition.free_gadget_info(info);
            u32 wrong = 0;
            for (u32 y = 0; y < 10; ++y) {
                for (u32 x = 0; x < 32; ++x) {
                    const u32 index = index_of(x + sx, y + sy);
                    const u32 want = index == 0 ? 0u : t.r.get8(table + index);
                    wrong += read_pixel(t.r, rp, x, y) != want ? 1 : 0;
                }
            }
            CHECK_EQ(wrong, 0u);
        }
        t.bo().dispose_object(object);
        if (deep) {
            display_modes::configure_hombre(0, 0, 0);
        }
    }
}

// A first layout again gives the same picture, and what each one took
// goes with the object; so do a mask and a colour cube.
void layouts_again_and_their_masks_and_cubes_leak_nothing() {
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 window = open_window(t.r, screen);
    const auto make = [&](u32 kind) {
        u32 object = 0;
        if (kind == 0) {
            object = t.create_v43(8, 2, 24, 4);
            put_bytes(t.r, kPixels, {0x00, 30, 60, 90,  0xFF, 1, 2, 3,  0x00, 4, 5, 6,
                                     0xFF, 7, 8, 9,     0xFF, 9, 9, 9,  0xFF, 99, 9, 9,
                                     0x00, 0, 0, 0,     0xFF, 200, 9, 9});
            CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, 0, 0, 0, 8, 1), 1u);
            CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_ARGB, 0, 0, 1, 8, 1), 1u);
        } else {
            object = t.create_v43(8, 2, 8, 2);
            t.r.put16(t.get(object, PDTA_BitMapHeader) + 12, 1);
            t.set_palette(object, {0, 0xFFFFFF, 0xFF0000, 0x00FF00});
            put_bytes(t.r, kPixels, {0, 1, 2, 3, 3, 2, 1, 0, 1, 1, 1, 1, 0, 0, 0, 0});
            CHECK_EQ(t.write_pixels(object, kPixels, PBPAFMT_LUT8, 8, 0, 0, 8, 2), 1u);
        }
        return object;
    };
    for (const u32 kind : {0u, 1u}) {
        const u32 warm = make(kind);
        lay_out(t, warm, window, 1);
        t.bo().dispose_object(warm);
        const u32 before = t.r.exec.free_bytes();
        const u32 object = make(kind);
        std::vector<u32> first;
        for (u32 n = 0; n < 3; ++n) {
            CHECK(lay_out(t, object, window, 1) != 0);
            const u32 dest = t.get(object, PDTA_DestBitMap);
            const u32 mask = t.get(object, PDTA_MaskPlane);
            CHECK(dest != 0);
            CHECK(mask != 0);
            std::vector<u32> seen{t.get(object, PDTA_NumColors), t.get(object, PDTA_NumAlloc),
                                  t.r.get8(mask), t.r.get8(mask + 2)};
            for (u32 y = 0; y < 2; ++y) {
                for (u32 x = 0; x < 8; ++x) {
                    seen.push_back(planar_pixel(t.r, dest, x, y));
                }
            }
            if (n == 0) {
                first = seen;
            } else {
                CHECK(seen == first);
            }
        }
        t.bo().dispose_object(object);
        CHECK_EQ(t.r.exec.free_bytes(), before);
    }
}

// Remapped pixels are worked on in runs of 256; a picture wider than two
// of them comes out right on both sides of each run's end.
void a_wide_picture_is_remapped_across_runs() {
    constexpr u32 kW = 700;
    Rig t;
    const u32 screen = open_planar_screen(t.r, 3);
    const u32 palette[] = {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00,
                           0x0000FF, 0x808080, 0xFFFF00, 0x00FFFF};
    for (u32 i = 0; i < 8; ++i) {
        set_colour(t.r, screen, i, palette[i]);
    }
    const u32 window = open_window(t.r, screen);
    const u32 indexed = t.create_v43(kW, 2, 3);
    t.set_palette(indexed, std::vector<u32>(palette, palette + 8));
    const auto index_of = [](u32 x, u32 y) { return (x / 3 + y * 5) % 8; };
    for (u32 y = 0; y < 2; ++y) {
        for (u32 x = 0; x < kW; ++x) {
            t.r.put8(kPixels + y * kW + x, static_cast<u8>(index_of(x, y)));
        }
    }
    CHECK_EQ(t.write_pixels(indexed, kPixels, PBPAFMT_LUT8, kW, 0, 0, kW, 2), 1u);
    CHECK(lay_out(t, indexed, window, 1) != 0);
    const u32 dest = t.get(indexed, PDTA_DestBitMap);
    const u32 table = t.get(indexed, PDTA_ColorTable);
    const u32 table2 = t.get(indexed, PDTA_ColorTable2);
    for (u32 y = 0; y < 2; ++y) {
        for (const u32 from : {0u, 250u, 506u, 690u}) {
            for (u32 x = from; x < from + 10; ++x) {
                const u32 index = index_of(x, y);
                CHECK_EQ(planar_pixel(t.r, dest, x, y),
                         t.r.get8(((x + y) & 1) == 0 ? table + index : table2 + index));
                CHECK_EQ(t.r.get8(table + index), index);
            }
        }
    }
    // True colour without a screen keeps every pixel.
    const u32 ar = t.create_v43(kW, 1, 24);
    for (u32 x = 0; x < kW; ++x) {
        t.r.put8(kPixels + x * 3, static_cast<u8>(x));
        t.r.put8(kPixels + x * 3 + 1, static_cast<u8>(x >> 8));
        t.r.put8(kPixels + x * 3 + 2, static_cast<u8>(x * 7));
    }
    CHECK_EQ(t.write_pixels(ar, kPixels, PBPAFMT_RGB, kW * 3, 0, 0, kW, 1), 1u);
    CHECK_EQ(t.send(ar, {DTM_ASYNCLAYOUT, 0, 1}), 1u);
    const DeepBitmap* deep = t.r.graphics.deep(t.get(ar, PDTA_DestBitMap));
    CHECK(deep != nullptr);
    for (u32 x = 0; x < kW; ++x) {
        CHECK_EQ(t.r.get32(deep->pixels + x * 4),
                 0xFF000000u | ((x & 0xFF) << 16) | ((x >> 8) << 8) | ((x * 7) & 0xFF));
    }
    t.bo().dispose_object(ar);
    t.bo().dispose_object(indexed);
}

// A picture wider or taller than 4096 pixels is drawn from far inside it.
void pictures_past_4096_pixels_are_drawn() {
    // On a planar screen (no display depth code), an RGB16 or an ARGB32 one.
    constexpr u32 kPlanar = 9;
    struct Size {
        u32 width, height, sx, sy, code;
    };
    for (const Size& s : {Size{5000, 2, 4600, 0, kPlanar}, Size{4, 5000, 0, 4800, kPlanar},
                          Size{5000, 2, 4600, 0, 1}, Size{4, 5000, 0, 4800, 2}}) {
        Rig t;
        const bool deep = s.code != kPlanar;
        u32 screen = 0;
        if (s.code == 2) {
            display_modes::configure_hombre(1280, 800, 8 * kMiB);
            const u32 tags = t.r.tags(kTags + 0x100,
                                      {{SA_DisplayID, display_modes::hombre_id(0, 2)},
                                       {SA_Depth, 24}, {0, 0}});
            screen = t.r.intuition.open_screen(0, tags);
        } else {
            screen = deep ? open_hombre_screen(t, s.code) : open_planar_screen(t.r, 3);
        }
        CHECK(screen != 0);
        for (u32 i = 0; i < 8; ++i) {
            set_colour(t.r, screen, i, i * 0x242424);
        }
        const u32 window = open_window(t.r, screen);
        const u32 rp = t.r.get32(window + wd_RPort);
        const u32 object = t.create_v43(s.width, s.height, 3);
        std::vector<u32> palette(8);
        for (u32 i = 0; i < 8; ++i) {
            palette[i] = i * 0x242424;
        }
        t.set_palette(object, palette);
        const auto index_of = [](u32 x, u32 y) { return (x + y * 3) % 8; };
        const u32 row = t.r.exec.raw_alloc(s.width, MEMF_CLEAR);
        for (u32 y = 0; y < s.height; ++y) {
            for (u32 x = 0; x < s.width; ++x) {
                t.r.put8(row + x, static_cast<u8>(index_of(x, y)));
            }
            CHECK_EQ(t.write_pixels(object, row, PBPAFMT_LUT8, s.width, 0, y, s.width, 1), 1u);
        }
        CHECK(lay_out(t, object, window, 1) != 0);
        const u32 si = t.r.get32(object + gg_SpecialInfo);
        t.r.put32(si + si_TopHoriz, s.sx);
        t.r.put32(si + si_TopVert, s.sy);
        const u32 info = t.r.intuition.make_gadget_info(window);
        t.send(object, {GM_RENDER, info, rp, GREDRAW_REDRAW});
        t.r.intuition.free_gadget_info(info);
        // A true colour screen shows the colour of the index, a planar one
        // its pen, which has the same colour.
        const DeepBitmap* shown = t.r.graphics.deep(t.r.get32(rp + rp_BitMap));
        CHECK_EQ(shown != nullptr, deep);
        u32 wrong = 0;
        for (u32 y = 0; y < (s.height < 8 ? s.height : 8); ++y) {
            for (u32 x = 0; x < (s.width < 8 ? s.width : 8); ++x) {
                const u32 index = index_of(s.sx + x, s.sy + y);
                if (shown == nullptr) {
                    wrong += read_pixel(t.r, rp, x, y) != index ? 1 : 0;
                    continue;
                }
                const u32 bpp = bytes_per_pixel(shown->fmt);
                const u32 at = shown->pixels + y * shown->bytes_per_row + x * bpp;
                const u32 got = bpp == 2 ? t.r.get16(at) : t.r.get32(at) & 0xFFFFFF;
                const u8 c = static_cast<u8>(index * 0x24);
                wrong += got != (encode_rgb(shown->fmt, c, c, c) & 0xFFFFFF) ? 1 : 0;
            }
        }
        CHECK_EQ(wrong, 0u);
        t.bo().dispose_object(object);
        if (deep) {
            display_modes::configure_hombre(0, 0, 0);
        }
    }
}

}

int main() {
    opens_as_the_class_datatypes_library_asks_for();
    does_not_open_without_datatypesclass();
    new_object_has_storage_for_its_subclass();
    methods_it_leaves_go_on_without_a_run_of_their_own();
    first_layout_remaps_for_a_planar_screen();
    sparse_table_limits_the_pens();
    without_remap_the_source_is_shown();
    render_draws_from_the_scroll_offsets_and_marks_the_selection();
    set_renders_when_the_view_moves_and_answers_0();
    frame_box_copies_the_frame_info();
    deep_screen_gets_the_colours_themselves();
    write_saves_an_ilbm_of_the_source();
    copy_writes_the_selected_ilbm_to_the_clipboard();
    copy_writes_every_source_kind();
    copy_without_a_clipboard_device_fails();
    a_clipboard_write_that_fails_still_ends_the_clip();
    copy_reads_the_source_once_the_clipboard_is_open();
    a_clipboard_that_fails_fails_the_copy();
    a_run_that_ends_in_the_clipboard_leaves_its_request();
    dispose_gives_back_what_the_object_took();
    drawing_waits_for_no_layout();
    a_failed_remap_is_reported();
    free_source_bitmap_frees_the_source_after_the_remap();
    without_remap_a_deeper_screen_gets_a_copy();
    lut8_and_rgb16_screens();
    write_drops_the_mask_and_keeps_the_corner();
    write_saves_a_true_colour_ilbm();
    an_unknown_mode_becomes_the_best_one();
    a_replaced_bitmap_is_freed();
    an_ended_run_stays_ended();
    v43_attributes_are_stored_and_answered();
    pixel_writes_need_v43_and_stay_inside();
    indexed_writes_keep_indexes_and_make_a_grey_palette();
    true_colour_writes_store_argb();
    header_changes_reallocate_the_buffer();
    writes_and_reads_refuse_unreadable_memory();
    reads_need_a_source_and_stay_inside();
    pixel_arrays_start_at_the_rectangle();
    planar_reads_use_the_colour_registers_and_alpha();
    a_true_colour_picture_lays_out_on_argb32();
    a_true_colour_picture_lays_out_on_rgb16();
    a_true_colour_picture_lays_out_on_palette_screens();
    an_indexed_chunky_picture_lays_out_like_a_planar_one();
    a_transparent_index_masks_the_render();
    an_alpha_channel_thresholds_a_mask_and_blends();
    a_chunky_picture_writes_as_an_ilbm();
    chunky_sources_are_freed_when_they_should_be();
    chunky_pictures_without_a_screen_keep_their_pixels();
    chunky_pictures_without_remap();
    translucency_is_recorded_at_the_layout();
    a_grey_palette_follows_new_colour_tables();
    a_source_that_goes_meanwhile_is_left_alone();
    a_true_colour_source_that_goes_meanwhile_is_left_alone();
    a_true_colour_write_fails_on_pixels_that_change_meanwhile();
    a_true_colour_source_that_goes_while_rows_are_built();
    a_source_that_goes_while_the_file_is_written();
    a_masked_render_follows_the_scroll_offsets();
    layouts_again_and_their_masks_and_cubes_leak_nothing();
    a_wide_picture_is_remapped_across_runs();
    pictures_past_4096_pixels_are_drawn();
    return check::finish("test_picture_dt");
}
