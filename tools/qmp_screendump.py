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
"""Saves QEMU's screen as a PPM through its QMP socket.

usage: qmp_screendump.py FILE.ppm

Connects to the QMP unix socket named by $BOOT_CHECK_QMP and asks QEMU to
screendump the screen to FILE.ppm.
"""

import json
import os
import socket
import sys
import time

TIMEOUT_SECONDS = 10.0


def write_message(sock, message):
    sock.sendall(json.dumps(message, separators=(",", ":")).encode("ascii") + b"\n")


def read_message(sock, reader, deadline):
    left = deadline - time.monotonic()
    if left <= 0:
        raise socket.timeout("timed out waiting for QEMU")
    sock.settimeout(left)
    line = reader.readline()
    if not line:
        raise ValueError("QEMU closed the QMP connection")
    message = json.loads(line)
    if not isinstance(message, dict):
        raise ValueError("QMP sent a non-object line")
    return message


def wait_response(sock, reader, deadline):
    while True:
        message = read_message(sock, reader, deadline)
        if "event" in message:
            continue
        return message


def report_failure(reply):
    if "error" in reply:
        error = reply["error"]
        desc = error.get("desc") if isinstance(error, dict) else None
        print("qmp_screendump: %s" % (desc if desc is not None else error), file=sys.stderr)
    else:
        print("qmp_screendump: unexpected reply from QEMU: %r" % (reply,), file=sys.stderr)
    return 1


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    if len(args) != 1:
        print("usage: qmp_screendump.py FILE.ppm", file=sys.stderr)
        return 2
    path = os.environ.get("BOOT_CHECK_QMP")
    if not path:
        print("qmp_screendump: BOOT_CHECK_QMP is not set", file=sys.stderr)
        return 2
    deadline = time.monotonic() + TIMEOUT_SECONDS
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    reader = None
    try:
        left = deadline - time.monotonic()
        if left <= 0:
            raise socket.timeout("timed out waiting for QEMU")
        sock.settimeout(left)
        sock.connect(path)
        reader = sock.makefile("rb")
        read_message(sock, reader, deadline)
        write_message(sock, {"execute": "qmp_capabilities"})
        reply = wait_response(sock, reader, deadline)
        if "return" not in reply:
            return report_failure(reply)
        filename = os.path.abspath(args[0])
        write_message(sock, {"execute": "screendump",
                             "arguments": {"filename": filename, "format": "ppm"}})
        reply = wait_response(sock, reader, deadline)
        if "return" in reply:
            return 0
        return report_failure(reply)
    except socket.timeout as error:
        print("qmp_screendump: %s" % (error or "timed out waiting for QEMU"), file=sys.stderr)
        return 1
    except OSError as error:
        print("qmp_screendump: %s" % error, file=sys.stderr)
        return 1
    except ValueError as error:
        print("qmp_screendump: %s" % error, file=sys.stderr)
        return 1
    finally:
        if reader is not None:
            reader.close()
        sock.close()


if __name__ == "__main__":
    sys.exit(main())
