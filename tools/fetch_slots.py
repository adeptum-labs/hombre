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

"""Where the copper gets the bus beside the bitplane fetch, as a picture shows.

    fetch_slots.py disk OUT.adf             build the boot disk
    fetch_slots.py edges PICTURE.ppm        print the edges a picture shows
    fetch_slots.py check PICTURE.ppm FILE   compare them with a fixture
    fetch_slots.py capture [--kickstart ROM] [--out FILE] [--shot PPM]
                                            take the fixture from FS-UAE

The disk is tools/m68k/fetchslots.s: one band of lines for each display
mode of BANDS, each line 12 copper MOVEs to COLOR00, red and blue in
turn, after a WAIT for one of four colour clocks (PHASES). edges finds
the bands by their white first lines and gives, for every band and
phase, the 12 edges in colour clocks from the first edge of the band
without planes at the same phase, the scale taken from that band, whose
MOVEs come every 4 colour clocks. capture boots the disk in FS-UAE under
Xvfb, grabs the screen and writes those edges as the fixture; check exits
1 when a picture's edges differ from it.
"""

import argparse
import os
import signal
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "tools" / "m68k" / "fetchslots.s"
FIXTURE = ROOT / "tests" / "fixtures" / "fetch_slots.txt"
ADF_BYTES = 901120

# The bands of tools/m68k/fetchslots.s, top to bottom.
BANDS = [
    "none", "lores4", "lores5", "lores6", "hires2", "hires3", "hires4",
    "lores7", "lores8", "shres1", "shres2",
    "lores6-2x", "lores8-2x", "hires4-2x", "hires5-2x", "hires6-2x", "hires8-2x",
    "shres3-2x", "shres4-2x",
    "lores8-4x", "hires8-4x", "shres5-4x", "shres8-4x",
    "none-again",
]
PHASES = [0x58, 0x5A, 0x5C, 0x5E]
LINES_PER_PHASE = 2
LINES_PER_BAND = 1 + LINES_PER_PHASE * len(PHASES)
MOVES = 12
CLOCKS_PER_MOVE = 4


def load_ppm_colours():
    """Returns ppm_colours.py beside this file, which -I keeps off the path."""
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        "ppm_colours", Path(__file__).with_name("ppm_colours.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# --- the disk -----------------------------------------------------------------

def checksum(block):
    total = 0
    for (word,) in struct.iter_unpack(">I", block):
        total += word
        total = (total & 0xFFFFFFFF) + (total >> 32)
    return ~total & 0xFFFFFFFF


def build_disk(out):
    with tempfile.TemporaryDirectory() as scratch:
        obj = Path(scratch) / "fetchslots.o"
        elf = Path(scratch) / "fetchslots.elf"
        raw = Path(scratch) / "fetchslots.bin"
        subprocess.run(["m68k-linux-gnu-as", "-m68000", "-o", str(obj), str(SOURCE)],
                       check=True)
        subprocess.run(["m68k-linux-gnu-ld", "-Ttext=0", "-e", "0", "-o", str(elf), str(obj)],
                       check=True)
        subprocess.run(["m68k-linux-gnu-objcopy", "-O", "binary", "-j", ".text",
                        str(elf), str(raw)], check=True)
        code = raw.read_bytes()
    if len(code) > 1024:
        raise SystemExit(f"fetch_slots: the boot block is {len(code)} bytes, over 1024")
    block = bytearray(code.ljust(1024, b"\0"))
    block[4:8] = struct.pack(">I", checksum(block))
    Path(out).write_bytes(bytes(block).ljust(ADF_BYTES, b"\0"))


# --- reading a picture ----------------------------------------------------------

WHITE, RED, BLUE = "W", "R", "B"


def kind(pixel):
    r, g, b = pixel
    if r >= 200 and g >= 200 and b >= 200:
        return WHITE
    if r >= 200 and g <= 60 and b <= 60:
        return RED
    if b >= 200 and r <= 60 and g <= 60:
        return BLUE
    return None


def row_kinds(width, pixels, y):
    at = y * width * 3
    return [kind(pixels[at + x * 3:at + x * 3 + 3]) for x in range(width)]


def row_edges(kinds):
    """The places, in pixels, where a row turns from one of white, red and
    blue to another; a run of other pixels between them counts by its
    middle, as a filtered picture blends them."""
    edges = []
    last = None
    last_x = 0
    for x, k in enumerate(kinds):
        if k is None:
            continue
        if last is not None and k != last:
            edges.append((last_x + 1 + x) / 2)
        last, last_x = k, x
    return edges


def separators(width, height, pixels):
    """The last rows of the runs of white rows, top to bottom."""
    ends = []
    previous = False
    for y in range(height):
        kinds = row_kinds(width, pixels, y)
        known = [k for k in kinds if k is not None]
        white = len(known) > width // 2 and all(k == WHITE for k in known)
        if previous and not white:
            ends.append(y - 1)
        previous = white
    return ends


def measure(path):
    """{(band, phase): [edges in pixels]} of a picture, or raises ValueError."""
    width, pixels = load_ppm_colours().pixels_of(path)
    height = len(pixels) // (width * 3)
    ends = separators(width, height, pixels)
    if len(ends) != len(BANDS):
        raise ValueError(f"{path}: {len(ends)} white lines, not {len(BANDS)}")
    rows_per_line = (ends[-1] - ends[0]) / ((len(BANDS) - 1) * LINES_PER_BAND)
    found = {}
    for band, end in zip(BANDS, ends):
        for p, phase in enumerate(PHASES):
            seen = None
            for n in range(LINES_PER_PHASE):
                y = end + round((LINES_PER_PHASE * p + n + 0.5) * rows_per_line)
                edges = row_edges(row_kinds(width, pixels, y))
                if len(edges) != MOVES:
                    raise ValueError(f"{path}: {band} at 0x{phase:02X}, row {y}: "
                                     f"{len(edges)} edges, not {MOVES}")
                if seen is not None and max(abs(a - b) for a, b in zip(seen, edges)) > 1:
                    raise ValueError(f"{path}: {band} at 0x{phase:02X}: the lines of the "
                                     f"group differ at row {y}")
                seen = edges
            found[(band, phase)] = seen
    return found


def clocks(found):
    """{(band, phase): [edges in colour clocks]} from the first edge of the
    band without planes at the same phase."""
    out = {}
    for phase in PHASES:
        reference = found[("none", phase)]
        scale = (reference[-1] - reference[0]) / ((MOVES - 1) * CLOCKS_PER_MOVE)
        for band in BANDS:
            out[(band, phase)] = [round((x - reference[0]) / scale)
                                  for x in found[(band, phase)]]
    return out


def lines_of(table):
    return [f"{band} 0x{phase:02X} " + " ".join(str(v) for v in table[(band, phase)])
            for band in BANDS for phase in PHASES]


def read_fixture(path):
    table = {}
    for line in Path(path).read_text().splitlines():
        if not line or line.startswith("#"):
            continue
        band, phase, *values = line.split()
        table[(band, int(phase, 16))] = [int(v) for v in values]
    return table


# --- FS-UAE --------------------------------------------------------------------

def grab_fsuae(adf, kickstart, shot, settle):
    """Boots the disk in FS-UAE under Xvfb and grabs its screen to shot."""
    with tempfile.TemporaryDirectory() as scratch:
        base = Path(scratch) / "base"
        base.mkdir()
        config = Path(scratch) / "fetchslots.fs-uae"
        settings = ["[fs-uae]", "amiga_model = A1200", "accuracy = 1",
                    f"base_dir = {base}", f"floppy_drive_0 = {adf}",
                    "window_width = 1280", "window_height = 1024", "fullscreen = 0",
                    "zoom = full", "fsaa = 0", "scanlines = 0", "texture_filter = nearest"]
        if kickstart:
            settings.append(f"kickstart_file = {kickstart}")
        config.write_text("\n".join(settings) + "\n")
        read_fd, write_fd = os.pipe()
        # Sessions of their own, so that ending them ends Xvfb and FS-UAE and
        # nothing else.
        xvfb = subprocess.Popen(["Xvfb", "-displayfd", str(write_fd), "-screen", "0",
                                 "1280x1024x24"], pass_fds=(write_fd,),
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                start_new_session=True)
        os.close(write_fd)
        emulator = None
        try:
            with os.fdopen(read_fd) as numbers:
                display = ":" + numbers.readline().strip()
            env = dict(os.environ, DISPLAY=display)
            with open(Path(scratch) / "fsuae.log", "wb") as log:
                emulator = subprocess.Popen(["fs-uae", str(config)], stdout=log,
                                            stderr=subprocess.STDOUT, env=env,
                                            start_new_session=True)
            time.sleep(settle)
            if emulator.poll() is not None:
                raise SystemExit("fetch_slots: FS-UAE ended before the picture: "
                                 + (Path(scratch) / "fsuae.log").read_text()[-2000:])
            subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "x11grab",
                            "-video_size", "1280x1024", "-i", display, "-frames:v", "1",
                            str(shot)], check=True)
        finally:
            for process in (emulator, xvfb):
                if process is None or process.poll() is not None:
                    continue
                os.killpg(process.pid, signal.SIGTERM)
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGKILL)
                    process.wait()


def capture(args):
    with tempfile.TemporaryDirectory() as scratch:
        adf = Path(scratch) / "fetchslots.adf"
        build_disk(adf)
        shot = Path(args.shot) if args.shot else Path(scratch) / "fsuae.ppm"
        grab_fsuae(adf, args.kickstart, shot, args.settle)
        table = clocks(measure(shot))
    version = subprocess.run(["fs-uae", "--version"], capture_output=True,
                             text=True).stdout.strip()
    header = ["# Copper MOVE edges beside the bitplane fetch, as an A1200 in FS-UAE",
              f"# {version} shows tools/m68k/fetchslots.s: band, WAIT colour clock,",
              "# then the 12 edges in colour clocks from the first edge of the band",
              "# without planes at that colour clock (tools/fetch_slots.py)."]
    Path(args.out).write_text("\n".join(header + lines_of(table)) + "\n")
    print(f"fetch_slots: wrote {args.out}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    disk = sub.add_parser("disk")
    disk.add_argument("out")
    edges = sub.add_parser("edges")
    edges.add_argument("picture")
    check = sub.add_parser("check")
    check.add_argument("picture")
    check.add_argument("fixture", nargs="?", default=str(FIXTURE))
    cap = sub.add_parser("capture")
    cap.add_argument("--kickstart", help="a Kickstart ROM instead of the built-in one")
    cap.add_argument("--out", default=str(FIXTURE))
    cap.add_argument("--shot", help="keep the grabbed picture here")
    cap.add_argument("--settle", type=float, default=15, help="seconds before the grab")
    args = parser.parse_args()
    try:
        if args.command == "disk":
            build_disk(args.out)
        elif args.command == "edges":
            print("\n".join(lines_of(clocks(measure(args.picture)))))
        elif args.command == "check":
            got = clocks(measure(args.picture))
            wanted = read_fixture(args.fixture)
            wrong = [(key, got[key], wanted.get(key)) for key in got
                     if got[key] != wanted.get(key)]
            for (band, phase), have, want in wrong:
                print(f"fetch_slots: {band} at 0x{phase:02X}: {have}, FS-UAE {want}",
                      file=sys.stderr)
            if wrong:
                return 1
            print(f"fetch_slots: {args.picture}: {len(got)} groups as in {args.fixture}")
        else:
            capture(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"fetch_slots: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
