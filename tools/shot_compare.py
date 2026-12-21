#!/usr/bin/env python3
# The Hombre Operating System.
# Copyright © 2026 Adam Waldenberg and Adeptum AB.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
# Website: https://www.adeptum.se
# Contact: info@adeptum.se
"""Compares a PNG screenshot with a QEMU PPM screendump.

usage: shot_compare.py SHOT.png DUMP.ppm [--max-differ FRACTION] [--has RRGGBB]...

Decodes an 8-bit RGB non-interlaced PNG and a binary P6 PPM, checks that
their sizes match, counts differing pixels and checks that every --has
colour occurs in the PNG.
"""

import argparse
import struct
import sys
import zlib
from pathlib import Path

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
WHITESPACE = b" \t\r\n\v\f"
HEX_DIGITS = "0123456789abcdefABCDEF"


def decode_png(data):
    """Returns the width, height and RGB bytes of an 8-bit RGB PNG."""
    if data[:8] != PNG_SIGNATURE:
        raise ValueError("not a PNG file")
    header = None
    idat = bytearray()
    pos = 8
    while pos < len(data):
        if pos + 8 > len(data):
            raise ValueError("truncated PNG chunk header")
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        kind = data[pos + 4:pos + 8]
        end = pos + 12 + length
        if end > len(data):
            raise ValueError("truncated PNG %s chunk" % kind.decode("latin-1"))
        body = data[pos + 8:pos + 8 + length]
        stored_crc = struct.unpack(">I", data[pos + 8 + length:end])[0]
        crc = zlib.crc32(body, zlib.crc32(kind)) & 0xffffffff
        if crc != stored_crc:
            raise ValueError("CRC mismatch in PNG %s chunk" % kind.decode("latin-1"))
        pos = end
        if header is None:
            if kind != b"IHDR":
                raise ValueError("PNG does not start with IHDR")
            if length != 13:
                raise ValueError("bad PNG IHDR length")
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IHDR":
            raise ValueError("PNG has more than one IHDR")
        elif kind == b"IDAT":
            idat.extend(body)
        elif kind == b"IEND":
            break
    if header is None:
        raise ValueError("PNG has no IHDR")
    if not idat:
        raise ValueError("PNG has no IDAT")
    width, height, depth, colour, compression, filtering, interlace = header
    if width == 0 or height == 0:
        raise ValueError("PNG has an empty image")
    if depth != 8 or colour != 2 or compression != 0 or filtering != 0 or interlace != 0:
        raise ValueError("PNG is not 8-bit colour type 2 non-interlaced")
    try:
        raw = zlib.decompress(bytes(idat))
    except zlib.error as error:
        raise ValueError("bad PNG image data: %s" % error) from error
    return width, height, unfilter(raw, width, height)


def unfilter(raw, width, height):
    """Reconstructs the RGB bytes of the PNG image from its filtered scanlines."""
    stride = width * 3
    expected = height * (stride + 1)
    if len(raw) != expected:
        raise ValueError("PNG image data has %d bytes, expected %d" % (len(raw), expected))
    out = bytearray()
    prev = bytes(stride)
    pos = 0
    for _ in range(height):
        kind = raw[pos]
        pos += 1
        line = raw[pos:pos + stride]
        pos += stride
        if kind == 0:
            out.extend(line)
            prev = line
            continue
        row = bytearray(line)
        if kind == 1:
            for i in range(3, stride):
                row[i] = (row[i] + row[i - 3]) & 0xff
        elif kind == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xff
        elif kind == 3:
            for i in range(stride):
                left = row[i - 3] if i >= 3 else 0
                row[i] = (row[i] + ((left + prev[i]) >> 1)) & 0xff
        elif kind == 4:
            for i in range(stride):
                if i >= 3:
                    left = row[i - 3]
                    upleft = prev[i - 3]
                else:
                    left = upleft = 0
                up = prev[i]
                p = left + up - upleft
                pa = abs(p - left)
                pb = abs(p - up)
                pc = abs(p - upleft)
                if pa <= pb and pa <= pc:
                    pred = left
                elif pb <= pc:
                    pred = up
                else:
                    pred = upleft
                row[i] = (row[i] + pred) & 0xff
        else:
            raise ValueError("unknown PNG filter type %d" % kind)
        out.extend(row)
        prev = row
    return bytes(out)


def decode_ppm(data):
    """Returns the width, height and RGB bytes of a binary P6 PPM with maxval 255."""
    fields = []
    at = 0
    while len(fields) < 4:
        while at < len(data) and (data[at] in WHITESPACE or data[at:at + 1] == b"#"):
            if data[at:at + 1] == b"#":
                while at < len(data) and data[at] not in b"\r\n":
                    at += 1
            else:
                at += 1
        start = at
        while at < len(data) and data[at] not in WHITESPACE and data[at:at + 1] != b"#":
            at += 1
        if start == at:
            raise ValueError("incomplete PPM header")
        fields.append(data[start:at])
    if at >= len(data) or data[at] not in WHITESPACE:
        raise ValueError("PPM header is not followed by its raster")
    raster = at + 2 if data[at:at + 2] == b"\r\n" else at + 1
    if fields[0] != b"P6":
        raise ValueError("not a binary PPM (P6)")
    try:
        width, height, maxval = (int(field) for field in fields[1:])
    except ValueError as error:
        raise ValueError("bad number in PPM header") from error
    if width <= 0 or height <= 0:
        raise ValueError("PPM has an empty image")
    if maxval != 255:
        raise ValueError("PPM maxval is not 255")
    size = width * height * 3
    if len(data) - raster < size:
        raise ValueError("PPM raster is truncated")
    return width, height, bytes(data[raster:raster + size])


def differing(a, b):
    """Number of pixels at which two equal-length RGB buffers differ."""
    if len(a) != len(b):
        raise ValueError("images differ in length")
    if a == b:
        return 0
    count = 0
    for at in range(0, len(a), 3):
        if a[at:at + 3] != b[at:at + 3]:
            count += 1
    return count


def _differing_rows(a, b, width):
    stride = width * 3
    count = 0
    for at in range(0, len(a), stride):
        row_a = a[at:at + stride]
        row_b = b[at:at + stride]
        if row_a != row_b:
            count += differing(row_a, row_b)
    return count


def colours_of(rgb):
    """The set of 3-byte pixel colours in an RGB buffer."""
    view = memoryview(rgb)
    return set(map(bytes, zip(view[0::3], view[1::3], view[2::3])))


def parse_colour(text):
    if len(text) != 6 or any(c not in HEX_DIGITS for c in text):
        raise ValueError("%r is not a RRGGBB colour" % text)
    return text.upper(), bytes.fromhex(text)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("shot", metavar="SHOT.png")
    parser.add_argument("dump", metavar="DUMP.ppm")
    parser.add_argument("--max-differ", type=float, default=0.0, metavar="FRACTION",
                        help="largest fraction of differing pixels allowed")
    parser.add_argument("--has", action="append", default=[], metavar="RRGGBB",
                        help="a colour that must occur in the PNG")
    args = parser.parse_args(argv)
    try:
        wanted = [parse_colour(text) for text in args.has]
    except ValueError as error:
        print("shot_compare: %s" % error, file=sys.stderr)
        return 1
    try:
        shot = Path(args.shot).read_bytes()
        dump = Path(args.dump).read_bytes()
    except OSError as error:
        print("shot_compare: %s" % error, file=sys.stderr)
        return 1
    try:
        png_w, png_h, png_rgb = decode_png(shot)
        ppm_w, ppm_h, ppm_rgb = decode_ppm(dump)
    except ValueError as error:
        print("shot_compare: %s" % error, file=sys.stderr)
        return 1
    if (png_w, png_h) != (ppm_w, ppm_h):
        print("size differs: PNG %dx%d, dump %dx%d" % (png_w, png_h, ppm_w, ppm_h))
        return 1
    total = png_w * png_h
    count = _differing_rows(png_rgb, ppm_rgb, png_w)
    fraction = count / total
    present = colours_of(png_rgb) if wanted else set()
    missing = []
    has_text = []
    for colour, raw in wanted:
        found = raw in present
        has_text.append("%s %s" % (colour, "found" if found else "missing"))
        if not found:
            missing.append(colour)
    summary = "compare: %dx%d, differing %d of %d pixels (%.2f%%)" % (
        png_w, png_h, count, total, fraction * 100)
    if has_text:
        summary += ", has: " + ", ".join(has_text)
    print(summary)
    for colour in missing:
        print("shot_compare: %s not found" % colour, file=sys.stderr)
    return 0 if fraction <= args.max_differ and not missing else 1


if __name__ == "__main__":
    sys.exit(main())
