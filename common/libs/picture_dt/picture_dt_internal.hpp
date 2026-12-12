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

#include "picture_dt.hpp"

#include "../../image/ilbm.hpp"
#include "../../image/remap.hpp"
#include "../boopsi.hpp"
#include "../dos/dos.hpp"
#include "../graphics/graphics.hpp"
#include "../intuition/intuition.hpp"
#include "../lock_set.hpp"
#include "../tags.hpp"

namespace hombre {

using m68k::Machine;
using native::Bus;
using native::LogLine;
using namespace ndk;
namespace ilbm = image::ilbm;
namespace remap = image::remap;

// What the parts of picture.datatype share.
namespace picture_dt_detail {

// Attributes (datatypes/datatypesclass.h, datatypes/pictureclass.h).
inline constexpr u32 DTA_Dummy = 0x80001000;
inline constexpr u32 DTA_TopVert = DTA_Dummy + 11;
inline constexpr u32 DTA_VisibleVert = DTA_Dummy + 12;
inline constexpr u32 DTA_TotalVert = DTA_Dummy + 13;
inline constexpr u32 DTA_TopHoriz = DTA_Dummy + 15;
inline constexpr u32 DTA_VisibleHoriz = DTA_Dummy + 16;
inline constexpr u32 DTA_TotalHoriz = DTA_Dummy + 17;
inline constexpr u32 DTA_Title = DTA_Dummy + 20;
inline constexpr u32 DTA_Methods = DTA_Dummy + 24;
inline constexpr u32 DTA_Busy = DTA_Dummy + 28;
inline constexpr u32 DTA_ErrorLevel = DTA_Dummy + 32;
inline constexpr u32 DTA_ErrorNumber = DTA_Dummy + 33;
inline constexpr u32 DTA_Domain = DTA_Dummy + 104;
inline constexpr u32 DTA_ObjName = DTA_Dummy + 109;
inline constexpr u32 DTA_FrameInfo = DTA_Dummy + 116;
inline constexpr u32 DTA_SelectDomain = DTA_Dummy + 121;
inline constexpr u32 DTA_NominalVert = DTA_Dummy + 124;
inline constexpr u32 DTA_NominalHoriz = DTA_Dummy + 125;

inline constexpr u32 PDTA_ModeID = DTA_Dummy + 200;
inline constexpr u32 PDTA_BitMapHeader = DTA_Dummy + 201;
inline constexpr u32 PDTA_BitMap = DTA_Dummy + 202;
inline constexpr u32 PDTA_ColorRegisters = DTA_Dummy + 203;
inline constexpr u32 PDTA_CRegs = DTA_Dummy + 204;
inline constexpr u32 PDTA_GRegs = DTA_Dummy + 205;
inline constexpr u32 PDTA_ColorTable = DTA_Dummy + 206;
inline constexpr u32 PDTA_ColorTable2 = DTA_Dummy + 207;
inline constexpr u32 PDTA_Allocated = DTA_Dummy + 208;
inline constexpr u32 PDTA_NumColors = DTA_Dummy + 209;
inline constexpr u32 PDTA_NumAlloc = DTA_Dummy + 210;
inline constexpr u32 PDTA_Remap = DTA_Dummy + 211;
inline constexpr u32 PDTA_Screen = DTA_Dummy + 212;
inline constexpr u32 PDTA_FreeSourceBitMap = DTA_Dummy + 213;
inline constexpr u32 PDTA_Grab = DTA_Dummy + 214;
inline constexpr u32 PDTA_DestBitMap = DTA_Dummy + 215;
inline constexpr u32 PDTA_ClassBitMap = DTA_Dummy + 216;
inline constexpr u32 PDTA_NumSparse = DTA_Dummy + 217;
inline constexpr u32 PDTA_SparseTable = DTA_Dummy + 218;
inline constexpr u32 PDTA_SourceMode = DTA_Dummy + 250;
inline constexpr u32 PDTA_DestMode = DTA_Dummy + 251;
inline constexpr u32 PDTA_UseFriendBitMap = DTA_Dummy + 255;
inline constexpr u32 PDTA_AlphaChannel = DTA_Dummy + 256;
inline constexpr u32 PDTA_MaskPlane = DTA_Dummy + 258;
inline constexpr u32 PDTA_ObtainPixelBuffer = DTA_Dummy + 260;
inline constexpr u32 PDTA_SubClassRendersAll = DTA_Dummy + 261;
inline constexpr u32 OBP_Precision = 0x84000000;

// The interface modes of PDTA_SourceMode and PDTA_DestMode, and the formats
// and masking kinds of the V43 pixel array messages.
inline constexpr u32 PMODE_V42 = 0;
inline constexpr u32 PMODE_V43 = 1;
inline constexpr u32 PBPAFMT_RGB = 0;
inline constexpr u32 PBPAFMT_RGBA = 1;
inline constexpr u32 PBPAFMT_ARGB = 2;
inline constexpr u32 PBPAFMT_LUT8 = 3;
inline constexpr u32 PBPAFMT_GREY8 = 4;
inline constexpr u32 mskHasTransparentColor = 2;
inline constexpr u32 mskHasAlpha = 4;

// Methods.
inline constexpr u32 DTM_FRAMEBOX = 0x601;
inline constexpr u32 DTM_PROCLAYOUT = 0x602;
inline constexpr u32 DTM_ASYNCLAYOUT = 0x603;
inline constexpr u32 DTM_SELECT = 0x605;
inline constexpr u32 DTM_CLEARSELECTED = 0x606;
inline constexpr u32 DTM_COPY = 0x607;
inline constexpr u32 DTM_WRITE = 0x650;
inline constexpr u32 PDTM_WRITEPIXELARRAY = 0x660;
inline constexpr u32 PDTM_READPIXELARRAY = 0x661;

// The stipple a selection is marked with: four rows, a pixel in four.
inline constexpr u16 kStipple[] = {0x4444, 0x1111, 0x4444, 0x1111};
inline constexpr u32 kStippleRowsLog2 = 2;
inline constexpr u32 kSelectPen = 2;

// struct DTSpecialInfo, which datatypesclass keeps for every object.
inline constexpr u32 si_Lock = 0;
inline constexpr u32 si_Flags = 46;
inline constexpr u32 si_TopVert = 50;
inline constexpr u32 si_VisVert = 54;
inline constexpr u32 si_TotVert = 58;
inline constexpr u32 si_OTopVert = 62;
inline constexpr u32 si_VertUnit = 66;
inline constexpr u32 si_TopHoriz = 70;
inline constexpr u32 si_VisHoriz = 74;
inline constexpr u32 si_TotHoriz = 78;
inline constexpr u32 si_OTopHoriz = 82;
inline constexpr u32 si_HorizUnit = 86;
inline constexpr u32 DTSIF_LAYOUT = 1;
inline constexpr u32 DTSIF_HIGHLIGHT = 0x10;

// struct FrameInfo.
inline constexpr u32 fri_PropertyFlags = 0;
inline constexpr u32 fri_Resolution = 4;
inline constexpr u32 fri_RedBits = 8;
inline constexpr u32 fri_Width = 12;
inline constexpr u32 fri_Height = 16;
inline constexpr u32 fri_Depth = 20;
inline constexpr u32 fri_ColorMap = 28;
inline constexpr u32 FrameInfo_SIZEOF = 36;

// struct DisplayInfo and struct DimensionInfo (graphics/displayinfo.h).
inline constexpr u32 DTAG_DISP = 0x80000000;
inline constexpr u32 DTAG_DIMS = 0x80001000;
inline constexpr u32 dis_NotAvailable = 16;
inline constexpr u32 dis_PropertyFlags = 18;
inline constexpr u32 dis_Resolution = 22;
inline constexpr u32 dis_RedBits = 40;
inline constexpr u32 DisplayInfo_SIZEOF = 56;
inline constexpr u32 dim_MaxDepth = 16;
inline constexpr u32 DimensionInfo_SIZEOF = 88;
inline constexpr u32 BIDTAG_DIPFMustHave = 0x80000001;
inline constexpr u32 BIDTAG_NominalWidth = 0x80000004;
inline constexpr u32 BIDTAG_NominalHeight = 0x80000005;
inline constexpr u32 BIDTAG_DesiredWidth = 0x80000006;
inline constexpr u32 BIDTAG_DesiredHeight = 0x80000007;
inline constexpr u32 BIDTAG_Depth = 0x80000008;
inline constexpr u32 BIDTAG_SourceID = 0x8000000A;
inline constexpr u32 DIPF_IS_HAM = 0x8;
inline constexpr u32 DIPF_IS_EXTRAHALFBRITE = 0x1000;
inline constexpr u32 kHamMode = 0x800;
inline constexpr u32 kHalfBriteMode = 0x80;
inline constexpr u32 kInvalidId = 0xFFFFFFFF;
// A LUT8 bitmap of a graphics card, as AllocBitMap's BMF_SPECIALFMT asks
// for one with PIXFMT_LUT8 in the flags' top byte.
inline constexpr u32 BMF_SPECIALFMT = 0x80;
inline constexpr u32 PIXFMT_LUT8 = 0;
inline constexpr u32 kCopy = 0xC0;

// The struct BitMapHeader the class keeps and its subclass fills.
inline constexpr u32 bmh_Width = 0;
inline constexpr u32 bmh_Height = 2;
inline constexpr u32 bmh_Left = 4;
inline constexpr u32 bmh_Top = 6;
inline constexpr u32 bmh_Depth = 8;
inline constexpr u32 bmh_Masking = 9;
inline constexpr u32 bmh_Transparent = 12;
inline constexpr u32 bmh_XAspect = 14;
inline constexpr u32 bmh_YAspect = 15;
inline constexpr u32 bmh_PageWidth = 16;
inline constexpr u32 bmh_PageHeight = 18;
inline constexpr u32 BitMapHeader_SIZEOF = 20;

// The instance data, in guest memory after datatypesclass's.
inline constexpr u32 kModeId = 0;
inline constexpr u32 kHeader = 4;
inline constexpr u32 kGrab = 24;
// The bitmap PDTA_BitMap handed over, which the class frees; the source the
// layout reads (PDTA_BitMap's or PDTA_ClassBitMap's); the destination.
inline constexpr u32 kOwnedSource = 28;
inline constexpr u32 kSource = 32;
inline constexpr u32 kDest = 36;
inline constexpr u32 kScreen = 40;
// One block of exec's memory for all colour tables, and its size.
inline constexpr u32 kColours = 44;
inline constexpr u32 kColoursBytes = 48;
inline constexpr u32 kCRegs = 52;
inline constexpr u32 kGRegs = 56;
inline constexpr u32 kColorTable = 60;
inline constexpr u32 kColorTable2 = 64;
inline constexpr u32 kAllocated = 68;
inline constexpr u32 kNumColors = 72;  // word
inline constexpr u32 kNumAlloc = 74;   // word
// The ColorMap the pens of the allocated list came from.
inline constexpr u32 kColorMap = 76;
inline constexpr u32 kFlags = 80;
inline constexpr u32 kPrecision = 84;
inline constexpr u32 kNumSparse = 88;  // word
inline constexpr u32 kSparseTable = 92;
// From 96 on: the V43 interface's source and destination modes, the friend
// bitmap choice, the mask plane and the chunky source buffer.
inline constexpr u32 kSourceMode = 96;
inline constexpr u32 kDestMode = 100;
inline constexpr u32 kUseFriend = 104;
inline constexpr u32 kMaskPlane = 108;
inline constexpr u32 kMaskBytes = 112;
inline constexpr u32 kPixelData = 116;
inline constexpr u32 kPixelWidth = 120;
inline constexpr u32 kPixelHeight = 124;
inline constexpr u32 kPixelDepth = 128;
inline constexpr u32 kPixelBytes = 132;
inline constexpr u32 kInstBytes = 160;

// kFlags.
inline constexpr u32 kRemap = 1;
inline constexpr u32 kFreeSource = 2;
inline constexpr u32 kSparse = 4;
// The destination is the source bitmap itself.
inline constexpr u32 kAlias = 8;
// The 256 colours of the indexed source are a grey ramp.
inline constexpr u32 kGrey = 16;
// What the first layout found: some pixel is translucent (an alpha below
// opaque, or the transparent index), and the source was true colour with
// an alpha channel.
inline constexpr u32 kTranslucent = 32;
inline constexpr u32 kAlphaSource = 64;

// A colour index takes this many entries of the tables at most.
inline constexpr u32 kMaxPens = 256;
// Remapped pixels are worked on in runs of this many, and other tasks get
// a turn after about every kYieldPixels of them.
inline constexpr u32 kRun = 256;
inline constexpr u32 kYieldPixels = 65536;
// What DTM_WRITE and DTM_COPY gather before they write, in guest memory.
inline constexpr u32 kWriteBuffer = 16384;
inline constexpr u32 kMaxName = 256;

// clipboard.device's name, its struct IOClipReq (io_ClipID after
// io_Offset) and the unit DTM_COPY writes to.
inline constexpr char kClipboardName[] = "clipboard.device";
inline constexpr u32 io_ClipID = 48;
inline constexpr u32 kClipboardRequest = 52;

// Guest memory for the arguments of a call, freed when it goes.
class Scratch {
public:
    Scratch(Exec& exec, u32 bytes) : exec_(exec), bytes_(bytes) {
        addr_ = exec.alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    }
    ~Scratch() {
        if (addr_ != 0) {
            exec_.free_mem(addr_, bytes_);
        }
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
    u32 at() const { return addr_; }

private:
    Exec& exec_;
    u32 bytes_;
    u32 addr_ = 0;
};

struct Rgb {
    u8 r = 0;
    u8 g = 0;
    u8 b = 0;
};

// A planar bitmap as the class reads and writes it.
struct Planar {
    u32 bytes_per_row = 0;
    u32 rows = 0;
    u32 depth = 0;
    u32 planes[8]{};
};

// The source the layout, the frame info and the pixel array messages read:
// a planar bitmap a subclass handed over, the chunky buffer a first V43
// write made, or neither.
enum class SourceKind { None, Planar, Indexed, Argb };

struct Source {
    SourceKind kind = SourceKind::None;
    Planar planar;
    u32 bitmap = 0;
    u32 pixels = 0;
    u32 width = 0;
    u32 height = 0;
    u32 depth = 0;
};

// One source pixel as the class uses it: its colour, its alpha and, for an
// indexed source, the index it came from.
struct Pixel {
    Rgb colour;
    u8 alpha = 255;
    u8 index = 0;
};

// What reading pixels takes from the object, once for a whole call: the
// colours of the indexes, black past those the tables hold, and how the
// header makes pixels transparent.
struct Colours {
    Rgb of[kMaxPens];
    u32 masking = 0;
    u32 transparent = 0;
};

inline bool load_planar(Bus& b, u32 bitmap, Planar& out) {
    out.bytes_per_row = b.r16(bitmap + bm_BytesPerRow);
    out.rows = b.r16(bitmap + bm_Rows);
    out.depth = b.r8(bitmap + bm_Depth);
    if (!b.ok() || out.depth == 0 || out.depth > 8) {
        return false;
    }
    for (u32 p = 0; p < out.depth; ++p) {
        out.planes[p] = b.r32(bitmap + bm_Planes + p * 4);
    }
    return b.ok();
}

}

struct PictureDataType::Ops {
    PictureDataType& p;
    Bus b;
    u32 cl;
    u32 object;
    u32 data;

    Ops(PictureDataType& self, u32 cls, u32 obj)
        : p(self), b(*self.machine_), cl(cls), object(obj), data(0) {
        const u32 own = self.class_ptr() != 0 ? self.class_ptr() : cls;
        data = obj + b.r16(own + cl_InstOffset);
    }

    Boopsi& boopsi() { return p.intuition_->boopsi(); }
    bool stopped() const { return !b.ok() || p.machine_->cpu.exit != m68k::ExitReason::None; }

    u32 get(u32 offset) { return b.r32(data + offset); }
    void put(u32 offset, u32 value) { b.w32(data + offset, value); }
    u32 header16(u32 field) { return b.r16(data + picture_dt_detail::kHeader + field); }
    u32 flags() { return get(picture_dt_detail::kFlags); }
    u32 special_info() { return b.r32(object + gg_SpecialInfo); }
    u32 gadget_id() { return b.r16(object + gg_GadgetID); }
    u32 masking() {
        return b.r8(data + picture_dt_detail::kHeader + picture_dt_detail::bmh_Masking);
    }
    u32 transparent() { return header16(picture_dt_detail::bmh_Transparent); }

    picture_dt_detail::Source load_source();

    bool has_source() {
        return get(picture_dt_detail::kPixelData) != 0 || get(picture_dt_detail::kSource) != 0;
    }

    bool same_source(const picture_dt_detail::Source& src);

    // A library function through its vector; 0 when the call failed, which
    // has ended the run.
    u32 call(u32 base, u32 lvo, const LibraryCall& args) {
        u32 d0 = 0;
        return base != 0 && p.exec_->call_library(base, lvo, args, d0) ? d0 : 0;
    }
    u32 gfx(u32 lvo, const LibraryCall& args) {
        return call(p.graphics_->graphics_base(), lvo, args);
    }
    u32 intuition(u32 lvo, const LibraryCall& args) {
        return call(p.intuition_->intuition_base(), lvo, args);
    }
    u32 exec(u32 lvo, u32 a0);

    u32 attr(u32 id);

    void notify(const u32* pairs, u32 count, u32 ginfo) {
        boopsi().notify_attrs(object, pairs, count, ginfo, 0);
    }

    void render(u32 ginfo, u32 redraw);

    void free_bitmap(u32 bitmap);

    void wait_blit() { gfx(graphics_lvo::WaitBlit, LibraryCall{}); }

    void release_remap();

    void make_colour_tables(u32 count);

    void release_pens();

    void free_pixel_data();

    void make_grey_palette();

    bool ensure_pixel_buffer(u32 format);

    void load_colours(picture_dt_detail::Colours& out);

    bool read_index_run(const picture_dt_detail::Source& src, u32 y, u32 x0, u32 count, u8* out);

    bool read_pixels(const picture_dt_detail::Source& src, u32 y, u32 x0, u32 count,
                     const picture_dt_detail::Colours& colours, picture_dt_detail::Pixel* out);

    bool any_clear_alpha(const picture_dt_detail::Source& src, u32 x0, u32 y0, u32 width,
                         u32 height, bool& found);

    bool any_translucent(const picture_dt_detail::Source& src, bool& found);

    // The FrameInfo datatypesclass keeps, which DTM_FRAMEBOX hands out.
    u32 frame_info() { return attr(picture_dt_detail::DTA_FrameInfo); }

    void mode_changed();

    void source_changed();

    void replace_owned(u32 bitmap);

    u32 set_attrs(u32 list);

    u32 om_new(u32 msg);

    u32 om_dispose(u32 msg);

    u32 om_set(u32 msg);

    u32 om_get(u32 msg);

    void notify_busy(u32 ginfo) {
        const u32 pairs[] = {GA_ID, gadget_id(), picture_dt_detail::DTA_Busy, 1};
        notify(pairs, 2, ginfo);
    }

    u32 gm_layout(u32 msg);

    u32 proc_layout(u32 msg);

    // The screen's colours, when the source has its tables: the pen each
    // colour index becomes (pens) and the one it alternates with (second),
    // or on a deep destination of true colour, each index's pixel value.
    struct Mapping {
        u32 value[picture_dt_detail::kMaxPens];
        u32 second[picture_dt_detail::kMaxPens];
        bool converts = false;
        // The levels of the colour cube a true colour source is dithered
        // into on a palette destination.
        u32 levels = 0;
    };

    bool pause(u32 y, u32 width, const picture_dt_detail::Source& src, u32 dest = 0);

    bool used_indexes(const picture_dt_detail::Source& src, u32 width, u32 height,
                      bool (&used)[picture_dt_detail::kMaxPens]);

    bool used_cube(const picture_dt_detail::Source& src, u32 levels,
                   bool (&used)[picture_dt_detail::kMaxPens]);

    picture_dt_detail::Rgb creg(u32 index);

    bool choose_pens(u32 screen, const bool (&used)[picture_dt_detail::kMaxPens], Mapping& map);

    void true_colours(PixFmt fmt, Mapping& map);

    u32 cube_pen(const picture_dt_detail::Pixel& pixel, u32 x, u32 y, const Mapping& map);

    u32 true_colour_value(PixFmt fmt, bool planar, const picture_dt_detail::Pixel& pixel, u32 x,
                          u32 y, const Mapping& map, bool alpha);

    bool convert(const picture_dt_detail::Source& src, u32 dest, u32 width, u32 height,
                 const Mapping& map);

    bool make_cube(u32 levels);

    u32 make_mask(const picture_dt_detail::Source& src, u32 dest);

    u32 alloc_destination(u32 width, u32 height, u32 depth, u32 flags, u32 friend_bitmap);

    u32 make_pixel_destination(const picture_dt_detail::Source& src, u32 screen);

    u32 make_destination(u32 screen);

    void log_layout(u32 error);

    u32 layout(u32 msg);

    u32 gm_render(u32 msg);

    void draw(u32 rp, u32 domain, u32 select, u32 si, u32 dest);

    u32 frame_box(u32 msg);

    // Where an ILBM's bytes go, a buffer at a time: their guest address and
    // length.
    struct Sink {
        bool (*emit)(void* ctx, u32 bytes, u32 length);
        void* ctx;
    };

    // What the ILBM DTM_WRITE or DTM_COPY writes says of itself, for its
    // log line.
    struct Written {
        u32 width = 0;
        u32 height = 0;
        u32 depth = 0;
    };

    // The header, colours and name of the picture, or of the part of it
    // selected, which both methods write.
    struct Ilbm {
        ilbm::Picture picture;
        u8 colours[picture_dt_detail::kMaxPens * 3];
        u8 name[picture_dt_detail::kMaxName];
        picture_dt_detail::Source source;
    };

    struct FileSink {
        Ops* ops;
        u32 file;
    };

    static bool emit_file(void* ctx, u32 bytes, u32 length);

    // The clipboard.device write of one clip: its own message port and
    // IOClipReq, the device opened on unit 0. A clip it started is ended
    // with CMD_UPDATE whatever became of the writes, as the autodoc has it;
    // CloseDevice and the memory go when it goes, unless the run ended
    // while the device had the request.
    class Clipboard {
    public:
        explicit Clipboard(Ops& ops) : ops_(ops) {}
        ~Clipboard() { close(); }
        Clipboard(const Clipboard&) = delete;
        Clipboard& operator=(const Clipboard&) = delete;

        bool open(const char*& why) {
            port_ = ops_.p.exec_->create_port();
            if (port_ == 0) {
                why = "no memory";
                return false;
            }
            req_ = ops_.p.exec_->alloc_mem(picture_dt_detail::kClipboardRequest,
                                           MEMF_PUBLIC | MEMF_CLEAR);
            if (req_ == 0) {
                why = "no memory";
                return false;
            }
            Bus& b = ops_.b;
            picture_dt_detail::Scratch name(*ops_.p.exec_,
                                            sizeof picture_dt_detail::kClipboardName);
            if (name.at() == 0) {
                why = "no memory";
                return false;
            }
            b.w8(req_ + LN_TYPE, NT_REPLYMSG);
            b.w32(req_ + mn_ReplyPort, port_);
            b.w16(req_ + mn_Length, picture_dt_detail::kClipboardRequest);
            for (u32 i = 0; i < sizeof picture_dt_detail::kClipboardName; ++i) {
                b.w8(name.at() + i, static_cast<u8>(picture_dt_detail::kClipboardName[i]));
            }
            LibraryCall args;
            args.a[0] = name.at();
            args.a[1] = req_;
            u32 d0 = 0;
            held_ = true;
            if (!ops_.p.exec_->call_library(ops_.p.exec_->exec_base(), exec_lvo::OpenDevice, args,
                                            d0) ||
                !b.ok()) {
                why = "clipboard.device could not be opened";
                return false;
            }
            held_ = false;
            if (static_cast<i8>(b.r8(req_ + io_Error)) != 0) {
                why = "no clipboard.device";
                return false;
            }
            device_ = true;
            return true;
        }

        bool write(u32 bytes, u32 length, const char*& why) {
            return command(CMD_WRITE, bytes, length, "a clipboard write failed", why);
        }

        bool finish(const char*& why) {
            return !started_ || command(CMD_UPDATE, 0, 0, "the clipboard update failed", why);
        }

    private:
        bool command(u16 cmd, u32 data, u32 length, const char* failure, const char*& why) {
            Bus& b = ops_.b;
            b.w16(req_ + io_Command, cmd);
            b.w32(req_ + io_Length, length);
            b.w32(req_ + io_Data, data);
            LibraryCall args;
            args.a[1] = req_;
            u32 d0 = 0;
            held_ = true;
            if (!ops_.p.exec_->call_library(ops_.p.exec_->exec_base(), exec_lvo::DoIO, args,
                                            d0)) {
                return false;
            }
            held_ = false;
            started_ = started_ || b.r32(req_ + picture_dt_detail::io_ClipID) != 0;
            if (!b.ok()) {
                return false;
            }
            // A write the device took only part of failed as well.
            if (static_cast<i8>(b.r8(req_ + io_Error)) != 0 ||
                (cmd == CMD_WRITE && b.r32(req_ + io_Actual) != length)) {
                if (why == nullptr) {
                    why = failure;
                }
                return false;
            }
            return true;
        }

        void close() {
            // A run that ended while the device had the request may have
            // left it, and the port it replies to, in the device's hands:
            // they stay.
            if (held_) {
                return;
            }
            if (device_ && !ops_.stopped()) {
                LibraryCall args;
                args.a[1] = req_;
                u32 d0 = 0;
                ops_.p.exec_->call_library(ops_.p.exec_->exec_base(), exec_lvo::CloseDevice, args,
                                           d0);
            }
            if (req_ != 0) {
                ops_.p.exec_->free_mem(req_, picture_dt_detail::kClipboardRequest);
            }
            ops_.p.exec_->delete_port(port_);
        }

        Ops& ops_;
        u32 port_ = 0;
        u32 req_ = 0;
        bool device_ = false;
        bool started_ = false;
        bool held_ = false;
    };

    struct ClipSink {
        Clipboard* clipboard;
        const char*& why;
    };

    static bool emit_clip(void* ctx, u32 bytes, u32 length) {
        ClipSink& sink = *static_cast<ClipSink*>(ctx);
        return sink.clipboard->write(bytes, length, sink.why);
    }

    u32 select(u32 msg, bool clear);

    bool prepare(Ilbm& out, const char*& why);

    u32 write_ilbm(const Ilbm& il, const Sink& sink, Written& out, const char*& why);

    u32 write(u32 msg);

    u32 copy(u32);

    u32 write_pixel_array(u32 msg);

    u32 read_pixel_array(u32 msg);
};

}
