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
"""Runs a command whose memory the host leaves where it is.

  keep_memory.py <command> [<argument>]...

A host with several memory nodes moves the pages of a program towards the
processors that use them, and takes them away from the program for that while.
A QEMU machine with many processors then stands still for up to seconds. A
program that says where its memory goes is left alone. This one says what
holds without it too: on the node of the processor that asks for it.
"""
import ctypes
import os
import platform
import sys

SET_MEMPOLICY_X86_64 = 238
MPOL_LOCAL = 4


def main(command):
    if not command:
        print(__doc__, file=sys.stderr)
        return 2
    # A host without memory nodes refuses, and moves nothing either.
    if platform.machine() == "x86_64":
        ctypes.CDLL(None).syscall(SET_MEMPOLICY_X86_64, MPOL_LOCAL, None, 0)
    os.execvp(command[0], command)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
