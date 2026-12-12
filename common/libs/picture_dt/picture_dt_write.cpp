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

#include "picture_dt_internal.hpp"

#include "../dos/dos.hpp"

namespace hombre {

using namespace picture_dt_detail;

namespace {

// struct DTSpecialInfo, which datatypesclass keeps for every object.
constexpr u32 DTSIF_HIGHLIGHT = 0x10;

// The struct BitMapHeader the class keeps and its subclass fills.
constexpr u32 bmh_XAspect = 14;
constexpr u32 bmh_YAspect = 15;

// What DTM_WRITE and DTM_COPY gather before they write, in guest memory.
constexpr u32 kWriteBuffer = 16384;

}

bool PictureDataType::Ops::emit_file(void* ctx, u32 bytes, u32 length) {
    FileSink& sink = *static_cast<FileSink*>(ctx);
    LibraryCall args;
    args.d[1] = sink.file;
    args.d[2] = bytes;
    args.d[3] = length;
    return sink.ops->call(sink.ops->p.dos_, dos_lvo::Write, args) == length &&
           !sink.ops->stopped();
}

// DTM_SELECT and DTM_CLEARSELECTED: datatypesclass has the selection
// already; the picture is drawn again with it, or without.
u32 PictureDataType::Ops::select(u32 msg, bool clear) {
    const u32 si = special_info();
    if (clear && si != 0) {
        b.w32(si + si_Flags, b.r32(si + si_Flags) & ~DTSIF_HIGHLIGHT);
    }
    render(b.r32(msg + 4), GREDRAW_REDRAW);
    return 0;
}

// The header, colours and name of the source bitmap, or of the part of
// it selected, for DTM_WRITE and DTM_COPY to write.
bool PictureDataType::Ops::prepare(Ilbm& out, const char*& why) {
    out.source = load_source();
    const Source& src = out.source;
    if (src.kind != SourceKind::Planar && src.kind != SourceKind::Indexed &&
        src.kind != SourceKind::Argb) {
        why = "no planar source bitmap";
        return false;
    }
    ilbm::Picture& pic = out.picture;
    ilbm::Header& h = pic.header;
    const u32 width = header16(bmh_Width);
    const u32 height = header16(bmh_Height);
    u32 x0 = 0;
    u32 y0 = 0;
    u32 w = width;
    u32 hgt = height;
    if (src.kind == SourceKind::Planar) {
        const u32 across = src.planar.bytes_per_row * 8;
        w = width < across ? width : across;
        hgt = height < src.planar.rows ? height : src.planar.rows;
    } else {
        w = width < src.width ? width : src.width;
        hgt = height < src.height ? height : src.height;
    }
    const u32 select = attr(DTA_SelectDomain);
    if (select != 0) {
        const i32 sx = static_cast<i16>(b.r16(select));
        const i32 sy = static_cast<i16>(b.r16(select + 2));
        const i32 ex = sx + static_cast<i16>(b.r16(select + 4));
        const i32 ey = sy + static_cast<i16>(b.r16(select + 6));
        const i32 cx0 = sx < 0 ? 0 : sx;
        const i32 cy0 = sy < 0 ? 0 : sy;
        const i32 cx1 = ex > static_cast<i32>(w) ? static_cast<i32>(w) : ex;
        const i32 cy1 = ey > static_cast<i32>(hgt) ? static_cast<i32>(hgt) : ey;
        if (cx1 > cx0 && cy1 > cy0) {
            x0 = static_cast<u32>(cx0);
            y0 = static_cast<u32>(cy0);
            w = static_cast<u32>(cx1 - cx0);
            hgt = static_cast<u32>(cy1 - cy0);
        }
    }
    if (w == 0 || hgt == 0) {
        why = "an empty picture";
        return false;
    }
    if (w > ilbm::kMaxSide || hgt > ilbm::kMaxSide) {
        why = "a side is past 16383 pixels";
        return false;
    }
    h.width = static_cast<u16>(w);
    h.height = static_cast<u16>(hgt);
    // The corner of the part written, as the header records it.
    h.left = static_cast<i16>(x0);
    h.top = static_cast<i16>(y0);
    if (src.kind == SourceKind::Argb) {
        h.depth = static_cast<u8>(ilbm::kTrueColourDepth);
    } else {
        h.depth = static_cast<u8>(b.r8(data + kHeader + bmh_Depth));
        if (h.depth == 0 || h.depth > src.depth) {
            h.depth = static_cast<u8>(src.depth);
        }
    }
    const u32 masking = b.r8(data + kHeader + bmh_Masking);
    if (src.kind == SourceKind::Argb) {
        // A mask plane goes out only for a translucent rectangle.
        h.masking = 0;
        if (masking == mskHasAlpha) {
            bool clear = false;
            if (!any_clear_alpha(src, x0, y0, w, hgt, clear)) {
                why = "reading the source failed";
                return false;
            }
            if (clear) {
                h.masking = ilbm::kMaskHasMask;
            }
        }
    } else {
        // An indexed picture's mask plane is not kept, so none is written.
        h.masking = static_cast<u8>(masking == 1 ? 0 : masking);
    }
    h.compression = ilbm::kCompressByteRun1;
    h.transparent = static_cast<u16>(header16(bmh_Transparent));
    h.x_aspect = static_cast<u8>(b.r8(data + kHeader + bmh_XAspect));
    h.y_aspect = static_cast<u8>(b.r8(data + kHeader + bmh_YAspect));
    h.page_width = static_cast<i16>(header16(bmh_PageWidth));
    h.page_height = static_cast<i16>(header16(bmh_PageHeight));
    const u32 mode = get(kModeId);
    pic.has_mode = mode != kInvalidId;
    pic.mode_id = mode;
    u32 count = b.r16(data + kNumColors);
    u32 limit = 1u << h.depth;
    if ((mode & kHamMode) != 0 && pic.has_mode && h.depth > 2) {
        limit = 1u << (h.depth - 2);
    }
    count = count < limit ? count : limit;
    const u32 registers = get(kColours);
    if (h.depth <= ilbm::kMaxDepth && registers != 0 && count != 0) {
        const u8* from = b.bytes_at(registers, count * 3);
        if (from == nullptr) {
            return false;
        }
        for (u32 i = 0; i < count * 3; ++i) {
            out.colours[i] = from[i];
        }
        pic.colours = out.colours;
        pic.colour_count = count;
    }
    const u32 name_at = attr(DTA_ObjName);
    if (name_at != 0) {
        u32 n = 0;
        while (n + 1 < kMaxName) {
            out.name[n] = static_cast<u8>(b.r8(name_at + n));
            if (!b.ok() || out.name[n] == 0) {
                break;
            }
            ++n;
        }
        out.name[n] = 0;
        pic.name = out.name;
        pic.name_length = n + 1;
    }
    return !stopped();
}

// Writes the prepared picture as an ILBM through sink, a buffer at a
// time. 1 when all of it went; 0 when the source went while other tasks
// ran or sink failed.
u32 PictureDataType::Ops::write_ilbm(const Ilbm& il, const Sink& sink, Written& out,
                                     const char*& why) {
    const Source& src = il.source;
    const ilbm::Picture& pic = il.picture;
    const ilbm::Header& h = pic.header;
    const u32 w = h.width;
    const u32 hgt = h.height;
    const u32 x0 = static_cast<u16>(h.left);
    const u32 y0 = static_cast<u16>(h.top);
    Scratch buffer(*p.exec_, kWriteBuffer);
    if (buffer.at() == 0) {
        why = "no memory";
        return 0;
    }
    u32 filled = 0;
    const auto flush = [&] {
        if (filled == 0) {
            return true;
        }
        const bool ok = sink.emit(sink.ctx, buffer.at(), filled) && !stopped();
        filled = 0;
        return ok;
    };
    const auto emit = [&](const u8* bytes, u32 n) {
        while (n != 0) {
            const u32 room = kWriteBuffer - filled;
            const u32 part = n < room ? n : room;
            u8* to = b.bytes_at(buffer.at() + filled, part);
            if (to == nullptr) {
                return false;
            }
            for (u32 i = 0; i < part; ++i) {
                to[i] = bytes[i];
            }
            filled += part;
            bytes += part;
            n -= part;
            if (filled != kWriteBuffer) {
                continue;
            }
            if (!flush()) {
                return false;
            }
            // The sink lets other tasks run while it takes the bytes:
            // the rows still to come are read from the source only
            // while it is the one it was.
            if (!same_source(src)) {
                why = "the source went away";
                return false;
            }
        }
        return true;
    };
    bool written = false;
    if (src.kind == SourceKind::Argb) {
        // Every plane row of a source row is made together, in guest
        // memory, once for each of the writer's two passes over it.
        const u32 row_bytes = ilbm::row_bytes(w);
        const u32 planes = h.depth + (h.masking == ilbm::kMaskHasMask ? 1u : 0u);
        Scratch rows(*p.exec_, planes * row_bytes);
        u8* picture_rows = rows.at() != 0 ? b.bytes_at(rows.at(), planes * row_bytes)
                                          : nullptr;
        if (picture_rows == nullptr) {
            why = "no memory";
            return 0;
        }
        u32 built = 0xFFFFFFFFu;
        const auto build = [&](u32 y) {
            if (built == y) {
                return true;
            }
            if (!pause(y, w, src)) {
                why = "the source went away";
                return false;
            }
            const u64 from = u64{src.pixels} + (u64{y0 + y} * src.width + x0) * 4;
            if (from + u64{w} * 4 > 0x100000000ull) {
                why = "the source could not be read";
                return false;
            }
            const u8* pixels = b.bytes_at(static_cast<u32>(from), w * 4);
            if (pixels == nullptr) {
                why = "the source could not be read";
                return false;
            }
            for (u32 i = 0; i < planes * row_bytes; ++i) {
                picture_rows[i] = 0;
            }
            u8* mask_row = h.masking == ilbm::kMaskHasMask
                               ? picture_rows + h.depth * row_bytes
                               : nullptr;
            for (u32 x = 0; x < w; ++x) {
                const u8 bit = static_cast<u8>(0x80 >> (x & 7));
                for (u32 channel = 0; channel < 3; ++channel) {
                    const u32 value = pixels[x * 4 + 1 + channel];
                    for (u32 p = 0; p < 8; ++p) {
                        if (((value >> p) & 1) != 0) {
                            u8& cell = picture_rows[(channel * 8 + p) * row_bytes + (x >> 3)];
                            cell = static_cast<u8>(cell | bit);
                        }
                    }
                }
                if (mask_row != nullptr && pixels[x * 4] >= 128) {
                    mask_row[x >> 3] = static_cast<u8>(mask_row[x >> 3] | bit);
                }
            }
            built = y;
            return true;
        };
        const auto argb_rows = [&](u32 plane, u32 y) -> const u8* {
            return build(y) ? picture_rows + plane * row_bytes : nullptr;
        };
        written = ilbm::write(pic, argb_rows, emit);
    } else {
        u8 row[ilbm::row_bytes(ilbm::kMaxSide)];
        const u32 row_bytes = ilbm::row_bytes(w);
        const auto rows = [&](u32 plane, u32 y) -> const u8* {
            const u8* line =
                src.kind == SourceKind::Planar
                    ? b.bytes_at(src.planar.planes[plane] +
                                     (y0 + y) * src.planar.bytes_per_row,
                                 src.planar.bytes_per_row)
                    : b.bytes_at(src.pixels + (y0 + y) * src.width, src.width);
            if (line == nullptr) {
                return nullptr;
            }
            for (u32 i = 0; i < row_bytes; ++i) {
                row[i] = 0;
            }
            for (u32 x = 0; x < w; ++x) {
                const u32 at = x0 + x;
                const u32 bit = src.kind == SourceKind::Planar
                                    ? (line[at >> 3] >> (7 - (at & 7))) & 1
                                    : (line[at] >> plane) & 1;
                if (bit != 0) {
                    row[x >> 3] |= static_cast<u8>(0x80 >> (x & 7));
                }
            }
            return row;
        };
        written = ilbm::write(pic, rows, emit);
    }
    if (!written) {
        if (why == nullptr) {
            why = "writing failed";
        }
        return 0;
    }
    if (!flush()) {
        if (why == nullptr) {
            why = "writing failed";
        }
        return 0;
    }
    out.width = w;
    out.height = hgt;
    out.depth = h.depth;
    return 1;
}

// DTM_WRITE: the source bitmap, or the part of it selected, as an ILBM
// through the file handle, under the DTSpecialInfo's lock, so that no
// layout frees the source meanwhile. A chunky true colour source goes
// out as twenty-four planes, with a mask plane when it is translucent.
// 1 when it was all written; 0 when the source went while other tasks
// ran, or pixels written meanwhile made the file other than its sizes
// say.
u32 PictureDataType::Ops::write(u32 msg) {
    const u32 si = special_info();
    if (si != 0) {
        exec(exec_lvo::ObtainSemaphoreShared, si + si_Lock);
    }
    if (stopped()) {
        return 0;
    }
    const char* why = nullptr;
    Ilbm il;
    Written written;
    const u32 file = b.r32(msg + 8);
    u32 result = 0;
    if (file == 0) {
        why = "no file";
    } else if (prepare(il, why)) {
        if (p.dos_ == 0) {
            p.dos_ = p.exec_->open_library("dos.library", 0);
        }
        if (p.dos_ == 0) {
            why = "no dos.library";
        } else {
            FileSink sink{this, file};
            result = write_ilbm(il, Sink{emit_file, &sink}, written, why);
        }
    }
    if (si != 0) {
        exec(exec_lvo::ReleaseSemaphore, si + si_Lock);
    }
    if (why != nullptr) {
        LogLine().text("picture.datatype: could not write, ").text(why).send();
    } else if (result != 0) {
        LogLine().text("picture.datatype: wrote ").dec(written.width).text("x")
            .dec(written.height).text("x").dec(written.depth).send();
    }
    return result;
}

// DTM_COPY: the same ILBM as DTM_WRITE, to clipboard.device unit 0.
u32 PictureDataType::Ops::copy(u32) {
    const u32 si = special_info();
    if (si != 0) {
        exec(exec_lvo::ObtainSemaphoreShared, si + si_Lock);
    }
    if (stopped()) {
        return 0;
    }
    const char* why = nullptr;
    Ilbm il;
    Written written;
    Clipboard clipboard(*this);
    u32 result = 0;
    // OpenDevice lets other tasks run: the source is read once the
    // clipboard is open.
    if (clipboard.open(why) && prepare(il, why)) {
        ClipSink sink{&clipboard, why};
        const u32 wrote = write_ilbm(il, Sink{emit_clip, &sink}, written, why);
        const bool finished = clipboard.finish(why);
        result = wrote != 0 && finished ? 1 : 0;
    }
    if (si != 0) {
        exec(exec_lvo::ReleaseSemaphore, si + si_Lock);
    }
    if (why != nullptr) {
        LogLine().text("picture.datatype: could not write, ").text(why).send();
    } else if (result != 0) {
        LogLine().text("picture.datatype: copied ").dec(written.width).text("x")
            .dec(written.height).text("x").dec(written.depth).send();
    }
    return result;
}

}
