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
"""Compares archive_check with lsar and unar on LHA and LZX archives."""

import argparse
import fnmatch
import json
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
from collections import Counter
from datetime import datetime, timedelta

COMMAND_TIMEOUT = 300
NON_ASCII = re.compile(r"[^\x20-\x7e]+")
ZONE_OFFSET = re.compile(r"([+-])(\d\d)(\d\d)")
UNLZX_LINE = re.compile(
    r"\s(\d{2}):(\d{2}):(\d{2})\s+(\d{1,2})-([a-z]{3})-(\d{4})"
    r"\s+(\S+)\s+\"(.*)\"\s*$")
LZX_MONTHS = {
    name: index + 1 for index, name in enumerate(
        ("jan", "feb", "mar", "apr", "may", "jun",
         "jul", "aug", "sep", "oct", "nov", "dec"))
}


def run_command(arguments):
    try:
        done = subprocess.run(arguments, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, timeout=COMMAND_TIMEOUT)
        return done.returncode, done.stdout, done.stderr, None
    except subprocess.TimeoutExpired:
        return None, b"", b"", "timeout"
    except (OSError, ValueError) as error:
        return None, b"", b"", str(error)


def parse_json(data):
    # lsar copies some archive bytes into its JSON unchanged: invalid UTF-8 and control characters.
    try:
        return json.loads(data.decode("utf-8", errors="replace"), strict=False)
    except ValueError:
        return None


def tool_error_text(data):
    parsed = parse_json(data)
    if isinstance(parsed, dict) and isinstance(parsed.get("error"), str):
        return parsed["error"]
    return "failed"


def normalize_name(name):
    # lsar guesses a character set for bytes above 0x7f and may pass control bytes through,
    # so only printable ASCII is compared and a run of anything else counts as one '?'.
    text = str(name).replace("\\", "/").strip("/")
    return NON_ASCII.sub("?", text)


def summarize(pairs):
    shown = ", ".join(f"{name} ({size})" for name, size in pairs[:5])
    if len(pairs) > 5:
        shown += f", ... ({len(pairs)} total)"
    return shown


def summarize_names(names):
    shown = ", ".join(names[:5])
    if len(names) > 5:
        shown += f", ... ({len(names)} total)"
    return shown


LZX_NON_ASCII = re.compile(r"[^\x20-\x7e].*", re.S)


def lsar_test_fails(archive):
    """True when lsar -t reports a failed entry; its stderr warnings about dates do not count."""
    rc, out, _, failure = run_command(["lsar", "-t", archive])
    if failure is not None or rc != 0:
        return True
    found = re.search(rb"(\d+) failed", out)
    return found is not None and int(found.group(1)) != 0


def lzx_name(name):
    return str(name).strip("/")


def unlzx_name(name):
    return name[:-1] if name.endswith("/") else name


def find_unlzx():
    found = shutil.which("unlzx")
    if found:
        return found
    candidate = os.path.expanduser("~/bin/unlzx")
    if os.path.isfile(candidate) and os.access(candidate, os.X_OK):
        return candidate
    return None


def lsar_date_matches(our_text, their_text):
    if not isinstance(our_text, str) or not isinstance(their_text, str):
        return None
    parts = their_text.split()
    if len(parts) != 3:
        return None
    zone = ZONE_OFFSET.fullmatch(parts[2])
    if zone is None:
        if parts[2].upper() != "Z":
            return None
        offset = timedelta(0)
    else:
        seconds = int(zone.group(2)) * 3600 + int(zone.group(3)) * 60
        offset = timedelta(seconds=seconds if zone.group(1) == "+" else -seconds)
    try:
        local = datetime.strptime(f"{parts[0]} {parts[1]}", "%Y-%m-%d %H:%M:%S")
        ours = datetime.strptime(our_text, "%Y-%m-%d %H:%M:%S")
    except ValueError:
        return None
    return ours == local or ours == local - offset


def compare_list(entries, contents, stats, notes):
    ours = set()
    our_dates = {}
    our_dirs = set()
    for entry in entries:
        if isinstance(entry, dict) and entry.get("directory"):
            our_dirs.add(normalize_name(entry.get("path", "")))
        if not isinstance(entry, dict) or entry.get("directory"):
            continue
        name = normalize_name(entry.get("path", ""))
        ours.add((name, int(entry.get("size") or 0)))
        our_dates.setdefault(name, entry.get("date"))
    theirs = set()
    their_dates = {}
    for item in contents:
        if not isinstance(item, dict) or item.get("XADIsDirectory"):
            continue
        name = normalize_name(item.get("XADFileName", ""))
        theirs.add((name, int(item.get("XADFileSize") or 0)))
        their_dates.setdefault(name, item.get("XADLastModificationDate"))
    # Amiga LhA stores an empty directory as a size-0 file entry; lsar lists it as a file.
    theirs = {t for t in theirs if not (t[1] == 0 and t[0] in our_dirs)}
    if any("\x00" <= c < " " for item in contents for c in str(item.get("XADFileName", ""))):
        # lsar's JSON mangles some names that hold bytes above 0x7f; only the sizes can be compared.
        ours = {("", size) for _, size in ours}
        theirs = {("", size) for _, size in theirs}
    missing = sorted(theirs - ours)
    extra = sorted(ours - theirs)
    if missing or extra:
        stats["mismatches"] += 1
        reason = "list mismatch:"
        if missing:
            reason += f" missing [{summarize(missing)}]"
        if extra:
            reason += f" extra [{summarize(extra)}]"
        notes.append("MISMATCH: " + reason)
    bad_dates = 0
    sample = ""
    for name in sorted(our_dates.keys() & their_dates.keys()):
        if lsar_date_matches(our_dates[name], their_dates[name]) is False:
            bad_dates += 1
            if not sample:
                sample = f"{name}: ours {our_dates[name]}, lsar {their_dates[name]}"
    if bad_dates:
        stats["date_mismatch"] += bad_dates
        notes.append(f"date_mismatch: {bad_dates} ({sample})")


def compare_list_lzx(entries, contents, damaged_ours, lsar_warned, lsar_fewer,
                     stats, notes):
    our_files = set()
    our_by_name = {}
    our_dirs = set()
    for entry in entries:
        if not isinstance(entry, dict):
            continue
        name = lzx_name(entry.get("path", ""))
        if entry.get("directory"):
            our_dirs.add(name)
            continue
        size = int(entry.get("size") or 0)
        our_files.add((name, size))
        our_by_name.setdefault(name, entry)
    their_files = set()
    their_by_name = {}
    their_dirs = set()
    for item in contents:
        if not isinstance(item, dict):
            continue
        name = lzx_name(item.get("XADFileName", ""))
        size = int(item.get("XADFileSize") or 0)
        # lsar lists some empty directories as empty files.
        if item.get("XADIsDirectory") or (size == 0 and name in our_dirs):
            their_dirs.add(name)
            continue
        their_files.add((name, size))
        their_by_name.setdefault(name, item)

    if any(LZX_NON_ASCII.search(n) for n in {n for n, _ in our_files | their_files} | our_dirs | their_dirs):
        # lsar guesses a character set for bytes above 0x7f; compare the ASCII start of such names only.
        our_files = {(LZX_NON_ASCII.sub("?", n), z) for n, z in our_files}
        their_files = {(LZX_NON_ASCII.sub("?", n), z) for n, z in their_files}
        our_dirs = {LZX_NON_ASCII.sub("?", n) for n in our_dirs}
        their_dirs = {LZX_NON_ASCII.sub("?", n) for n in their_dirs}
        our_by_name = {LZX_NON_ASCII.sub("?", n): e for n, e in our_by_name.items()}
        their_by_name = {LZX_NON_ASCII.sub("?", n): e for n, e in their_by_name.items()}
    common_only = lsar_fewer
    if damaged_ours:
        if lsar_warned or lsar_fewer:
            common_only = True
        else:
            stats["mismatches"] += 1
            notes.append(
                "MISMATCH: archive_check reports damage but lsar lists the same entries cleanly")
    if common_only:
        common = {name for name, _ in our_files} & {name for name, _ in their_files}
        our_files = {pair for pair in our_files if pair[0] in common}
        their_files = {pair for pair in their_files if pair[0] in common}
        our_dirs &= their_dirs
        their_dirs = our_dirs
    missing = sorted(their_files - our_files)
    extra = sorted(our_files - their_files)
    missing_dirs = sorted(their_dirs - our_dirs)
    extra_dirs = sorted(our_dirs - their_dirs)
    if missing or extra or missing_dirs or extra_dirs:
        stats["mismatches"] += 1
        reason = "list mismatch:"
        if missing:
            reason += f" missing [{summarize(missing)}]"
        if extra:
            reason += f" extra [{summarize(extra)}]"
        if missing_dirs:
            reason += f" missing dirs [{summarize_names(missing_dirs)}]"
        if extra_dirs:
            reason += f" extra dirs [{summarize_names(extra_dirs)}]"
        notes.append("MISMATCH: " + reason)
    bad_protection = 0
    bad_crc = 0
    protection_sample = ""
    crc_sample = ""
    for name in sorted(our_by_name.keys() & their_by_name.keys()):
        ours = our_by_name[name]
        theirs = their_by_name[name]
        if ours.get("protection") != theirs.get("XADAmigaProtectionBits"):
            bad_protection += 1
            if not protection_sample:
                protection_sample = (
                    f"{name}: ours {ours.get('protection')}, "
                    f"lsar {theirs.get('XADAmigaProtectionBits')}")
        if int(ours.get("size") or 0) != 0:
            value = theirs.get("LZXCRC32")
            their_crc = int(value) & 0xFFFFFFFF if isinstance(value, int) else None
            our_crc = int(ours.get("crc") or 0) & 0xFFFFFFFF
            if their_crc != our_crc:
                bad_crc += 1
                if not crc_sample:
                    crc_sample = f"{name}: ours {ours.get('crc')}, lsar {value}"
    if bad_protection:
        stats["mismatches"] += 1
        notes.append(f"MISMATCH: protection differs: {bad_protection} ({protection_sample})")
    if bad_crc:
        stats["mismatches"] += 1
        notes.append(f"MISMATCH: crc differs: {bad_crc} ({crc_sample})")


def parse_unlzx_dates(out):
    dates = {}
    for line in out.decode("utf-8", errors="replace").splitlines():
        match = UNLZX_LINE.search(line)
        if match is None:
            continue
        month = LZX_MONTHS.get(match.group(5))
        if month is None:
            continue
        dates[unlzx_name(match.group(8))] = (
            int(match.group(6)), month, int(match.group(4)),
            int(match.group(1)), int(match.group(2)), int(match.group(3)))
    return dates


def unlzx_date_matches(our_text, theirs):
    if not isinstance(our_text, str):
        return None
    try:
        ours = datetime.strptime(our_text, "%Y-%m-%d %H:%M:%S")
    except ValueError:
        return None
    year, month, day, hour, minute, second = theirs
    if (ours.month, ours.day, ours.hour, ours.minute, ours.second) != (
            month, day, hour, minute, second):
        return False
    # unlzx adds 1970 to stored year codes, so later years are unreliable.
    if 1978 <= year <= 1999 and ours.year != year:
        return False
    return True


def compare_unlzx_dates(archive, entries, unlzx, stats, notes):
    if unlzx is None:
        return
    rc, out, err, failure = run_command([unlzx, "-v", archive])
    if failure == "timeout":
        stats["timeouts"] += 1
        notes.append("timeout: unlzx")
        return
    if failure is not None:
        stats["errors"] += 1
        notes.append("error: unlzx: " + failure)
        return
    if rc != 0:
        return
    their_dates = parse_unlzx_dates(out)
    our_dates = {}
    for entry in entries:
        if not isinstance(entry, dict):
            continue
        name = unlzx_name(str(entry.get("path", "")))
        our_dates.setdefault(name, entry.get("date"))
    bad_dates = 0
    sample = ""
    for name in sorted(our_dates.keys() & their_dates.keys()):
        if unlzx_date_matches(our_dates[name], their_dates[name]) is False:
            bad_dates += 1
            if not sample:
                sample = f"{name}: ours {our_dates[name]}, unlzx {their_dates[name]}"
    if bad_dates:
        stats["date_mismatch"] += bad_dates
        notes.append(f"date_mismatch: {bad_dates} ({sample})")


def verify_reason(data, stderr):
    parts = []
    for key in ("crc_bad", "damaged", "slice_mismatch", "no_memory"):
        values = data.get(key)
        if isinstance(values, list) and values:
            parts.append(f"{key}={len(values)}")
    if not parts and stderr:
        parts.append(stderr.decode("utf-8", "replace").strip())
    return ", ".join(parts) or "exit 1"


def path_argument(path):
    try:
        return path.encode("latin-1")
    except UnicodeEncodeError:
        return path.encode("utf-8")


def read_extracted(tmpdir, tmp_real, entry_path):
    parts = [part for part in entry_path.replace("\\", "/").split("/")
             if part not in ("", ".")]
    if not parts or ".." in parts:
        return None
    try:
        candidate = os.path.realpath(os.path.join(tmpdir, *parts))
        if os.path.commonpath([tmp_real, candidate]) != tmp_real:
            return None
        with open(candidate, "rb") as extracted:
            return extracted.read()
    except (OSError, ValueError):
        return None


def compare_bytes(archive, entries, tool, unsupported_paths, stats, notes):
    with tempfile.TemporaryDirectory() as tmpdir:
        rc, out, err, failure = run_command(
            ["unar", "-q", "-D", "-o", tmpdir, archive])
        if failure == "timeout":
            stats["timeouts"] += 1
            notes.append("timeout: unar")
            return
        if failure is not None:
            stats["errors"] += 1
            notes.append("error: unar: " + failure)
            return
        if rc is not None and rc < 0:
            stats["errors"] += 1
            notes.append(f"error: unar crashed (exit {rc})")
            return
        unar_failed = rc != 0
        tmp_real = os.path.realpath(tmpdir)
        unmatched = 0
        for entry in entries:
            if not isinstance(entry, dict) or entry.get("directory"):
                continue
            entry_path = entry.get("path")
            if not isinstance(entry_path, str):
                continue
            if entry_path in unsupported_paths:
                continue
            extracted = read_extracted(tmpdir, tmp_real, entry_path)
            if extracted is None:
                unmatched += 1
                stats["byte_unmatched"] += 1
                continue
            command = [os.fsencode(tool), b"cat", os.fsencode(archive),
                       path_argument(entry_path)]
            rc, out, err, failure = run_command(command)
            if failure == "timeout":
                stats["timeouts"] += 1
                notes.append(f"timeout: archive_check cat {entry_path}")
                return
            if failure is not None:
                stats["errors"] += 1
                notes.append("error: archive_check cat: " + failure)
                return
            if rc not in (0, 1, 2, 3):
                stats["errors"] += 1
                notes.append(f"error: archive_check cat crashed (exit {rc})")
                continue
            if rc != 0:
                text = (out + b" " + err).lower()
                if b"unsupported" in text:
                    continue
                stats["mismatches"] += 1
                notes.append(f"MISMATCH: cat {entry_path} failed (exit {rc})")
                continue
            if unar_failed and len(extracted) < len(out):
                # unar leaves a short file where its own LHA decoder gave up.
                unmatched += 1
                stats["byte_unmatched"] += 1
                continue
            stats["byte_comparisons"] += 1
            if out != extracted:
                stats["mismatches"] += 1
                notes.append(
                    f"MISMATCH: bytes differ: {entry_path} "
                    f"({len(out)} vs {len(extracted)} bytes)")
        if unmatched:
            notes.append(f"byte_unmatched: {unmatched}")


def check_archive(archive, tool, seed, do_bytes, stats, unlzx=None):
    notes = []
    list_rc, list_out, list_err, failure = run_command([tool, "list", archive])
    if failure == "timeout":
        stats["timeouts"] += 1
        notes.append("timeout: archive_check list")
        return notes
    if failure is not None:
        stats["errors"] += 1
        notes.append("error: archive_check list: " + failure)
        return notes

    list_data = None
    list_ok = False
    archive_format = "lha"
    if list_rc == 0:
        list_data = parse_json(list_out)
        if isinstance(list_data, dict) and isinstance(list_data.get("entries"), list):
            list_ok = True
            archive_format = "lzx" if list_data.get("format") == "lzx" else "lha"
            stats["parsed_" + archive_format] += 1
            if list_data.get("damaged"):
                stats["damaged"] += 1
        else:
            stats["errors"] += 1
            notes.append("error: archive_check list returned invalid JSON")
    elif list_rc not in (2, 3):
        stats["errors"] += 1
        notes.append(f"error: archive_check list crashed (exit {list_rc})")

    lsar_rc, lsar_out, lsar_err, failure = run_command(["lsar", "-j", archive])
    lsar_ok = False
    lsar_warned = False
    lsar_contents = []
    if failure == "timeout":
        stats["timeouts"] += 1
        notes.append("timeout: lsar")
        return notes
    if failure is not None:
        stats["errors"] += 1
        notes.append("error: lsar: " + failure)
    else:
        failed_text = (lsar_out + b" " + lsar_err).lower()
        lsar_failed = lsar_rc != 0 or b"archive parsing failed" in failed_text
        if not lsar_failed:
            lsar_data = parse_json(lsar_out)
            if not list_ok and isinstance(lsar_data, dict):
                if "LZX" in str(lsar_data.get("lsarFormatName", "")).upper():
                    archive_format = "lzx"
            if (isinstance(lsar_data, dict) and archive_format == "lha" and
                    lsar_data.get("lsarFormatName") != "LZH"):
                stats["not_lha"] += 1
                notes.append(f"not an LHA archive for lsar ({lsar_data.get('lsarFormatName')})")
            elif isinstance(lsar_data, dict) and isinstance(lsar_data.get("lsarContents"), list):
                lsar_ok = True
                lsar_contents = lsar_data["lsarContents"]
            else:
                stats["errors"] += 1
                notes.append("error: lsar returned invalid JSON")

    lsar_fewer = False
    if lsar_ok:
        if list_ok:
            if archive_format == "lzx":
                lsar_fewer = len(lsar_contents) < len(list_data["entries"])
                lsar_warned = bool(list_data.get("damaged")) and lsar_test_fails(archive)
                compare_list_lzx(list_data["entries"], lsar_contents,
                                 bool(list_data.get("damaged")), lsar_warned,
                                 lsar_fewer, stats, notes)
            else:
                compare_list(list_data["entries"], lsar_contents, stats, notes)
        elif list_rc in (2, 3):
            stats["mismatches"] += 1
            notes.append("MISMATCH: archive_check list failed: " + tool_error_text(list_out))

    if archive_format == "lzx" and list_ok:
        compare_unlzx_dates(archive, list_data["entries"], unlzx, stats, notes)

    verify_rc, verify_out, verify_err, failure = run_command(
        [tool, "verify", archive, str(seed)])
    verify_data = None
    unsupported_paths = set()
    if failure == "timeout":
        stats["timeouts"] += 1
        notes.append("timeout: archive_check verify")
        return notes
    if failure is not None:
        stats["errors"] += 1
        notes.append("error: archive_check verify: " + failure)
        return notes
    if verify_rc in (0, 1):
        verify_data = parse_json(verify_out)
        if isinstance(verify_data, dict):
            for entry in verify_data.get("unsupported") or []:
                if isinstance(entry, dict):
                    method = str(entry.get("method", ""))
                    stats["unsupported"][method] += 1
                    path = entry.get("path")
                    if isinstance(path, str):
                        unsupported_paths.add(path)
            if verify_rc == 1 and lsar_ok:
                if archive_format == "lzx":
                    confirmed = lsar_fewer or lsar_test_fails(archive)
                else:
                    confirmed = run_command(["lsar", "-t", archive])[0] not in (0, None)
                if confirmed:
                    stats["damaged_confirmed"] += 1
                    notes.append("damaged data, lsar -t agrees: " +
                                 verify_reason(verify_data, verify_err))
                else:
                    stats["mismatches"] += 1
                    notes.append("MISMATCH: verify failed: " +
                                 verify_reason(verify_data, verify_err))
        else:
            stats["errors"] += 1
            notes.append("error: archive_check verify returned invalid JSON")
            if verify_rc == 1 and lsar_ok:
                stats["mismatches"] += 1
                notes.append("MISMATCH: verify failed")
    elif verify_rc in (2, 3):
        if lsar_ok and list_ok:
            stats["errors"] += 1
            notes.append(f"error: archive_check verify failed (exit {verify_rc})")
    else:
        stats["errors"] += 1
        notes.append(f"error: archive_check verify crashed (exit {verify_rc})")

    if do_bytes and lsar_ok and list_ok:
        compare_bytes(archive, list_data["entries"], tool, unsupported_paths,
                      stats, notes)
    return notes


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--dir", required=True)
    parser.add_argument("--match", default="*.lha")
    parser.add_argument("--sample", type=int)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--bytes", action="store_true")
    parser.add_argument("--tool", default="build/tools/archive_check")
    args = parser.parse_args()

    archives = []
    pattern = args.match.lower()
    for root, dirs, names in os.walk(args.dir):
        dirs.sort()
        for name in names:
            if fnmatch.fnmatch(name.lower(), pattern):
                archives.append(os.path.join(root, name))
    archives.sort()
    if args.sample is not None:
        count = min(max(args.sample, 0), len(archives))
        archives = sorted(random.Random(args.seed).sample(archives, count))

    do_bytes = args.bytes or os.environ.get("ARCHIVE_BYTES") == "1"
    unlzx = find_unlzx()
    stats = {
        "archives": len(archives),
        "parsed_lha": 0,
        "parsed_lzx": 0,
        "damaged": 0,
        "damaged_confirmed": 0,
        "not_lha": 0,
        "unsupported": Counter(),
        "mismatches": 0,
        "date_mismatch": 0,
        "byte_comparisons": 0,
        "byte_unmatched": 0,
        "errors": 0,
        "timeouts": 0,
    }
    for index, archive in enumerate(archives, 1):
        notes = check_archive(archive, args.tool, args.seed, do_bytes, stats, unlzx)
        if notes:
            print(f"{archive}: {'; '.join(notes)}")
        if index % 100 == 0:
            print(f"archive_compare: {index}/{len(archives)} archives",
                  file=sys.stderr, flush=True)

    unsupported = ", ".join(
        f"{method} {count}" for method, count in sorted(stats["unsupported"].items()))
    print(f"archives: {stats['archives']}")
    print(f"parsed: lha {stats['parsed_lha']}, lzx {stats['parsed_lzx']}")
    print(f"damaged: {stats['damaged']}")
    print(f"unsupported: {unsupported or 'none'}")
    print(f"damaged_confirmed: {stats['damaged_confirmed']}")
    print(f"not_lha: {stats['not_lha']}")
    print(f"mismatches: {stats['mismatches']}")
    print(f"date_mismatch: {stats['date_mismatch']}")
    print(f"byte_comparisons: {stats['byte_comparisons']}")
    print(f"byte_unmatched: {stats['byte_unmatched']}")
    print(f"errors: {stats['errors']}")
    print(f"timeouts: {stats['timeouts']}")
    return 1 if stats["mismatches"] else 0


if __name__ == "__main__":
    sys.exit(main())
