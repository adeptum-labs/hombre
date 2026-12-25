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
"""The PC side of Hombre's dev link.

The PC connects to Hombre on TCP port 6510 and runs Noise XX
(Noise_XX_25519_ChaChaPoly_BLAKE2b) as the initiator. Every frame is a
2-byte big-endian length and one Noise message; after the handshake each
message holds one plaintext: a type byte, then the body.

The key, type, mouse, joy and script commands send input over INPUT; they
need a kernel whose WELCOME reports version 2 or newer, and shot needs
version 3 or newer.

Commands: pair pairs with a Hombre; ping checks that it answers; put sends a
file; run runs a program; insert puts a floppy image in a drive or mounts an
archive; eject takes the disk out or unmounts an archive; install writes a
kernel to the boot stick; save keeps the running kernel there; boot starts a
kernel without writing it; reboot restarts Hombre; log shows its log; shot
saves the display as a PNG; key, type, mouse, joy and script send input.
"""
import argparse
import hashlib
import hmac
import os
import re
import shlex
import signal
import socket
import struct
import sys
import time
import zlib
from pathlib import Path

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

PORT = 6510
VERSION = 3
# The WELCOME version that knows SHOT.
SHOT_VERSION = 3
PROLOGUE = b"HOMBRE-DEVLINK/1"
MAX_PLAIN = 16384
MAX_FRAME = MAX_PLAIN + 16
MAX_DATA = MAX_PLAIN - 1
MAX_TRANSFER = 12 << 20
# A floppy image INSERT takes: as large as a file the monitor inserts.
MAX_DISK = 4 << 20
DRIVES = 4
MAX_NAME = 31
MAX_ARCHIVE_NAME = 255
MAX_ARCHIVE_DEVICE = 8
MAX_COMMIT = 70
MAX_PATH = 255
MAX_ARGS = 511

PAIR_COMMIT = 0x01
PAIR_REVEAL = 0x02
PING = 0x10
SEND_BEGIN = 0x20
SEND_DATA = 0x21
RUN = 0x30
BREAK = 0x31
LOG = 0x40
BOOT = 0x50
SAVE = 0x51
REBOOT = 0x52
INSERT = 0x60
EJECT = 0x61
MOUNT_ARCHIVE = 0x62
UNMOUNT_ARCHIVE = 0x63
INPUT = 0x70
SHOT = 0x71
WELCOME = 0x80
PAIR_NONCE = 0x81
PAIR_RESULT = 0x82
REFUSED = 0x83
PONG = 0x84
DONE = 0x85
FAILED = 0x86
MOUNTED = 0x87
SHOT_BEGIN = 0x88
OUTPUT = 0x90
EXIT = 0x91
LOG_TEXT = 0x92
LOST = 0x93
SHOT_DATA = 0x94

# INPUT: 1..MAX_INPUT_EVENTS events of after_ms, kind, code, x and y.
INPUT_VERSION = 2
MAX_INPUT_EVENTS = MAX_DATA // 8
MAX_AFTER_MS = 0xFFFF
IN_WAIT = 0
IN_KEY_DOWN = 1
IN_KEY_UP = 2
IN_BUTTON_DOWN = 3
IN_BUTTON_UP = 4
IN_MOVE = 5
IN_MOVE_TO = 6
IN_WHEEL = 7
IN_STICK_DOWN = 8
IN_STICK_UP = 9
IN_UNPLUG = 10
IN_RELEASE = 11
KEY_HOLD_MS = 50
KEY_GAP_MS = 30
TYPE_HOLD_MS = 30
TYPE_GAP_MS = 30
MOUSE_HOLD_MS = 60
MOUSE_GAP_MS = 30
MOUSE_DOUBLE_MS = 80
JOY_HOLD_MS = 100
JOY_GAP_MS = 60
MAX_INPUT_VALUE = 32767
WAIT_NUMBER = re.compile(r"[0-9]+(?:\.[0-9]+)?")
# Commands whose tokens may start with - and are read by the command itself.
TOKEN_COMMANDS = {"key", "type", "mouse", "joy"}

EXIT_OK = 0
EXIT_FAILED = 1
EXIT_CONNECT = 2
EXIT_PROTOCOL = 3
EXIT_NOT_IMAGE = 4
EXIT_BUSY = 5

PROTOCOL = b"Noise_XX_25519_ChaChaPoly_BLAKE2b"
HASHLEN = 64
COMMIT_DOMAIN = b"HOMBRE-PAIR-COMMIT"
CODE_DOMAIN = b"HOMBRE-PAIR-CODE"
# How long Hombre waits for the owner to answer a pairing code.
PAIR_ANSWER_SECONDS = 120
# How long writing a sent file to the boot stick may take.
FILE_WRITE_SECONDS = 60
# How long a disk change may take: Hombre waits up to 10 s for dos to allow
# it before it answers "drive busy".
DISK_SECONDS = 30
# How long Hombre may take to read its display and send it: video memory is
# slow to read, and a stopped machine's link is slow.
SHOT_SECONDS = 30
# How long Hombre's checks of a sent kernel may take, and how long writing a
# kernel to the boot stick may: the first save also makes HOMBRE.KRN, 12.5
# MiB of it.
KERNEL_CHECK_SECONDS = 60
SAVE_SECONDS = 180
# How long a kernel started over the link may take to answer, and how often
# the tool tries; the link refuses a connection that follows the last one
# too closely.
BOOT_SECONDS = 90
BOOT_RETRY_SECONDS = 2.0
# How long the tool waits before asking again while dos has not started.
RETRY_SECONDS = 1.0
# While waiting: how often the tool looks for Ctrl+C, and how long silence
# lasts before it sends a PING.
WAIT_SLICE = 0.25
PING_SECONDS = 10.0
# os.open is in text mode by default on Windows; the wrappers translate.
O_BINARY = getattr(os, "O_BINARY", 0)
ARCHIVE_DEVICE = re.compile(r"^L[HZ][0-9]+:?$", re.IGNORECASE)
SHOT_NAME = re.compile(r"^(hombre-shot-\d{8}-\d{6})(?:-(\d+))?\.png$")


def blake2b(data):
    """BLAKE2b with its full 64-byte digest."""
    return hashlib.blake2b(data).digest()


def hkdf2(ck, ikm):
    """Noise's HKDF over HMAC-BLAKE2b, with two outputs."""
    temp = hmac.new(ck, ikm, hashlib.blake2b).digest()
    out1 = hmac.new(temp, b"\x01", hashlib.blake2b).digest()
    return out1, hmac.new(temp, out1 + b"\x02", hashlib.blake2b).digest()


def raw_pub(priv):
    """The 32 raw bytes of an X25519 private key's public key."""
    return priv.public_key().public_bytes(serialization.Encoding.Raw,
                                          serialization.PublicFormat.Raw)


def dh(priv, pub):
    """X25519; cryptography raises ValueError on an all-zero result."""
    return priv.exchange(X25519PublicKey.from_public_bytes(pub))


class Cipher:
    """One direction's ChaCha20-Poly1305 key and nonce counter."""

    def __init__(self, k=None):
        self.k, self.n = k, 0

    def enc(self, ad, p):
        if self.k is None:
            return p
        nonce = b"\x00" * 4 + struct.pack("<Q", self.n)
        self.n += 1
        return ChaCha20Poly1305(self.k).encrypt(nonce, p, ad)

    def dec(self, ad, c):
        if self.k is None:
            return c
        nonce = b"\x00" * 4 + struct.pack("<Q", self.n)
        p = ChaCha20Poly1305(self.k).decrypt(nonce, c, ad)   # raises InvalidTag
        self.n += 1
        return p


class Initiator:
    """Noise XX as the initiator."""

    def __init__(self, s, e, prologue):
        self.s, self.e = s, e
        self.h = PROTOCOL + b"\x00" * (HASHLEN - len(PROTOCOL))
        self.ck = self.h
        self.c = Cipher()
        self.mix_hash(prologue)
        self.re = self.rs = None

    def mix_hash(self, data):
        self.h = blake2b(self.h + data)

    def mix_key(self, ikm):
        self.ck, temp = hkdf2(self.ck, ikm)
        self.c = Cipher(temp[:32])

    def enc_hash(self, p):
        c = self.c.enc(self.h, p)
        self.mix_hash(c)
        return c

    def dec_hash(self, c):
        p = self.c.dec(self.h, c)
        self.mix_hash(c)
        return p

    def write1(self, payload=b""):                 # -> e
        epub = raw_pub(self.e)
        self.mix_hash(epub)
        return epub + self.enc_hash(payload)

    def read2(self, msg):                          # <- e, ee, s, es
        self.re = msg[:32]
        self.mix_hash(self.re)
        self.mix_key(dh(self.e, self.re))
        self.rs = self.dec_hash(msg[32:80])
        self.mix_key(dh(self.e, self.rs))
        return self.dec_hash(msg[80:])

    def write3(self, payload=b""):                 # -> s, se
        cs = self.enc_hash(raw_pub(self.s))
        self.mix_key(dh(self.s, self.re))
        return cs + self.enc_hash(payload)

    def split(self):
        k1, k2 = hkdf2(self.ck, b"")
        return Cipher(k1[:32]), Cipher(k2[:32])    # (send, receive)


def blake2b_256(data):
    """BLAKE2b with a 32-byte digest, not a cut 64-byte one."""
    return hashlib.blake2b(data, digest_size=32).digest()


def pair_commit(h, n_i):
    return blake2b_256(COMMIT_DOMAIN + h + n_i)


def pair_code(h, n_i, n_r):
    digest = blake2b_256(CODE_DOMAIN + h + n_i + n_r)
    return struct.unpack("<Q", digest[:8])[0] % 1000000


def fingerprint(pub):
    return blake2b_256(pub)[:8]


def format_code(code):
    text = "%06d" % code
    return text[:3] + " " + text[3:]


def format_fingerprint(fp):
    text = fp.hex()
    return " ".join(text[i:i + 4] for i in range(0, len(text), 4))


class LinkClosed(Exception):
    """The connection is gone, or a frame failed its checks."""


class ToolError(Exception):
    """A failure that ends the tool with `code`."""

    def __init__(self, message, code):
        super().__init__(message)
        self.code = code


def recv_exact(sock, n):
    data = b""
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise LinkClosed("Hombre closed the connection")
        data += chunk
    return data


class Link:
    """One connection to Hombre, after the handshake."""

    def __init__(self, sock):
        self.sock = sock
        self.rx = b""
        self.send_cipher = self.recv_cipher = None
        self.remote_static = self.h = None
        # (mode, version, kernel bytes, kernel CRC, name, commit), once open_link read it.
        self.welcome = None
        # Called between reads while waiting, at least every WAIT_SLICE seconds.
        self.poll = None

    @classmethod
    def connect(cls, addr, port, static_priv, timeout):
        try:
            sock = socket.create_connection((addr, port), timeout=timeout)
        except OSError as error:
            raise ConnectionError("cannot connect to %s:%d: %s" % (addr, port, error)) from error
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        return cls.connect_sock(sock, static_priv)

    @classmethod
    def connect_sock(cls, sock, static_priv, ephemeral_priv=None):
        """Runs the handshake as the initiator on a connected socket."""
        link = cls(sock)
        noise = Initiator(static_priv, ephemeral_priv or X25519PrivateKey.generate(), PROLOGUE)
        try:
            link.write_frame(noise.write1())
            m2 = link.read_frame()
            if len(m2) != 96:
                raise LinkClosed("the handshake reply has %d bytes, not 96" % len(m2))
            noise.read2(m2)
            link.write_frame(noise.write3())
        except (ValueError, InvalidTag) as error:
            sock.close()
            raise LinkClosed("the handshake failed") from error
        except (LinkClosed, OSError):
            sock.close()
            raise
        link.send_cipher, link.recv_cipher = noise.split()
        link.remote_static, link.h = noise.rs, noise.h
        return link

    def write_frame(self, message):
        self.sock.sendall(struct.pack(">H", len(message)) + message)

    def read_exact(self, n):
        """Bytes kept across a socket timeout, so a retry reads on from here."""
        while len(self.rx) < n:
            chunk = self.sock.recv(n - len(self.rx))
            if not chunk:
                raise LinkClosed("Hombre closed the connection")
            self.rx += chunk
        data, self.rx = self.rx[:n], self.rx[n:]
        return data

    def read_frame(self):
        length = struct.unpack(">H", self.read_exact(2))[0]
        if length == 0 or length > MAX_FRAME:
            raise LinkClosed("a frame of %d bytes" % length)
        return self.read_exact(length)

    def send(self, plain):
        if not 1 <= len(plain) <= MAX_PLAIN:
            raise ValueError("a message is 1 to %d bytes" % MAX_PLAIN)
        self.write_frame(self.send_cipher.enc(b"", plain))

    def recv(self):
        """One plaintext; LinkClosed when the connection ends or a frame is bad."""
        frame = self.read_frame()
        try:
            plain = self.recv_cipher.dec(b"", frame)
        except InvalidTag as error:
            raise LinkClosed("a frame failed authentication") from error
        if not plain:
            raise LinkClosed("an empty message")
        return plain

    def wait(self, wanted, timeout, token=None):
        """A plaintext of a wanted type; PINGs every 10 s while none comes.

        A timeout of None waits for as long as it takes; a PONG the caller
        did not ask for is the answer to one of those PINGs and is skipped.
        """
        deadline = time.monotonic() + (float("inf") if timeout is None else timeout)
        if token is None:
            token = int.from_bytes(os.urandom(4), "little")
        quiet_since = time.monotonic()
        while True:
            if self.poll is not None:
                self.poll()
            left = deadline - time.monotonic()
            if left <= 0:
                raise socket.timeout("waiting for an answer")
            self.sock.settimeout(min(WAIT_SLICE, left))
            try:
                plain = self.recv()
            except socket.timeout:
                if time.monotonic() - quiet_since >= PING_SECONDS:
                    self.send(struct.pack("<BI", PING, token))
                    quiet_since = time.monotonic()
                continue
            quiet_since = time.monotonic()
            if plain[0] == PONG and PONG not in wanted:
                continue
            if plain[0] not in wanted:
                raise LinkClosed("an answer of type 0x%02x" % plain[0])
            return plain

    def close(self):
        self.sock.close()


class Host:
    """A paired Hombre: its public key, address, port and name."""

    def __init__(self, pub, addr, port, name):
        self.pub, self.addr, self.port, self.name = pub, addr, port, name

    def line(self):
        return "%s %s %d %s\n" % (self.pub.hex(), self.addr, self.port, self.name)


def config_base():
    """Where this system keeps a user's settings; XDG_CONFIG_HOME overrides it."""
    base = os.environ.get("XDG_CONFIG_HOME")
    if base:
        return Path(base)
    home = Path.home()
    if sys.platform == "win32":
        appdata = os.environ.get("APPDATA")
        return Path(appdata) if appdata else home / "AppData" / "Roaming"
    if sys.platform == "darwin":
        return home / "Library" / "Application Support"
    return home / ".config"


class Config:
    """The tool's key and its paired hosts, in one directory."""

    def __init__(self, directory=None):
        self.dir = Path(directory) if directory is not None else Path(config_base()) / "hombre"
        self.key_path = self.dir / "key"
        self.hosts_path = self.dir / "hosts"

    def key(self):
        """This PC's private key, made on first use and kept with mode 0600."""
        self.dir.mkdir(mode=0o700, parents=True, exist_ok=True)
        try:
            fd = os.open(self.key_path,
                         os.O_CREAT | os.O_EXCL | os.O_WRONLY | O_BINARY, 0o600)
        except FileExistsError:
            text = self.key_path.read_text(encoding="ascii").strip()
            if len(text) != 64:
                raise ValueError("%s does not hold a key" % self.key_path)
            return X25519PrivateKey.from_private_bytes(bytes.fromhex(text))
        priv = X25519PrivateKey.generate()
        raw = priv.private_bytes(serialization.Encoding.Raw, serialization.PrivateFormat.Raw,
                                 serialization.NoEncryption())
        with os.fdopen(fd, "w", encoding="ascii") as f:
            f.write(raw.hex() + "\n")
        return priv

    def hosts(self):
        try:
            lines = self.hosts_path.read_text(encoding="utf-8").splitlines()
        except FileNotFoundError:
            return []
        hosts = []
        for line in lines:
            parts = line.split(" ", 3)
            if len(parts) != 4 or len(parts[0]) != 64:
                continue
            try:
                hosts.append(Host(bytes.fromhex(parts[0]), parts[1], int(parts[2]), parts[3]))
            except ValueError:
                continue
        return hosts

    def save_hosts(self, hosts):
        self.dir.mkdir(mode=0o700, parents=True, exist_ok=True)
        temp = self.hosts_path.with_name(self.hosts_path.name + ".new")
        fd = os.open(temp, os.O_CREAT | os.O_TRUNC | os.O_WRONLY | O_BINARY, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.writelines(host.line() for host in hosts)
        os.replace(temp, self.hosts_path)


def split_address(text):
    addr, _, port = text.partition(":")
    return addr, int(port) if port else PORT


def printable_text(raw):
    """The bytes as text, with anything outside 0x20 to 0x7E shown as '?'."""
    return "".join(chr(b) if 0x20 <= b <= 0x7E else "?" for b in raw)


def parse_welcome(plain):
    """(mode, version, kernel bytes, kernel CRC, name, commit) of a WELCOME."""
    if len(plain) < 13 or plain[0] != WELCOME:
        raise LinkClosed("not a WELCOME")
    name_end = 13 + plain[12]
    if len(plain) < name_end:
        raise LinkClosed("not a WELCOME")
    mode, version, kernel_bytes, kernel_crc = struct.unpack("<BHII", plain[1:12])
    commit = ""
    if len(plain) > name_end:
        commit_length = plain[name_end]
        if commit_length > MAX_COMMIT or len(plain) != name_end + 1 + commit_length:
            raise LinkClosed("not a WELCOME")
        commit = printable_text(plain[name_end + 1:])
    return mode, version, kernel_bytes, kernel_crc, printable_text(plain[13:name_end]), commit


def ping_line(name, kernel_bytes, kernel_crc, commit, seconds):
    """The line ping prints, with the commit when the welcome carried one."""
    commit_text = "commit %s, " % commit if commit else ""
    return "%s: kernel %d bytes, crc %08x, %s%.1f ms" % (
        name, kernel_bytes, kernel_crc, commit_text, seconds * 1000)


def parse_done(plain):
    """(request type, value) of a DONE."""
    if len(plain) != 6 or plain[0] != DONE:
        raise LinkClosed("not a DONE")
    return plain[1], struct.unpack("<I", plain[2:6])[0]


def parse_failed(plain):
    """(request type, text) of a FAILED."""
    if len(plain) < 4 or plain[0] != FAILED:
        raise LinkClosed("not a FAILED")
    request, length = struct.unpack("<BH", plain[1:4])
    if len(plain) != 4 + length:
        raise LinkClosed("a malformed FAILED")
    return request, plain[4:]


def parse_mounted(plain):
    """(device, volume, files, damaged_after) of a MOUNTED."""
    if len(plain) < 13 or plain[0] != MOUNTED:
        raise LinkClosed("not a MOUNTED")
    device_len = struct.unpack("<H", plain[1:3])[0]
    device_end = 3 + device_len
    if len(plain) < device_end + 2:
        raise LinkClosed("a malformed MOUNTED")
    volume_len = struct.unpack("<H", plain[device_end:device_end + 2])[0]
    volume_end = device_end + 2 + volume_len
    if len(plain) != volume_end + 8:
        raise LinkClosed("a malformed MOUNTED")
    files, damaged_after = struct.unpack("<II", plain[volume_end:volume_end + 8])
    device = plain[3:device_end].decode("latin-1")
    volume = plain[device_end + 2:volume_end].decode("latin-1")
    return device, volume, files, damaged_after


def parse_exit(plain):
    """(rc, how, text) of an EXIT; how is 0 returned, 1 not loaded, 2 stopped."""
    if len(plain) < 8 or plain[0] != EXIT:
        raise LinkClosed("not an EXIT")
    rc, how, length = struct.unpack("<IBH", plain[1:8])
    if len(plain) != 8 + length or how > 2:
        raise LinkClosed("a malformed EXIT")
    return rc, how, plain[8:]


def parse_lost(plain):
    """(stream, bytes) of a LOST; stream is 0 output, 1 log."""
    if len(plain) != 6 or plain[0] != LOST:
        raise LinkClosed("not a LOST")
    return plain[1], struct.unpack("<I", plain[2:6])[0]


def parse_shot_begin(plain):
    """(width, height, format, encoding, bytes, capture_us) of a SHOT_BEGIN."""
    if len(plain) != 19 or plain[0] != SHOT_BEGIN:
        raise LinkClosed("a malformed SHOT_BEGIN")
    width, height, fmt, encoding, size, capture_us = struct.unpack("<IIBBII", plain[1:])
    # 16 bits hold each side, no picture has more than 64 Mpixel, and no
    # encoding is larger than a raw row.
    if (not 1 <= width <= 65535 or not 1 <= height <= 65535 or width * height > 1 << 26
            or fmt not in (0, 1) or encoding != 1 or size > height * (1 + 4 * width)):
        raise LinkClosed("a malformed SHOT_BEGIN")
    return width, height, fmt, encoding, size, capture_us


def wire_text(text, limit):
    """The bytes of a path or argument list: 1 to `limit` printable ASCII bytes."""
    try:
        raw = text.encode("ascii")
        printable = all(0x20 <= b <= 0x7E for b in raw)
    except UnicodeEncodeError:
        raw, printable = b"", False
    if not printable or not 1 <= len(raw) <= limit:
        raise ToolError("%r is not 1 to %d printable ASCII bytes." % (text, limit),
                        EXIT_FAILED)
    return raw


def clean_name(text):
    """1 to 31 printable ASCII bytes, as the protocol's names must be."""
    name = "".join(c for c in text if " " <= c <= "~")[:MAX_NAME]
    return name or "pc"


def chosen_host(args, config):
    """The stored host a command names, or the only one there is."""
    hosts = config.hosts()
    if args.host:
        for host in hosts:
            if host.name == args.host:
                return host
        addr, port = split_address(args.host)
        for host in hosts:
            if host.addr == addr and host.port == port:
                return host
        return None
    return hosts[0] if len(hosts) == 1 else None


def pair_address(args, config):
    """Where pair connects: its argument, --host, or a stored name."""
    if args.address:
        return split_address(args.address)
    if args.host:
        for host in config.hosts():
            if host.name == args.host:
                return host.addr, host.port
        return split_address(args.host)
    return None


def store_host(config, pub, addr, port, name):
    """Keeps the host under its key, replacing what named the same place."""
    hosts = [host for host in config.hosts()
             if host.pub != pub and (host.addr, host.port) != (addr, port)]
    hosts.append(Host(pub, addr, port, name))
    config.save_hosts(hosts)


def open_link(args, config):
    """A link to the paired host, its key checked and its WELCOME read."""
    host = chosen_host(args, config)
    if host is None:
        raise ToolError("No paired Hombre matches: run pair first.", EXIT_PROTOCOL)
    try:
        link = Link.connect(host.addr, host.port, config.key(), args.timeout)
    except LinkClosed as error:
        raise ToolError(str(error), EXIT_PROTOCOL) from error
    except OSError as error:
        raise ToolError(str(error), EXIT_CONNECT) from error
    try:
        if link.remote_static != host.pub:
            raise ToolError("Hombre's key changed: run pair again if that is expected.",
                            EXIT_PROTOCOL)
        first = link.recv()
        if first[0] == REFUSED:
            raise ToolError("Hombre does not know this PC: run pair again.", EXIT_FAILED)
        link.welcome = parse_welcome(first)
        if link.welcome[0] != 0:
            raise ToolError("Hombre is pairing, not ready.", EXIT_PROTOCOL)
        return link
    except ToolError:
        link.close()
        raise
    except LinkClosed as error:
        link.close()
        raise ToolError(str(error), EXIT_PROTOCOL) from error
    except OSError as error:
        link.close()
        raise ToolError(str(error), EXIT_CONNECT) from error


def with_link(args, config, action):
    """Runs action with a checked link, printing any failure."""
    try:
        link = open_link(args, config)
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code
    try:
        return action(link)
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code
    except LinkClosed as error:
        print(error, file=sys.stderr)
        return EXIT_PROTOCOL
    except OSError as error:
        print(error, file=sys.stderr)
        return EXIT_CONNECT
    finally:
        link.close()


def request(link, message, wanted, expected, timeout, refusal=None):
    """Sends a request, repeating it every second while Hombre is "not ready".

    Early in a boot dos has not started, so that answer comes before the
    tool should give up; at the sad disk the request starts the system
    without a disk. What follows "not ready: " says what holds it back,
    and the tool says it when it gives up. A run that was taken answers
    nothing until its program writes or ends, so silence there means it
    went ahead: the last try too gets the time to be refused. A refusal
    callback turns a FAILED text into the ToolError for requests whose
    reasons have exit codes of their own.
    """
    deadline = time.monotonic() + timeout
    why = b""
    while True:
        left = deadline - time.monotonic()
        if left <= 0:
            if why:
                raise ToolError("Hombre is not ready: %s." % why.decode("latin-1"),
                                EXIT_FAILED)
            raise ToolError("Hombre is not ready.", EXIT_FAILED)
        link.send(message)
        try:
            plain = link.wait(wanted | {FAILED}, max(left, RETRY_SECONDS))
        except socket.timeout:
            if expected == RUN:
                return None
            raise
        if plain[0] != FAILED:
            return plain
        failed, text = parse_failed(plain)
        if failed != expected:
            raise LinkClosed("a FAILED for 0x%02x" % failed)
        if text != b"not ready" and not text.startswith(b"not ready: "):
            if refusal is not None:
                raise refusal(text)
            raise ToolError(text.decode("latin-1"), EXIT_FAILED)
        why = text[len(b"not ready: "):]
        time.sleep(min(RETRY_SECONDS, max(deadline - time.monotonic(), 0.0)))


def put_file(link, local, remote, timeout):
    """Sends a file; Hombre's DONE says how many bytes it wrote."""
    data = Path(local).read_bytes()
    if not data:
        raise ToolError("%s is empty: the dev link cannot send an empty file." % local,
                        EXIT_FAILED)
    if len(data) > MAX_TRANSFER:
        raise ToolError("%s is over the dev link's %d bytes." % (local, MAX_TRANSFER),
                        EXIT_FAILED)
    if remote is None:
        remote = "RAM:" + Path(local).name
    path = wire_text(remote, MAX_PATH)
    begin = bytes([SEND_BEGIN]) + struct.pack("<BIH", 0, len(data), len(path)) + path
    request(link, begin, {DONE}, SEND_BEGIN, timeout)
    link.sock.settimeout(FILE_WRITE_SECONDS)
    for at in range(0, len(data), MAX_DATA):
        link.send(bytes([SEND_DATA]) + data[at:at + MAX_DATA])
    reply = link.wait({DONE, FAILED}, FILE_WRITE_SECONDS)
    if reply[0] == FAILED:
        _, text = parse_failed(reply)
        raise ToolError(text.decode("latin-1"), EXIT_FAILED)
    done, written = parse_done(reply)
    if done != SEND_DATA:
        raise LinkClosed("a DONE for 0x%02x" % done)
    print("Sent %d bytes to %s." % (written, remote))


def parse_drive(text):
    """The drive number of "0" to "3" or "DF0" to "DF3", with or without a colon."""
    name = text.strip().upper()
    if name.endswith(":"):
        name = name[:-1]
    if name.startswith("DF"):
        name = name[2:]
    if len(name) == 1 and "0" <= name < str(DRIVES):
        return int(name)
    raise ToolError("%r is not a floppy drive: give 0 to 3 or DF0: to DF3:." % text,
                    EXIT_FAILED)


def parse_archive_device(text):
    """The archive volume of "LH0" or "LZ1:", or None for anything else."""
    name = text.strip()
    if not ARCHIVE_DEVICE.match(name):
        return None
    name = name.rstrip(":").upper()
    return name if len(name) <= MAX_ARCHIVE_DEVICE else None


def archive_name(local):
    """The archive's base name as 1 to 255 printable ASCII bytes."""
    base = os.fsencode(os.path.basename(local))
    name = bytes(b if 0x20 <= b <= 0x7E else 0x5F for b in base)[:MAX_ARCHIVE_NAME]
    return name or b"archive"


def lha_header_ok(data):
    """Whether the first bytes hold a level 0 to 3 LHA header."""
    if len(data) < 22:
        return False
    method = data[2:7]
    if method[:1] != b"-" or method[4:] != b"-":
        return False
    if method[1:2] != b"l" and method[1:3] != b"pm":
        return False
    level = data[20]
    if level > 3:
        return False
    if level >= 2:
        return struct.unpack("<H", data[0:2])[0] >= 24
    size = data[0]
    return (size >= 22 and len(data) >= size + 2 and
            data[1] == sum(data[2:size + 2]) % 256)


def archive_kind(data):
    """'lzx' or 'lha' when the file starts with that archive's header, else None."""
    if len(data) >= 10 and data[:4] == b"LZX\x00":
        return "lzx"
    return "lha" if lha_header_ok(data) else None


def local_bytes(local):
    """A local file's bytes; an empty file is refused as not a disk image."""
    try:
        data = Path(local).read_bytes()
    except OSError as error:
        raise ToolError("cannot read %s: %s" % (local, error.strerror or error),
                        EXIT_FAILED) from error
    if not data:
        raise ToolError("%s is empty, not a disk image." % local, EXIT_NOT_IMAGE)
    return data


def check_disk_size(local, data):
    if len(data) > MAX_DISK:
        raise ToolError("%s has %d bytes: a disk image is at most %d bytes (4 MiB)." %
                        (local, len(data), MAX_DISK), EXIT_FAILED)


def disk_image(local):
    """The bytes of a floppy image to insert, checked before anything is sent."""
    data = local_bytes(local)
    check_disk_size(local, data)
    return data


def disk_failure(drive, text):
    """The error of a disk change Hombre refused, with the exit code its reason has."""
    reason = text.decode("latin-1")
    code = EXIT_FAILED
    if reason.startswith("not a disk image"):
        code = EXIT_NOT_IMAGE
    elif reason.startswith("drive busy"):
        code = EXIT_BUSY
    return ToolError("DF%d: %s." % (drive, reason), code)


def mount_failure(local, text):
    """The error of an archive Hombre refused, naming the file it came from."""
    reason = text.decode("latin-1")
    # A refusal after the data names its stage before the reason.
    detail = reason[len("mount: "):] if reason.startswith("mount: ") else reason
    code = EXIT_FAILED
    if detail.startswith("busy"):
        code = EXIT_BUSY
    elif detail.startswith("not an"):
        code = EXIT_NOT_IMAGE
    return ToolError("%s: %s." % (local, reason), code)


def unmount_failure(device, text):
    """The error of an archive eject Hombre refused, naming the device."""
    reason = text.decode("latin-1")
    code = EXIT_BUSY if reason.startswith("busy") else EXIT_FAILED
    return ToolError("%s: %s." % (device, reason), code)


def insert_disk(link, data, drive, name, timeout):
    """Sends a floppy image for the drive; Hombre's DONE says it went in."""
    begin = bytes([INSERT]) + struct.pack("<BI", drive, len(data))
    reply = request(link, begin, {DONE}, INSERT, timeout)
    if parse_done(reply) != (INSERT, 0):
        raise LinkClosed("an unexpected answer to INSERT")
    link.sock.settimeout(DISK_SECONDS)
    for at in range(0, len(data), MAX_DATA):
        link.send(bytes([SEND_DATA]) + data[at:at + MAX_DATA])
    reply = link.wait({DONE, FAILED}, max(timeout, DISK_SECONDS))
    if reply[0] == FAILED:
        failed, text = parse_failed(reply)
        if failed != SEND_DATA:
            raise LinkClosed("a FAILED for 0x%02x" % failed)
        raise disk_failure(drive, text)
    done, inserted = parse_done(reply)
    if done != SEND_DATA or inserted != len(data):
        raise LinkClosed("a DONE of %d for 0x%02x" % (inserted, done))
    print("Inserted %s in DF%d:." % (name, drive))


def mount_archive(link, local, data, timeout):
    """Sends an archive to mount as the lowest free LH<n> or LZ<n>."""
    name = archive_name(local)
    begin = bytes([MOUNT_ARCHIVE]) + struct.pack("<IH", len(data), len(name)) + name
    reply = request(link, begin, {DONE}, MOUNT_ARCHIVE, timeout,
                    refusal=lambda text: mount_failure(local, text))
    if parse_done(reply) != (MOUNT_ARCHIVE, 0):
        raise LinkClosed("an unexpected answer to MOUNT_ARCHIVE")
    link.sock.settimeout(DISK_SECONDS)
    for at in range(0, len(data), MAX_DATA):
        link.send(bytes([SEND_DATA]) + data[at:at + MAX_DATA])
    reply = link.wait({MOUNTED, FAILED}, max(timeout, DISK_SECONDS))
    if reply[0] == FAILED:
        failed, text = parse_failed(reply)
        if failed != SEND_DATA:
            raise LinkClosed("a FAILED for 0x%02x" % failed)
        raise mount_failure(local, text)
    device, volume, _, damaged_after = parse_mounted(reply)
    if damaged_after:
        print("Mounted %s as %s:, damaged after %d entries." %
              (volume, device, damaged_after))
    else:
        print("Mounted %s as %s:." % (volume, device))


def eject_disk(link, drive, timeout):
    """Takes the disk out of the drive."""
    link.send(bytes([EJECT, drive]))
    reply = link.wait({DONE, FAILED}, max(timeout, DISK_SECONDS))
    if reply[0] == FAILED:
        failed, text = parse_failed(reply)
        if failed != EJECT:
            raise LinkClosed("a FAILED for 0x%02x" % failed)
        raise disk_failure(drive, text)
    if parse_done(reply) != (EJECT, 0):
        raise LinkClosed("an unexpected answer to EJECT")
    print("Ejected DF%d:." % drive)


def unmount_archive(link, device, timeout):
    """Unmounts an archive volume; a busy volume answers once it is free."""
    name = device.encode("ascii")
    link.send(bytes([UNMOUNT_ARCHIVE]) + struct.pack("<H", len(name)) + name)
    try:
        reply = link.wait({DONE, FAILED}, max(timeout, DISK_SECONDS))
    except socket.timeout as error:
        raise ToolError("%s: eject waiting, files or locks open." % device,
                        EXIT_BUSY) from error
    if reply[0] == FAILED:
        failed, text = parse_failed(reply)
        if failed != UNMOUNT_ARCHIVE:
            raise LinkClosed("a FAILED for 0x%02x" % failed)
        raise unmount_failure(device, text)
    if parse_done(reply) != (UNMOUNT_ARCHIVE, 0):
        raise LinkClosed("an unexpected answer to UNMOUNT_ARCHIVE")
    print("Ejected %s:." % device)


def kernel_image(local):
    """The bytes of a kernel to send, checked as far as the tool can."""
    try:
        data = Path(local).read_bytes()
    except OSError as error:
        raise ToolError("cannot read %s: %s" % (local, error.strerror or error),
                        EXIT_FAILED) from error
    if len(data) > MAX_TRANSFER:
        raise ToolError("%s has %d bytes: a kernel is at most %d bytes (12 MiB)." %
                        (local, len(data), MAX_TRANSFER), EXIT_FAILED)
    if data[:4] != b"\x7fELF":
        raise ToolError("%s is not an ELF file." % local, EXIT_FAILED)
    return data


def send_kernel(link, data, timeout):
    """Sends a kernel; Hombre's DONE says it passed the checks a loader makes."""
    begin = bytes([SEND_BEGIN]) + struct.pack("<BIH", 1, len(data), 0)
    request(link, begin, {DONE}, SEND_BEGIN, timeout)
    link.sock.settimeout(FILE_WRITE_SECONDS)
    for at in range(0, len(data), MAX_DATA):
        link.send(bytes([SEND_DATA]) + data[at:at + MAX_DATA])
    reply = link.wait({DONE, FAILED}, max(timeout, KERNEL_CHECK_SECONDS))
    if reply[0] == FAILED:
        failed, text = parse_failed(reply)
        if failed != SEND_DATA:
            raise LinkClosed("a FAILED for 0x%02x" % failed)
        raise ToolError("Hombre refused the kernel: %s." % text.decode("latin-1"), EXIT_FAILED)
    if parse_done(reply) != (SEND_DATA, len(data)):
        raise LinkClosed("an unexpected answer to the kernel")


def save_slot(link, what, timeout):
    """SAVE: 0 the running kernel, 1 the one sent, 2 clears; the bytes written."""
    reply = request(link, bytes([SAVE, what]), {DONE}, SAVE, max(timeout, SAVE_SECONDS))
    request_type, written = parse_done(reply)
    if request_type != SAVE:
        raise LinkClosed("a DONE for 0x%02x" % request_type)
    return written


def reboot(link, reset, timeout):
    """REBOOT: Hombre answers, then restarts once the answer has left."""
    reply = request(link, bytes([REBOOT, 1 if reset else 0]), {DONE}, REBOOT, timeout)
    if parse_done(reply) != (REBOOT, 0):
        raise LinkClosed("an unexpected answer to REBOOT")


def start_kernel(link):
    """BOOT: Hombre answers, then restarts into the kernel it was sent."""
    reply = request(link, bytes([BOOT]), {DONE}, BOOT, KERNEL_CHECK_SECONDS)
    if parse_done(reply) != (BOOT, 0):
        raise LinkClosed("an unexpected answer to BOOT")


def running_kernel(args, config, seconds):
    """The CRC of the kernel Hombre runs once it answers again.

    The first try waits, so the kernel that was told to restart has gone.
    Early in a boot the CRC is not worked out yet and reads 0.
    """
    deadline = time.monotonic() + seconds
    why = "it did not answer"
    while True:
        time.sleep(BOOT_RETRY_SECONDS)
        try:
            link = open_link(args, config)
        except ToolError as error:
            why = str(error)
        else:
            crc = link.welcome[3]
            link.close()
            if crc != 0:
                return crc
        if time.monotonic() >= deadline:
            raise ToolError("Hombre did not come back within %d s: %s" %
                            (seconds, why.rstrip(".")), EXIT_CONNECT)


def write_output(data):
    """Writes program output as text, with 0x9B as the ESC [ sequence."""
    sys.stdout.write(data.replace(b"\x9b", b"\x1b[").decode("latin-1"))
    sys.stdout.flush()


class BreakSender:
    """The first Ctrl+C reaches the program as BREAK; the second ends the tool.

    The handler only notes the key. The BREAK is sent between reads, never
    inside another message, which would put the two out of order.
    """

    def __init__(self, link):
        self.link = link
        self.pressed = self.sent = False

    def __call__(self, signum, frame):
        if self.pressed:
            raise KeyboardInterrupt
        self.pressed = True

    def flush(self):
        if self.pressed and not self.sent:
            self.sent = True
            self.link.send(bytes([BREAK]))
            print("[break sent]", file=sys.stderr, flush=True)


class StopOnCtrlC:
    """Ctrl+C is noted by the handler and acted on between reads.

    Raising from inside a send would put it in the middle of a message, so
    the waiting loop calls check() before each read instead.
    """

    def __init__(self):
        self.pressed = False

    def __call__(self, signum, frame):
        self.pressed = True

    def check(self):
        if self.pressed:
            raise KeyboardInterrupt


def log_stream(link, follow, timeout, stop=None):
    """Shows Hombre's log; a following one keeps going until Ctrl+C."""
    stop = stop if stop is not None else StopOnCtrlC()
    previous = signal.signal(signal.SIGINT, stop)
    link.poll = stop.check
    try:
        link.send(bytes([LOG, 1 if follow else 0]))
        while True:
            plain = link.wait({LOG_TEXT, LOST, DONE}, None if follow else timeout)
            if plain[0] == LOG_TEXT:
                sys.stdout.write(plain[1:].decode("latin-1"))
                sys.stdout.flush()
            elif plain[0] == LOST:
                stream, lost = parse_lost(plain)
                if stream == 1 and lost != 0:
                    print("[%d bytes lost]" % lost, file=sys.stderr, flush=True)
            else:
                request, value = parse_done(plain)
                if request != LOG or value not in (0, 1):
                    raise LinkClosed("a DONE of %d for 0x%02x" % (value, request))
                if value == 1:
                    return EXIT_OK
    finally:
        link.poll = None
        signal.signal(signal.SIGINT, previous)


def run_program(link, program, arguments, timeout):
    """Runs a program, streaming its output, and gives its return code."""
    path = program
    if Path(program).is_file():
        path = "RAM:" + Path(program).name
        put_file(link, program, path, timeout)
    path_raw = wire_text(path, MAX_PATH)
    args_text = " ".join(arguments)
    args_raw = wire_text(args_text, MAX_ARGS) if args_text else b""
    message = (bytes([RUN]) + struct.pack("<H", len(path_raw)) + path_raw +
               struct.pack("<H", len(args_raw)) + args_raw)
    breaker = BreakSender(link)
    link.poll = breaker.flush
    previous = signal.signal(signal.SIGINT, breaker)
    try:
        plain = request(link, message, {OUTPUT, EXIT, LOST}, RUN, timeout)
        while True:
            if plain is not None:
                if plain[0] == OUTPUT:
                    write_output(plain[1:])
                elif plain[0] == LOST:
                    stream, lost = parse_lost(plain)
                    if stream == 0 and lost != 0:
                        print("[%d bytes of output lost]" % lost, file=sys.stderr,
                              flush=True)
                else:
                    rc, how, text = parse_exit(plain)
                    if how != 0:
                        print(text.decode("latin-1"), file=sys.stderr)
                        return EXIT_FAILED
                    return min(rc, 255)
            plain = link.wait({OUTPUT, EXIT, LOST}, None)
    finally:
        link.poll = None
        signal.signal(signal.SIGINT, previous)


# Key names, the HID usage each sends and the Amiga raw code its key has,
# or None where the Amiga keyboard has no such key.
KEYS = [
    (("a",), 0x04, 0x20),
    (("b",), 0x05, 0x35),
    (("c",), 0x06, 0x33),
    (("d",), 0x07, 0x22),
    (("e",), 0x08, 0x12),
    (("f",), 0x09, 0x23),
    (("g",), 0x0A, 0x24),
    (("h",), 0x0B, 0x25),
    (("i",), 0x0C, 0x17),
    (("j",), 0x0D, 0x26),
    (("k",), 0x0E, 0x27),
    (("l",), 0x0F, 0x28),
    (("m",), 0x10, 0x37),
    (("n",), 0x11, 0x36),
    (("o",), 0x12, 0x18),
    (("p",), 0x13, 0x19),
    (("q",), 0x14, 0x10),
    (("r",), 0x15, 0x13),
    (("s",), 0x16, 0x21),
    (("t",), 0x17, 0x14),
    (("u",), 0x18, 0x16),
    (("v",), 0x19, 0x34),
    (("w",), 0x1A, 0x11),
    (("x",), 0x1B, 0x32),
    (("y",), 0x1C, 0x15),
    (("z",), 0x1D, 0x31),
    (("1",), 0x1E, 0x01),
    (("2",), 0x1F, 0x02),
    (("3",), 0x20, 0x03),
    (("4",), 0x21, 0x04),
    (("5",), 0x22, 0x05),
    (("6",), 0x23, 0x06),
    (("7",), 0x24, 0x07),
    (("8",), 0x25, 0x08),
    (("9",), 0x26, 0x09),
    (("0",), 0x27, 0x0A),
    (("ret", "enter", "return"), 0x28, 0x44),
    (("esc", "escape"), 0x29, 0x45),
    (("backspace", "bs"), 0x2A, 0x41),
    (("tab",), 0x2B, 0x42),
    (("spc", "space"), 0x2C, 0x40),
    (("minus",), 0x2D, 0x0B),
    (("equal",), 0x2E, 0x0C),
    (("bracket_left",), 0x2F, 0x1A),
    (("bracket_right",), 0x30, 0x1B),
    (("backslash",), 0x31, 0x0D),
    (("numbersign",), 0x32, 0x2B),
    (("semicolon",), 0x33, 0x29),
    (("apostrophe",), 0x34, 0x2A),
    (("grave_accent",), 0x35, 0x00),
    (("comma",), 0x36, 0x38),
    (("dot",), 0x37, 0x39),
    (("slash",), 0x38, 0x3A),
    (("caps_lock",), 0x39, 0x62),
    (("f1",), 0x3A, 0x50),
    (("f2",), 0x3B, 0x51),
    (("f3",), 0x3C, 0x52),
    (("f4",), 0x3D, 0x53),
    (("f5",), 0x3E, 0x54),
    (("f6",), 0x3F, 0x55),
    (("f7",), 0x40, 0x56),
    (("f8",), 0x41, 0x57),
    (("f9",), 0x42, 0x58),
    (("f10",), 0x43, 0x59),
    (("f11",), 0x44, None),
    (("f12",), 0x45, None),
    (("print", "sysrq"), 0x46, None),
    (("scroll_lock",), 0x47, None),
    (("pause",), 0x48, None),
    (("insert", "help"), 0x49, 0x5F),
    (("home",), 0x4A, None),
    (("pgup", "pageup"), 0x4B, None),
    (("delete", "del"), 0x4C, 0x46),
    (("end",), 0x4D, None),
    (("pgdn", "pagedown"), 0x4E, None),
    (("right",), 0x4F, 0x4E),
    (("left",), 0x50, 0x4F),
    (("down",), 0x51, 0x4D),
    (("up",), 0x52, 0x4C),
    (("num_lock",), 0x53, None),
    (("kp_divide",), 0x54, 0x5C),
    (("kp_multiply",), 0x55, 0x5D),
    (("kp_subtract",), 0x56, 0x4A),
    (("kp_add",), 0x57, 0x5E),
    (("kp_enter",), 0x58, 0x43),
    (("kp_1",), 0x59, 0x1D),
    (("kp_2",), 0x5A, 0x1E),
    (("kp_3",), 0x5B, 0x1F),
    (("kp_4",), 0x5C, 0x2D),
    (("kp_5",), 0x5D, 0x2E),
    (("kp_6",), 0x5E, 0x2F),
    (("kp_7",), 0x5F, 0x3D),
    (("kp_8",), 0x60, 0x3E),
    (("kp_9",), 0x61, 0x3F),
    (("kp_0",), 0x62, 0x0F),
    (("kp_decimal",), 0x63, 0x3C),
    (("less",), 0x64, 0x30),
    (("menu",), 0x65, None),
    (("ctrl", "ctrl_l", "lctrl"), 0xE0, 0x63),
    (("shift", "shift_l", "lshift"), 0xE1, 0x60),
    (("alt", "alt_l", "lalt"), 0xE2, 0x64),
    (("meta_l", "lgui", "lamiga"), 0xE3, 0x66),
    (("ctrl_r", "rctrl"), 0xE4, 0x63),
    (("shift_r", "rshift"), 0xE5, 0x61),
    (("alt_r", "ralt", "altgr"), 0xE6, 0x65),
    (("meta_r", "rgui", "ramiga"), 0xE7, 0x67),
]

KEY_BY_NAME = {name: hid for names, hid, _ in KEYS for name in names}
SHIFT_USAGE = KEY_BY_NAME["shift"]
ALTGR_USAGE = KEY_BY_NAME["altgr"]


def amiga_to_usage():
    """The lowest HID usage of each Amiga raw key code."""
    table = {}
    for _, hid, amiga in KEYS:
        if amiga is not None and (amiga not in table or hid < table[amiga]):
            table[amiga] = hid
    return table


AMIGA_TO_USAGE = amiga_to_usage()

# The Swedish layout's key faces, as key_face has them: the normal, shifted
# and AltGr Latin-1 characters of a usage, zero for none.
SE_FACES = {
    0x1E: (0x31, 0x21, 0),
    0x1F: (0x32, 0x22, 0x40),
    0x20: (0x33, 0x23, 0xA3),
    0x21: (0x34, 0xA4, 0x24),
    0x22: (0x35, 0x25, 0),
    0x23: (0x36, 0x26, 0),
    0x24: (0x37, 0x2F, 0x7B),
    0x25: (0x38, 0x28, 0x5B),
    0x26: (0x39, 0x29, 0x5D),
    0x27: (0x30, 0x3D, 0x7D),
    0x28: (0x0A, 0x0A, 0),
    0x29: (0x1B, 0x1B, 0),
    0x2A: (0x08, 0x08, 0),
    0x2B: (0x09, 0x09, 0),
    0x2C: (0x20, 0x20, 0),
    0x2D: (0x2B, 0x3F, 0x5C),
    0x30: (0, 0, 0x7E),
    0x31: (0x27, 0x2A, 0),
    0x32: (0x27, 0x2A, 0),
    0x35: (0xA7, 0xBD, 0),
    0x36: (0x2C, 0x3B, 0),
    0x37: (0x2E, 0x3A, 0),
    0x38: (0x2D, 0x5F, 0),
    0x4C: (0x7F, 0x7F, 0),
    0x54: (0x2F, 0x2F, 0),
    0x55: (0x2A, 0x2A, 0),
    0x56: (0x2D, 0x2D, 0),
    0x57: (0x2B, 0x2B, 0),
    0x58: (0x0A, 0x0A, 0),
    0x59: (0x31, 0x31, 0),
    0x5A: (0x32, 0x32, 0),
    0x5B: (0x33, 0x33, 0),
    0x5C: (0x34, 0x34, 0),
    0x5D: (0x35, 0x35, 0),
    0x5E: (0x36, 0x36, 0),
    0x5F: (0x37, 0x37, 0),
    0x60: (0x38, 0x38, 0),
    0x61: (0x39, 0x39, 0),
    0x62: (0x30, 0x30, 0),
    0x63: (0x2C, 0x2C, 0),
    0x64: (0x3C, 0x3E, 0x7C),
}

# The lower-case letter of each usage, as keymap_letter has it.
SE_LETTERS = {0x04 + at: chr(0x61 + at) for at in range(26)}
SE_LETTERS.update({0x2F: "å", 0x33: "ö", 0x34: "ä"})

# The printable US characters by key position: char -> (usage, needs Shift).
US_CHARS = {
    "a": (0x04, False), "A": (0x04, True),
    "b": (0x05, False), "B": (0x05, True),
    "c": (0x06, False), "C": (0x06, True),
    "d": (0x07, False), "D": (0x07, True),
    "e": (0x08, False), "E": (0x08, True),
    "f": (0x09, False), "F": (0x09, True),
    "g": (0x0A, False), "G": (0x0A, True),
    "h": (0x0B, False), "H": (0x0B, True),
    "i": (0x0C, False), "I": (0x0C, True),
    "j": (0x0D, False), "J": (0x0D, True),
    "k": (0x0E, False), "K": (0x0E, True),
    "l": (0x0F, False), "L": (0x0F, True),
    "m": (0x10, False), "M": (0x10, True),
    "n": (0x11, False), "N": (0x11, True),
    "o": (0x12, False), "O": (0x12, True),
    "p": (0x13, False), "P": (0x13, True),
    "q": (0x14, False), "Q": (0x14, True),
    "r": (0x15, False), "R": (0x15, True),
    "s": (0x16, False), "S": (0x16, True),
    "t": (0x17, False), "T": (0x17, True),
    "u": (0x18, False), "U": (0x18, True),
    "v": (0x19, False), "V": (0x19, True),
    "w": (0x1A, False), "W": (0x1A, True),
    "x": (0x1B, False), "X": (0x1B, True),
    "y": (0x1C, False), "Y": (0x1C, True),
    "z": (0x1D, False), "Z": (0x1D, True),
    "1": (0x1E, False), "!": (0x1E, True),
    "2": (0x1F, False), "@": (0x1F, True),
    "3": (0x20, False), "#": (0x20, True),
    "4": (0x21, False), "$": (0x21, True),
    "5": (0x22, False), "%": (0x22, True),
    "6": (0x23, False), "^": (0x23, True),
    "7": (0x24, False), "&": (0x24, True),
    "8": (0x25, False), "*": (0x25, True),
    "9": (0x26, False), "(": (0x26, True),
    "0": (0x27, False), ")": (0x27, True),
    " ": (0x2C, False),
    "-": (0x2D, False), "_": (0x2D, True),
    "=": (0x2E, False), "+": (0x2E, True),
    "[": (0x2F, False), "{": (0x2F, True),
    "]": (0x30, False), "}": (0x30, True),
    "\\": (0x31, False), "|": (0x31, True),
    ";": (0x33, False), ":": (0x33, True),
    "'": (0x34, False), '"': (0x34, True),
    "`": (0x35, False), "~": (0x35, True),
    ",": (0x36, False), "<": (0x36, True),
    ".": (0x37, False), ">": (0x37, True),
    "/": (0x38, False), "?": (0x38, True),
}


def derive_se_chars():
    """The Swedish layout as char -> (usage, modifier usages) for type."""
    chars = {}
    for usage in range(0x04, 0x65):
        if 0x54 <= usage <= 0x63:
            continue
        letter = SE_LETTERS.get(usage)
        if letter is not None:
            lower = ord(letter)
            faces = (lower, lower - 0x20, 0xB5 if usage == 0x10 else 0)
        else:
            faces = SE_FACES.get(usage, (0, 0, 0))
        for code, modifiers in zip(faces, ((), (SHIFT_USAGE,), (ALTGR_USAGE,))):
            if code != 0:
                chars.setdefault(chr(code), (usage, modifiers))
    return chars


def derive_us_chars():
    """The US layout as char -> (usage, modifier usages) for type."""
    chars = {char: (usage, (SHIFT_USAGE,) if shifted else ())
             for char, (usage, shifted) in US_CHARS.items()}
    chars["\n"] = (0x28, ())
    chars["\t"] = (0x2B, ())
    return chars


KEYMAP_CHARS = {"se": derive_se_chars(), "us": derive_us_chars()}


def parse_ms(text):
    """A hold or gap in milliseconds, zero or more."""
    try:
        value = int(text)
    except ValueError:
        raise ToolError("%r is not a number of milliseconds." % text, EXIT_FAILED) from None
    if value < 0:
        raise ToolError("%r is not a number of milliseconds: give zero or more." % text,
                        EXIT_FAILED)
    return value


def parse_keymap_name(text):
    """'se' or 'us', the keymap of type."""
    name = text.lower()
    if name not in KEYMAP_CHARS:
        raise ToolError("%r is not a keymap: give se or us." % text, EXIT_FAILED)
    return name


KEY_OPTIONS = {
    "--hold": (parse_ms, KEY_HOLD_MS),
    "--gap": (parse_ms, KEY_GAP_MS),
    "--list": (None, False),
}
TYPE_OPTIONS = {
    "--keymap": (parse_keymap_name, "se"),
    "--enter": (None, False),
    "--hold": (parse_ms, TYPE_HOLD_MS),
    "--gap": (parse_ms, TYPE_GAP_MS),
}
MOUSE_OPTIONS = {
    "--abs": (None, False),
    "--hold": (parse_ms, MOUSE_HOLD_MS),
    "--gap": (parse_ms, MOUSE_GAP_MS),
}
JOY_OPTIONS = {
    "--hold": (parse_ms, JOY_HOLD_MS),
    "--gap": (parse_ms, JOY_GAP_MS),
}
MOUSE_BUTTONS = {"left": 0, "right": 1, "middle": 2}
JOY_SWITCHES = {"up": 0, "down": 1, "left": 2, "right": 3, "fire": 4, "fire2": 5}


def split_options(tokens, spec):
    """Reads a command's options from the front of tokens: (options, rest).

    spec maps each option to (converter, default); None makes it a flag. The
    separator main() puts ahead of the tokens is dropped; -- ends the options.
    """
    options = {name: default for name, (_, default) in spec.items()}
    options["help"] = False
    tokens = list(tokens)
    if tokens[:1] == ["--"]:
        tokens = tokens[1:]
    while tokens and tokens[0] != "--":
        token = tokens[0]
        if token in ("-h", "--help"):
            options["help"] = True
            tokens = tokens[1:]
            continue
        name, eq, attached = token.partition("=")
        if name not in spec:
            break
        converter, _ = spec[name]
        tokens = tokens[1:]
        if converter is None:
            if eq:
                raise ToolError("%s takes no value." % name, EXIT_FAILED)
            options[name] = True
            continue
        if not eq:
            if not tokens:
                raise ToolError("%s needs a value." % name, EXIT_FAILED)
            attached = tokens[0]
            tokens = tokens[1:]
        options[name] = converter(attached)
    if tokens[:1] == ["--"]:
        tokens = tokens[1:]
    return options, tokens


def is_number(text):
    """Whether text is one or more ASCII digits."""
    return bool(text) and all("0" <= char <= "9" for char in text)


def is_integer(text):
    """Whether text is an integer with an optional leading -."""
    return is_number(text[1:] if text.startswith("-") else text)


def split_ms(part, what):
    """(name, hold in ms or None) of a name that may end in :MS."""
    prefix, colon, tail = part.rpartition(":")
    if not colon:
        return part, None
    if not prefix or not is_number(tail):
        raise ToolError("bad %s '%s'" % (what, part), EXIT_FAILED)
    return prefix, int(tail)


def split_hold(part):
    """(key name, hold in ms or None) of a key name that may end in :MS."""
    if part.lower().startswith("amiga:") and part.count(":") == 1:
        return part, None
    return split_ms(part, "key spec")


def parse_key_name(text):
    """The HID usage a key name or amiga:NN stands for."""
    name = text.lower()
    if name.startswith("amiga:"):
        code = name[len("amiga:"):]
        if (not 1 <= len(code) <= 2 or
                any(char not in "0123456789abcdef" for char in code)):
            raise ToolError("bad Amiga key code '%s'" % text, EXIT_FAILED)
        usage = AMIGA_TO_USAGE.get(int(code, 16))
        if usage is None:
            raise ToolError("unknown Amiga key code '%s'" % text, EXIT_FAILED)
        return usage
    usage = KEY_BY_NAME.get(name)
    if usage is None:
        raise ToolError("unknown key '%s'" % text, EXIT_FAILED)
    return usage


def parse_key_token(token, default_hold):
    """(mode, usages, hold_ms) of one key token; mode is press, down or up."""
    if token[:1] == "+":
        mode, body = "down", token[1:]
    elif token[:1] == "-":
        mode, body = "up", token[1:]
    else:
        mode, body = "press", token
    if mode != "press" and body[:1] in ("+", "-"):
        raise ToolError("unknown key '%s'" % token, EXIT_FAILED)
    parts = body.split("+")
    if not body or any(not part for part in parts):
        raise ToolError("bad key spec '%s'" % token, EXIT_FAILED)
    name, hold = split_hold(parts[-1])
    if hold is not None and mode != "press":
        raise ToolError("a hold needs a press: '%s'" % token, EXIT_FAILED)
    usages = [parse_key_name(part) for part in parts[:-1]]
    usages.append(parse_key_name(name))
    return mode, usages, default_hold if hold is None else hold


def delay_events(events, after_ms, kind, code=0, x=0, y=0):
    """Appends an event after after_ms, carrying longer waits in WAIT events."""
    while after_ms > MAX_AFTER_MS:
        events.append((MAX_AFTER_MS, IN_WAIT, 0, 0, 0))
        after_ms -= MAX_AFTER_MS
    events.append((after_ms, kind, code, x, y))


def parse_key_specs(tokens, hold_ms, gap_ms):
    """The INPUT events of key's KEY tokens, checked before connecting."""
    events = []
    for index, token in enumerate(tokens):
        mode, usages, hold = parse_key_token(token, hold_ms)
        first = 0 if index == 0 else gap_ms
        if mode == "up":
            for at, usage in enumerate(reversed(usages)):
                delay_events(events, first if at == 0 else 0, IN_KEY_UP, usage)
            continue
        for at, usage in enumerate(usages):
            delay_events(events, first if at == 0 else 0, IN_KEY_DOWN, usage)
        if mode == "down":
            continue
        for at, usage in enumerate(reversed(usages)):
            delay_events(events, hold if at == 0 else 0, IN_KEY_UP, usage)
    return events


def unescape(text):
    """The text of type with \\n, \\t and \\\\ unescaped."""
    escapes = {"n": "\n", "t": "\t", "\\": "\\"}
    out, at = [], 0
    while at < len(text):
        if text[at] == "\\" and text[at + 1:at + 2] in escapes:
            out.append(escapes[text[at + 1]])
            at += 2
        else:
            out.append(text[at])
            at += 1
    return "".join(out)


def build_type_events(text, keymap, enter, hold_ms, gap_ms):
    """The INPUT events that type text, then Return when enter is true."""
    chars = KEYMAP_CHARS.get(keymap)
    if chars is None:
        raise ToolError("%r is not a keymap: give se or us." % keymap, EXIT_FAILED)
    events = []
    typed = text + ("\n" if enter else "")
    for index, char in enumerate(typed):
        found = chars.get(char)
        if found is None:
            raise ToolError("cannot type '%s' with the %s keymap" % (char, keymap),
                            EXIT_FAILED)
        usage, modifiers = found
        first = 0 if index == 0 else gap_ms
        for at, modifier in enumerate(modifiers):
            delay_events(events, first if at == 0 else 0, IN_KEY_DOWN, modifier)
        delay_events(events, 0 if modifiers else first, IN_KEY_DOWN, usage)
        delay_events(events, hold_ms, IN_KEY_UP, usage)
        for modifier in reversed(modifiers):
            delay_events(events, 0, IN_KEY_UP, modifier)
    return events


def clamped_part(value):
    """value as an INPUT event's signed 16-bit field can carry it."""
    return max(-MAX_INPUT_VALUE, min(MAX_INPUT_VALUE, value))


def add_move_events(events, after_ms, x, y):
    """Appends IN_MOVE events for a move, split into parts the wire carries."""
    while True:
        dx, dy = clamped_part(x), clamped_part(y)
        delay_events(events, after_ms, IN_MOVE, 0, dx, dy)
        x, y, after_ms = x - dx, y - dy, 0
        if not x and not y:
            return


def add_wheel_events(events, after_ms, notches):
    """Appends IN_WHEEL events for notches, split into parts the wire carries."""
    while True:
        part = clamped_part(notches)
        delay_events(events, after_ms, IN_WHEEL, 0, part, 0)
        notches, after_ms = notches - part, 0
        if not notches:
            return


def parse_two_numbers(text):
    """The pair of integers of "A,B", or None when text is not that."""
    first, comma, second = text.partition(",")
    if not comma or not is_integer(first) or not is_integer(second):
        return None
    return int(first), int(second)


def parse_mouse_action(token, hold_ms):
    """(kind, value, hold) of one mouse ACTION token."""
    lower = token.lower()
    prefix, colon, tail = lower.partition(":")
    if prefix == "wheel" and colon and is_integer(tail):
        return "wheel", int(tail), None
    pair = parse_two_numbers(tail) if colon else None
    if prefix == "move" and pair is not None:
        return "move", pair, None
    if prefix == "to" and pair is not None:
        if all(0 <= value <= MAX_INPUT_VALUE for value in pair):
            return "to", pair, None
        raise ToolError("to needs positions of 0 or more", EXIT_FAILED)
    mode, body = "click", lower
    if body[:1] == "+":
        mode, body = "down", body[1:]
    elif body[:1] == "-":
        mode, body = "up", body[1:]
    if body[:1] in ("+", "-"):
        raise ToolError("unknown mouse action '%s'" % token, EXIT_FAILED)
    name, hold = split_ms(body, "mouse action")
    if hold is not None and mode != "click":
        raise ToolError("a hold needs a click: '%s'" % token, EXIT_FAILED)
    hold = hold_ms if hold is None else hold
    if name == "double" and mode == "click":
        return "double", None, hold
    code = MOUSE_BUTTONS.get(name)
    if code is None:
        raise ToolError("unknown mouse action '%s'" % token, EXIT_FAILED)
    return mode, code, hold


def mouse_action_events(events, after_ms, token, hold_ms):
    """Appends the INPUT events of one mouse ACTION token, after after_ms."""
    kind, value, hold = parse_mouse_action(token, hold_ms)
    if kind == "move":
        add_move_events(events, after_ms, value[0], value[1])
    elif kind == "to":
        delay_events(events, after_ms, IN_MOVE_TO, 0, value[0], value[1])
    elif kind == "wheel":
        add_wheel_events(events, after_ms, value)
    elif kind == "double":
        delay_events(events, after_ms, IN_BUTTON_DOWN, 0)
        delay_events(events, hold, IN_BUTTON_UP, 0)
        delay_events(events, MOUSE_DOUBLE_MS, IN_BUTTON_DOWN, 0)
        delay_events(events, hold, IN_BUTTON_UP, 0)
    elif kind == "click":
        delay_events(events, after_ms, IN_BUTTON_DOWN, value)
        delay_events(events, hold, IN_BUTTON_UP, value)
    else:
        button_kind = IN_BUTTON_DOWN if kind == "down" else IN_BUTTON_UP
        delay_events(events, after_ms, button_kind, value)


def parse_mouse_specs(tokens, absolute, hold_ms, gap_ms):
    """The INPUT events of mouse's X Y and ACTION tokens, checked before connecting."""
    if not tokens:
        raise ToolError("mouse needs a move or an action", EXIT_FAILED)
    tokens = list(tokens)
    events = []
    if is_integer(tokens[0]):
        if len(tokens) < 2:
            raise ToolError("mouse needs both X and Y", EXIT_FAILED)
        if not is_integer(tokens[1]):
            raise ToolError("mouse Y '%s' is not a number" % tokens[1], EXIT_FAILED)
        x, y = int(tokens[0]), int(tokens[1])
        if absolute:
            if not (0 <= x <= MAX_INPUT_VALUE and 0 <= y <= MAX_INPUT_VALUE):
                raise ToolError("--abs needs positions of 0 or more", EXIT_FAILED)
            delay_events(events, 0, IN_MOVE_TO, 0, x, y)
        else:
            add_move_events(events, 0, x, y)
        tokens = tokens[2:]
    for token in tokens:
        mouse_action_events(events, gap_ms if events else 0, token, hold_ms)
    return events


def parse_joy_port(text):
    """The joystick port 1 or 2."""
    if text not in ("1", "2"):
        raise ToolError("the port is 1 or 2", EXIT_FAILED)
    return int(text)


def parse_joy_action(token, hold_ms):
    """(mode, switches, hold) of one joystick ACTION token."""
    mode, body = "press", token
    if token[:1] == "+":
        mode, body = "down", token[1:]
    elif token[:1] == "-":
        mode, body = "up", token[1:]
    if body[:1] in ("+", "-"):
        raise ToolError("unknown joystick action '%s'" % token, EXIT_FAILED)
    if mode == "press" and body.lower() in ("release", "unplug"):
        return body.lower(), [], None
    parts = body.split("+")
    if not body or any(not part for part in parts):
        raise ToolError("unknown joystick action '%s'" % token, EXIT_FAILED)
    name, hold = split_ms(parts[-1], "joystick action")
    if hold is not None and mode != "press":
        raise ToolError("a hold needs a press: '%s'" % token, EXIT_FAILED)
    switches = []
    for part in parts[:-1] + [name]:
        switch = JOY_SWITCHES.get(part.lower())
        if switch is None:
            raise ToolError("unknown joystick action '%s'" % part, EXIT_FAILED)
        switches.append(switch)
    return mode, switches, hold_ms if hold is None else hold


def parse_joy_specs(port, tokens, hold_ms, gap_ms):
    """The INPUT events of joy's ACTION tokens, checked before connecting."""
    if not tokens:
        raise ToolError("joy needs an action", EXIT_FAILED)
    events = []
    for index, token in enumerate(tokens):
        mode, switches, hold = parse_joy_action(token, hold_ms)
        first = 0 if index == 0 else gap_ms
        if mode == "unplug":
            if port != 1:
                raise ToolError("only port 1 can be unplugged", EXIT_FAILED)
            delay_events(events, first, IN_UNPLUG, 1)
        elif mode == "release":
            for at, switch in enumerate(sorted(JOY_SWITCHES.values())):
                delay_events(events, first if at == 0 else 0, IN_STICK_UP,
                             (port << 4) | switch)
        elif mode == "up":
            for at, switch in enumerate(reversed(switches)):
                delay_events(events, first if at == 0 else 0, IN_STICK_UP,
                             (port << 4) | switch)
        else:
            for at, switch in enumerate(switches):
                delay_events(events, first if at == 0 else 0, IN_STICK_DOWN,
                             (port << 4) | switch)
            if mode == "press":
                for at, switch in enumerate(reversed(switches)):
                    delay_events(events, hold if at == 0 else 0, IN_STICK_UP,
                                 (port << 4) | switch)
    return events


def send_input(link, events, timeout):
    """Sends events over INPUT; each message waits for its DONE."""
    if link.welcome[1] < INPUT_VERSION:
        raise ToolError("Hombre's kernel takes no input over the link: boot a newer one.",
                        EXIT_FAILED)
    for at in range(0, len(events), MAX_INPUT_EVENTS):
        chunk = events[at:at + MAX_INPUT_EVENTS]
        packed = b"".join(struct.pack("<HBBhh", *event) for event in chunk)
        link.send(bytes([INPUT]) + packed)
        wait = sum(event[0] for event in chunk) / 1000.0 + timeout
        reply = link.wait({DONE, FAILED}, wait)
        if reply[0] == FAILED:
            failed, text = parse_failed(reply)
            if failed != INPUT:
                raise LinkClosed("a FAILED for 0x%02x" % failed)
            if text == b"busy":
                raise ToolError("busy", EXIT_BUSY)
            raise ToolError(text.decode("latin-1"), EXIT_FAILED)
        done, played = parse_done(reply)
        if done != INPUT:
            raise LinkClosed("a DONE for 0x%02x" % done)
        if played != len(chunk):
            raise LinkClosed("Hombre played %d of %d input events" % (played, len(chunk)))


def sleep_seconds(seconds):
    """Sleeps on the PC, separate from time.sleep so tests can replace it."""
    time.sleep(seconds)


def ping_once(link, timeout):
    """Sends a PING and waits for a PONG."""
    token = int.from_bytes(os.urandom(4), "little")
    link.send(struct.pack("<BI", PING, token))
    link.wait({PONG}, timeout)


def wait_step(link, seconds, timeout):
    """Sleeps on the PC, pinging Hombre between slices so its idle timeout stays off."""
    left = seconds
    while left > 0:
        part = min(left, PING_SECONDS)
        sleep_seconds(part)
        left -= part
        if left > 0:
            ping_once(link, timeout)


def parse_wait_seconds(text):
    """The non-negative decimal seconds of wait."""
    if WAIT_NUMBER.fullmatch(text):
        return float(text)
    if text.startswith("-") and WAIT_NUMBER.fullmatch(text[1:]):
        raise ToolError("%r is not a number of seconds: give zero or more." % text,
                        EXIT_FAILED)
    raise ToolError("%r is not a number of seconds." % text, EXIT_FAILED)


def script_line_words(line):
    """The words of one script line: ';' separate, '#' comments, shell quoting."""
    lex = shlex.shlex(line, posix=True, punctuation_chars=";")
    lex.whitespace_split = True
    lex.commenters = "#"
    return list(lex)


def script_commands(text):
    """(line number, words) of each command in a script's text."""
    commands = []
    for number, line in enumerate(text.splitlines(), 1):
        try:
            words = script_line_words(line)
        except ValueError as error:
            raise ToolError("line %d: %s" % (number, error), EXIT_FAILED) from error
        command = []
        for word in words + [";"]:
            separator = word and all(char == ";" for char in word)
            if not separator:
                command.append(word)
            elif command:
                commands.append((number, command))
                command = []
    return commands


def script_options(tokens, spec):
    """split_options for a script command, with the separator main() puts there."""
    options, rest = split_options(["--"] + tokens, spec)
    if options["help"]:
        token = next((word for word in tokens if word in ("-h", "--help")), "--help")
        raise ToolError("%s is not a script command" % token, EXIT_FAILED)
    return options, rest


def parse_script_command(words):
    """The effect of one script command: ("input", events) or ("wait", seconds)."""
    name, tokens = words[0], words[1:]
    if name == "key":
        options, specs = script_options(tokens, KEY_OPTIONS)
        if options["--list"]:
            raise ToolError("--list is not a script command", EXIT_FAILED)
        if not specs:
            raise ToolError("key needs a key", EXIT_FAILED)
        return "input", parse_key_specs(specs, options["--hold"], options["--gap"])
    if name == "type":
        options, text_words = script_options(tokens, TYPE_OPTIONS)
        text = unescape(" ".join(text_words))
        if not text and not options["--enter"]:
            raise ToolError("type needs text", EXIT_FAILED)
        return "input", build_type_events(text, options["--keymap"],
                                          options["--enter"], options["--hold"],
                                          options["--gap"])
    if name == "mouse":
        options, actions = script_options(tokens, MOUSE_OPTIONS)
        return "input", parse_mouse_specs(actions, options["--abs"],
                                          options["--hold"], options["--gap"])
    if name == "joy":
        options, actions = script_options(tokens, JOY_OPTIONS)
        if not actions:
            raise ToolError("the port is 1 or 2", EXIT_FAILED)
        return "input", parse_joy_specs(parse_joy_port(actions[0]), actions[1:],
                                        options["--hold"], options["--gap"])
    if name == "wait":
        if len(tokens) != 1:
            raise ToolError("wait needs one number of seconds", EXIT_FAILED)
        return "wait", parse_wait_seconds(tokens[0])
    if name == "release":
        if tokens:
            raise ToolError("release takes no arguments", EXIT_FAILED)
        return "input", [(0, IN_RELEASE, 0, 0, 0)]
    raise ToolError("unknown command '%s'" % name, EXIT_FAILED)


def parse_script(text):
    """The commands of a script: (line, ("input", events) or ("wait", seconds))."""
    commands = []
    for line, words in script_commands(text):
        try:
            commands.append((line, parse_script_command(words)))
        except ToolError as error:
            raise ToolError("line %d: %s" % (line, error), error.code) from error
    if not commands:
        raise ToolError("the script is empty", EXIT_FAILED)
    return commands


def read_script(args):
    """The script's text from -e, from FILE, or from stdin for - or no FILE."""
    if args.eval is not None and args.file is not None:
        raise ToolError("Give -e TEXT or a FILE, not both.", EXIT_FAILED)
    if args.eval is not None:
        return args.eval
    if args.file is None or args.file == "-":
        return sys.stdin.read()
    try:
        return Path(args.file).read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as error:
        raise ToolError("cannot read %s: %s" % (
            args.file, getattr(error, "strerror", None) or error), EXIT_FAILED) from error


def print_key_list():
    """Prints the key names, HID usages and Amiga raw codes, a key per line."""
    for names, hid, amiga in KEYS:
        code = "-" if amiga is None else "%02x" % amiga
        print("%s  0x%02x  %s" % (", ".join(names), hid, code))


def cmd_key(args, config):
    try:
        options, specs = split_options(args.tokens, KEY_OPTIONS)
        if options["help"]:
            print(args.help_text, end="")
            return EXIT_OK
        if options["--list"]:
            print_key_list()
            return EXIT_OK
        if not specs:
            raise ToolError("key needs a key", EXIT_FAILED)
        events = parse_key_specs(specs, options["--hold"], options["--gap"])
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code

    def action(link):
        send_input(link, events, args.timeout)
        return EXIT_OK
    return with_link(args, config, action)


def cmd_type(args, config):
    try:
        options, words = split_options(args.tokens, TYPE_OPTIONS)
        if options["help"]:
            print(args.help_text, end="")
            return EXIT_OK
        text = unescape(" ".join(words))
        if not text and not options["--enter"]:
            raise ToolError("type needs text", EXIT_FAILED)
        events = build_type_events(text, options["--keymap"], options["--enter"],
                                   options["--hold"], options["--gap"])
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code

    def action(link):
        send_input(link, events, args.timeout)
        return EXIT_OK
    return with_link(args, config, action)


def cmd_mouse(args, config):
    try:
        options, tokens = split_options(args.tokens, MOUSE_OPTIONS)
        if options["help"]:
            print(args.help_text, end="")
            return EXIT_OK
        events = parse_mouse_specs(tokens, options["--abs"], options["--hold"],
                                   options["--gap"])
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code

    def action(link):
        send_input(link, events, args.timeout)
        return EXIT_OK
    return with_link(args, config, action)


def cmd_joy(args, config):
    try:
        options, words = split_options(args.tokens, JOY_OPTIONS)
        if options["help"]:
            print(args.help_text, end="")
            return EXIT_OK
        if not words:
            raise ToolError("the port is 1 or 2", EXIT_FAILED)
        events = parse_joy_specs(parse_joy_port(words[0]), words[1:],
                                 options["--hold"], options["--gap"])
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code

    def action(link):
        send_input(link, events, args.timeout)
        return EXIT_OK
    return with_link(args, config, action)


def cmd_script(args, config):
    try:
        commands = parse_script(read_script(args))
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code

    def action(link):
        for line, (kind, value) in commands:
            try:
                if kind == "wait":
                    wait_step(link, value, args.timeout)
                else:
                    send_input(link, value, args.timeout)
            except ToolError as error:
                raise ToolError("line %d: %s" % (line, error), error.code) from error
            except LinkClosed as error:
                raise ToolError("line %d: %s" % (line, error), EXIT_PROTOCOL) from error
            except OSError as error:
                raise ToolError("line %d: %s" % (line, error), EXIT_CONNECT) from error
        return EXIT_OK
    return with_link(args, config, action)


def decode_rows(data, width, height):
    """Packed pixels from encoding 1 "rows" data, in the framebuffer's byte order."""
    row_size = 4 * width
    rows = []
    at = 0
    for _ in range(height):
        if at >= len(data):
            raise LinkClosed("a malformed picture")
        tag = data[at]
        at += 1
        if tag == 0x00:
            end = at + row_size
            if end > len(data):
                raise LinkClosed("a malformed picture")
            rows.append(data[at:end])
            at = end
        elif tag == 0x01:
            if not rows:
                raise LinkClosed("a malformed picture")
            rows.append(rows[-1])
        elif tag == 0x02:
            row = bytearray()
            while len(row) < row_size:
                if at + 2 > len(data):
                    raise LinkClosed("a malformed picture")
                header = struct.unpack_from("<H", data, at)[0]
                at += 2
                repeat = header & 0x8000
                count = (header & 0x7FFF) + 1 if repeat else header + 1
                run = 4 if repeat else 4 * count
                if len(row) + 4 * count > row_size or at + run > len(data):
                    raise LinkClosed("a malformed picture")
                pixels = data[at:at + run]
                row += pixels * count if repeat else pixels
                at += run
            rows.append(row)
        else:
            raise LinkClosed("a malformed picture")
    if at != len(data):
        raise LinkClosed("a malformed picture")
    return b"".join(rows)


def to_rgb(raw, fmt):
    """24-bit RGB from packed framebuffer pixels: 0 is BGRX, 1 is RGBX."""
    rgb = bytearray(len(raw) // 4 * 3)
    if fmt == 0:
        rgb[0::3] = raw[2::4]
        rgb[1::3] = raw[1::4]
        rgb[2::3] = raw[0::4]
    else:
        rgb[0::3] = raw[0::4]
        rgb[1::3] = raw[1::4]
        rgb[2::3] = raw[2::4]
    return rgb


def png_bytes(width, height, rgb):
    """A 24-bit PNG with filter 0 on every row."""
    def chunk(kind, body):
        return (struct.pack(">I", len(body)) + kind + body +
                struct.pack(">I", zlib.crc32(kind + body)))

    stride = width * 3
    rows = b"".join(b"\x00" + rgb[at:at + stride] for at in range(0, len(rgb), stride))
    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def default_shot_path(now):
    """The first default name for a picture taken at `now` that is not taken."""
    name = "hombre-shot-" + time.strftime("%Y%m%d-%H%M%S", now)
    suffix = 1
    path = Path(name + ".png")
    while path.exists():
        suffix += 1
        path = Path("%s-%d.png" % (name, suffix))
    return path


def next_shot_path(path):
    """The default name after `path`: -2, -3, ... before .png."""
    match = SHOT_NAME.match(path.name)
    stem, suffix = match.group(1), int(match.group(2) or 1)
    return path.with_name("%s-%d.png" % (stem, suffix + 1))


def write_shot_file(path, data, explicit):
    """Writes the picture; an explicit FILE is overwritten, a default name must be new.

    A default name is made with O_EXCL, so two runs of the tool never write
    one file; when another run took the name first, the next suffix is tried.
    Returns the path written.
    """
    if explicit:
        # Written beside the name and moved over it, so a full disk leaves
        # an older file of that name as it was.
        part = path + ".part"
        try:
            with open(part, "wb") as f:
                f.write(data)
            os.replace(part, path)
        except OSError as error:
            try:
                os.unlink(part)
            except OSError:
                pass
            raise ToolError("cannot write %s: %s" % (path, error.strerror or error),
                            EXIT_FAILED) from error
        return path
    while True:
        try:
            fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | O_BINARY, 0o666)
            break
        except FileExistsError:
            path = next_shot_path(path)
        except OSError as error:
            raise ToolError("cannot write %s: %s" % (path, error.strerror or error),
                            EXIT_FAILED) from error
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(data)
    except OSError as error:
        try:
            os.unlink(path)
        except OSError:
            pass
        raise ToolError("cannot write %s: %s" % (path, error.strerror or error),
                        EXIT_FAILED) from error
    return path


def shot(link, path, timeout, now=None):
    """Saves what Hombre's display shows as a PNG; returns EXIT_OK."""
    # Sends one small request and only reads afterwards; every read goes
    # through link.wait(), which sets its own socket timeout slice by slice,
    # so no settimeout is needed here. A bulk send after wait() must set its
    # own timeout (see put_file); do not add one here.
    if link.welcome[1] < SHOT_VERSION:
        raise ToolError("This Hombre's kernel does not know shot: start a newer one "
                        "(boot or install).", EXIT_PROTOCOL)
    plain = request(link, bytes([SHOT]), {SHOT_BEGIN}, SHOT, max(timeout, SHOT_SECONDS))
    width, height, fmt, _, size, capture_us = parse_shot_begin(plain)
    started = time.monotonic()
    data = bytearray()
    while True:
        reply = link.wait({SHOT_DATA, DONE}, SHOT_SECONDS)
        if reply[0] == SHOT_DATA:
            if len(reply) == 1:
                raise LinkClosed("an empty SHOT_DATA")
            data += reply[1:]
            if len(data) > size:
                raise LinkClosed("more picture data than SHOT_BEGIN said")
            continue
        done_type, value = parse_done(reply)
        if done_type != SHOT or value != size:
            raise LinkClosed("a DONE of %d for 0x%02x" % (value, done_type))
        if len(data) != size:
            raise LinkClosed("the picture stopped after %d of %d bytes" %
                             (len(data), size))
        break
    elapsed = time.monotonic() - started
    raw = decode_rows(bytes(data), width, height)
    png = png_bytes(width, height, to_rgb(raw, fmt))
    explicit = path is not None
    if not explicit:
        path = default_shot_path(time.localtime() if now is None else now)
    saved = write_shot_file(path, png, explicit)
    print("Saved %dx%d to %s: read in %d ms, %d bytes in %.1f s." %
          (width, height, saved, capture_us // 1000, size, elapsed))
    return EXIT_OK


def cmd_put(args, config):
    def action(link):
        put_file(link, args.local, args.remote, args.timeout)
        return EXIT_OK
    return with_link(args, config, action)


def cmd_run(args, config):
    def action(link):
        return run_program(link, args.program, args.args, args.timeout)
    return with_link(args, config, action)


def cmd_insert(args, config):
    # A wrong drive or file fails here, before Hombre is asked anything.
    kind = None
    try:
        data = local_bytes(args.image)
        kind = archive_kind(data)
        if kind is not None:
            if args.drive is not None:
                raise ToolError("an archive mounts as the lowest free LH<n> or LZ<n>",
                                EXIT_FAILED)
        else:
            drive = parse_drive(args.drive if args.drive is not None else "DF0")
            check_disk_size(args.image, data)
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code

    def action(link):
        if kind is not None:
            mount_archive(link, args.image, data, args.timeout)
        else:
            insert_disk(link, data, drive, Path(args.image).name, args.timeout)
        return EXIT_OK
    return with_link(args, config, action)


def cmd_eject(args, config):
    device = parse_archive_device(args.drive)
    if device is None:
        try:
            drive = parse_drive(args.drive)
        except ToolError as error:
            print(error, file=sys.stderr)
            return error.code

    def action(link):
        if device is not None:
            unmount_archive(link, device, args.timeout)
        else:
            eject_disk(link, drive, args.timeout)
        return EXIT_OK
    return with_link(args, config, action)


def cmd_install(args, config):
    try:
        data = kernel_image(args.kernel)
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code

    def action(link):
        send_kernel(link, data, args.timeout)
        written = save_slot(link, 1, args.timeout)
        if written != len(data):
            raise LinkClosed("Hombre saved %d bytes of %d" % (written, len(data)))
        print("Installed; reboot to start it.")
        return EXIT_OK
    return with_link(args, config, action)


def cmd_save(args, config):
    def action(link):
        if args.clear:
            save_slot(link, 2, args.timeout)
            print("Cleared HOMBRE.KRN: Hombre starts KERNEL.ELF.")
        else:
            written = save_slot(link, 0, args.timeout)
            print("Saved the running kernel to HOMBRE.KRN, %d bytes." % written)
        return EXIT_OK
    return with_link(args, config, action)


def cmd_boot(args, config):
    try:
        data = kernel_image(args.kernel)
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code

    def action(link):
        send_kernel(link, data, args.timeout)
        start_kernel(link)
        return EXIT_OK
    code = with_link(args, config, action)
    if code != EXIT_OK:
        return code
    print("Starting the new kernel.")
    try:
        crc = running_kernel(args, config, BOOT_SECONDS)
    except ToolError as error:
        print(error, file=sys.stderr)
        return error.code
    if crc != zlib.crc32(data):
        print("Hombre came back with another kernel (the restart failed and it reset).",
              file=sys.stderr)
        return EXIT_FAILED
    print("Running the new kernel.")
    return EXIT_OK


def cmd_reboot(args, config):
    def action(link):
        reboot(link, args.reset, args.timeout)
        print("Restarting.")
        return EXIT_OK
    return with_link(args, config, action)


def cmd_log(args, config):
    def action(link):
        return log_stream(link, args.follow, args.timeout)
    return with_link(args, config, action)


def cmd_shot(args, config):
    def action(link):
        return shot(link, args.file, args.timeout)
    return with_link(args, config, action)


def cmd_ping(args, config):
    host = chosen_host(args, config)
    if host is None:
        print("No paired Hombre matches: run pair first.", file=sys.stderr)
        return EXIT_PROTOCOL
    try:
        link = Link.connect(host.addr, host.port, config.key(), args.timeout)
    except LinkClosed as error:
        print(error, file=sys.stderr)
        return EXIT_PROTOCOL
    except OSError as error:
        print(error, file=sys.stderr)
        return EXIT_CONNECT
    try:
        if link.remote_static != host.pub:
            print("Hombre's key changed: run pair again if that is expected.", file=sys.stderr)
            return EXIT_PROTOCOL
        first = link.recv()
        if first[0] == REFUSED:
            print("Hombre does not know this PC: run pair again.", file=sys.stderr)
            return EXIT_FAILED
        mode, _, kernel_bytes, kernel_crc, name, commit = parse_welcome(first)
        if mode != 0:
            print("Hombre is pairing, not ready.", file=sys.stderr)
            return EXIT_PROTOCOL
        token = int.from_bytes(os.urandom(4), "little")
        started = time.monotonic()
        link.send(struct.pack("<BI", PING, token))
        reply = link.wait({PONG}, args.timeout, token)
        elapsed = time.monotonic() - started
        if reply != struct.pack("<BI", PONG, token):
            print("The ping got a wrong answer.", file=sys.stderr)
            return EXIT_PROTOCOL
        print(ping_line(name, kernel_bytes, kernel_crc, commit, elapsed))
        return EXIT_OK
    except LinkClosed as error:
        print(error, file=sys.stderr)
        return EXIT_PROTOCOL
    except OSError as error:
        print(error, file=sys.stderr)
        return EXIT_CONNECT
    finally:
        link.close()


def cmd_pair(args, config):
    address = pair_address(args, config)
    if address is None:
        print("Give the address of the Hombre to pair with.", file=sys.stderr)
        return EXIT_PROTOCOL
    addr, port = address
    try:
        link = Link.connect(addr, port, config.key(), args.timeout)
    except LinkClosed as error:
        print(error, file=sys.stderr)
        return EXIT_PROTOCOL
    except OSError as error:
        print(error, file=sys.stderr)
        return EXIT_CONNECT
    try:
        first = link.recv()
        if first[0] == REFUSED:
            print("Pairing is not open: on Hombre press F12, open the Network tab, d, "
                  "then p.", file=sys.stderr)
            return EXIT_PROTOCOL
        mode = parse_welcome(first)[0]
        if mode == 0:
            if not any(h.pub == link.remote_static for h in config.hosts()):
                print("Hombre knows this PC but this PC has no entry for it: remove the PC "
                      "on Hombre, then pair again.", file=sys.stderr)
                return EXIT_FAILED
            print("Already paired.")
            return EXIT_OK
        if mode != 1:
            print("Hombre sent an unknown welcome.", file=sys.stderr)
            return EXIT_PROTOCOL
        n_i = os.urandom(32)
        name = clean_name(args.name if args.name is not None else socket.gethostname())
        commitment = pair_commit(link.h, n_i)
        link.send(bytes([PAIR_COMMIT]) + commitment + bytes([len(name)]) + name.encode("ascii"))
        nonce = link.recv()
        if len(nonce) != 1 + 32 or nonce[0] != PAIR_NONCE:
            print("Hombre sent no pairing nonce.", file=sys.stderr)
            return EXIT_PROTOCOL
        code = pair_code(link.h, n_i, nonce[1:])
        link.send(bytes([PAIR_REVEAL]) + n_i)
        print("Code: %s" % format_code(code), flush=True)
        print("Hombre: %s" % format_fingerprint(fingerprint(link.remote_static)), flush=True)
        if not args.yes:
            try:
                answer = input("Same code on Hombre? [y/N] ")
            except EOFError:
                answer = ""
            if answer.strip().lower() not in ("y", "yes"):
                print("Not paired.", file=sys.stderr)
                return EXIT_FAILED
        link.sock.settimeout(PAIR_ANSWER_SECONDS)
        result = link.recv()
        if result == bytes([PAIR_RESULT, 1]):
            store_host(config, link.remote_static, addr, port, args.host_name or "hombre")
            print("Paired.")
            return EXIT_OK
        if result == bytes([PAIR_RESULT, 0]):
            print("Pairing was refused.", file=sys.stderr)
            return EXIT_FAILED
        print("Hombre sent no pairing result.", file=sys.stderr)
        return EXIT_PROTOCOL
    except LinkClosed as error:
        print(error, file=sys.stderr)
        return EXIT_PROTOCOL
    except OSError as error:
        print(error, file=sys.stderr)
        return EXIT_CONNECT
    finally:
        link.close()


def insert_separator(argv):
    """argv with -- after a token command's name, so -shift stays a token."""
    argv = list(argv)
    at = 0
    while at < len(argv):
        arg = argv[at]
        if arg in ("--config", "--host", "--timeout"):
            at += 2
            continue
        if arg.startswith(("--config=", "--host=", "--timeout=")):
            at += 1
            continue
        if arg in TOKEN_COMMANDS:
            argv.insert(at + 1, "--")
        break
    return argv


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="replace")
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", help="the directory of the key and hosts")
    parser.add_argument("--host", metavar="NAME|ADDR[:PORT]",
                        help="the paired Hombre to talk to")
    parser.add_argument("--timeout", type=float, default=10.0, help="seconds to wait")
    commands = parser.add_subparsers(dest="command", required=True)
    pair = commands.add_parser("pair", help="pair with a Hombre")
    pair.add_argument("address", metavar="ADDR[:PORT]", nargs="?")
    pair.add_argument("--name", help="this PC's name on Hombre")
    pair.add_argument("--host-name", help="Hombre's name in the host file")
    pair.add_argument("--yes", action="store_true", help="skip the code question")
    commands.add_parser("ping", help="check that a paired Hombre answers")
    put = commands.add_parser("put", help="send a file to Hombre")
    put.add_argument("local", metavar="LOCAL")
    put.add_argument("remote", metavar="REMOTE", nargs="?",
                     help="where Hombre writes it (RAM:<name> by default)")
    run = commands.add_parser("run", help="run a program on Hombre")
    run.add_argument("program", metavar="PROGRAM",
                     help="a local file to send and run, or a path on Hombre")
    run.add_argument("args", metavar="ARGS", nargs=argparse.REMAINDER,
                     help="arguments for the program")
    insert = commands.add_parser(
        "insert", help="put a floppy image in a drive or mount an archive",
        description="Sends a floppy image (ADF, or an ADZ or DMS archive) and puts "
                    "it in the drive, replacing the disk there. Hombre keeps the image "
                    "in memory only: nothing is written to its disks or boot stick. At "
                    "the sad disk a bootable disk in DF0: boots. An LHA or LZX archive "
                    "instead mounts as the lowest free LH<n> or LZ<n>, and takes no "
                    "drive. Exit codes: 0 inserted or mounted, 4 not a disk image or "
                    "not an archive, 5 busy, 1 other failures.")
    insert.add_argument("image", metavar="IMAGE",
                        help="the ADF, ADZ, DMS, LHA or LZX file "
                             "(disk images at most 4 MiB)")
    insert.add_argument("drive", metavar="DRIVE", nargs="?",
                        help="0 to 3 or DF0: to DF3: (DF0: by default, "
                             "not with an archive)")
    eject = commands.add_parser(
        "eject", help="take the disk out of a drive or unmount an archive",
        description="Takes the disk out of the drive, or unmounts an archive volume "
                    "such as LH0 or LZ1. Exit codes: 0 ejected, 5 drive busy or files "
                    "or locks still open, 1 other failures.")
    eject.add_argument("drive", metavar="DRIVE", nargs="?", default="DF0",
                       help="0 to 3 or DF0: to DF3:, or an archive volume LH<n> or "
                            "LZ<n> (DF0: by default)")
    log = commands.add_parser("log", help="show Hombre's log")
    log.add_argument("-f", "--follow", action="store_true", help="keep following it")
    shot_command = commands.add_parser(
        "shot", help="save what Hombre's screen shows as a PNG",
        description="Saves the whole display as it is shown right now, at its full "
                    "resolution, with the pointer and a System screen if one is open, as "
                    "a 24-bit PNG on this PC. It works at any time: at the sad disk, in "
                    "the F12 monitor, under a running program or demo, and on a stopped "
                    "machine's STOPPED screen while the link is up. Nothing changes on "
                    "Hombre: the sad disk does not start the system. Without FILE the "
                    "picture goes to hombre-shot-YYYYMMDD-HHMMSS.png in the current "
                    "directory. Reading video memory is slow on some PCs (the tool "
                    "prints how long it took), and a picture that moves while it is "
                    "read can show bands from two frames. Exit codes: 0 saved, 1 Hombre "
                    "refused (no display, out of memory, busy) or the file cannot be "
                    "written, 2 cannot connect, 3 the kernel is too old to know shot or "
                    "sent a malformed picture.")
    shot_command.add_argument("file", metavar="FILE.png", nargs="?")
    install = commands.add_parser(
        "install", help="write a kernel to Hombre's boot stick",
        description="Sends a kernel, which Hombre checks as a loader would, and writes "
                    "it to HOMBRE.KRN on the boot stick, which both loaders start in "
                    "place of KERNEL.ELF from the next boot on. KERNEL.ELF is left "
                    "alone: holding Shift, or pressing a key while the loader offers it, "
                    "starts it. A write that is cut part way leaves KERNEL.ELF, or the "
                    "kernel HOMBRE.KRN held before, in charge.")
    install.add_argument("kernel", metavar="KERNEL.ELF")
    save = commands.add_parser(
        "save", help="keep the running kernel on Hombre's boot stick",
        description="Writes the kernel Hombre runs to HOMBRE.KRN, so it starts from the "
                    "next boot on. With --clear, HOMBRE.KRN is cleared and the loaders "
                    "start KERNEL.ELF again.")
    save.add_argument("--clear", action="store_true", help="clear HOMBRE.KRN instead")
    boot = commands.add_parser(
        "boot", help="start a kernel on Hombre without writing it",
        description="Sends a kernel, which Hombre checks as a loader would, and "
                    "restarts into it, keeping the disks in the floppy drives. Nothing "
                    "is written to the boot stick: the next reset starts the kernel "
                    "there again, unless save keeps this one. Waits until Hombre "
                    "answers again and says whether it runs the new kernel.")
    boot.add_argument("kernel", metavar="KERNEL.ELF")
    reboot_command = commands.add_parser(
        "reboot", help="restart Hombre",
        description="Restarts Hombre as the monitor's Reboot does, keeping the floppy "
                    "disks, or with --reset by a machine reset, which starts the "
                    "loader and so the kernel on the boot stick.")
    reboot_command.add_argument("--reset", action="store_true",
                                help="reset the machine instead")
    key_parser = commands.add_parser(
        "key", help="press keys on Hombre's keyboard",
        description="Presses keys on Hombre as if its own keyboard did. KEY is a key "
                    "name (press, hold, release), MOD+...+NAME (press in order, hold, "
                    "release in reverse), +NAME (down), -NAME (up), NAME:MS (hold MS "
                    "milliseconds) or amiga:NN (the PC key whose Amiga raw code is NN, "
                    "in hex). Names are case-insensitive; key --list shows them with "
                    "their HID usages and Amiga raw codes. Defaults: hold 50 ms, gap "
                    "30 ms. Needs a kernel of version 2 or newer. Exit codes: 0 played, "
                    "1 refused or bad key, 5 busy, 2 connect, 3 protocol.")
    key_parser.add_argument("--hold", metavar="MS", type=int, default=KEY_HOLD_MS,
                            help="how long to hold each key (50 ms)")
    key_parser.add_argument("--gap", metavar="MS", type=int, default=KEY_GAP_MS,
                            help="how long to wait between keys (30 ms)")
    key_parser.add_argument("--list", action="store_true",
                            help="list the key names, HID usages and Amiga raw codes")
    key_parser.add_argument("tokens", metavar="KEY", nargs=argparse.REMAINDER,
                            help="the keys to press")
    type_parser = commands.add_parser(
        "type", help="type text on Hombre's keyboard",
        description="Types TEXT on Hombre as if its own keyboard did, one character "
                    "at a time. Words are joined with spaces; \\n, \\t and \\\\ in "
                    "the text are Return, Tab and a backslash. --enter presses Return "
                    "after the text. Keymap se (the default) types Latin-1 characters "
                    "of Hombre's Swedish layout; keymap us types the US layout's "
                    "printable ASCII characters. Defaults: hold 30 ms, gap 30 ms. "
                    "Needs a kernel of version 2 or newer. Exit codes: 0 played, 1 "
                    "refused, untypeable or bad text, 5 busy, 2 connect, 3 protocol.")
    type_parser.add_argument("--keymap", metavar="se|us", default="se",
                             help="the layout to type with: se or us (se by default)")
    type_parser.add_argument("--enter", action="store_true",
                             help="press Return after the text")
    type_parser.add_argument("--hold", metavar="MS", type=int, default=TYPE_HOLD_MS,
                             help="how long to hold each key (30 ms)")
    type_parser.add_argument("--gap", metavar="MS", type=int, default=TYPE_GAP_MS,
                             help="how long to wait between characters (30 ms)")
    type_parser.add_argument("tokens", metavar="TEXT", nargs=argparse.REMAINDER,
                             help="the text to type")
    mouse_parser = commands.add_parser(
        "mouse", help="move or click the mouse on Hombre",
        description="Moves the mouse and presses its buttons as if they were Hombre's "
                    "own. X Y move the pointer: without --abs they are a relative move "
                    "in mouse counts, and with --abs pixels on the screen the pointer "
                    "is on, where the pointer is first sent to the corner, then moved "
                    "by pixels. ACTION may be left, right or middle (a click), NAME:MS "
                    "(a click held MS milliseconds), double (two left clicks with 80 "
                    "ms between them), +NAME or -NAME (a button down or up only), "
                    "wheel:N (N notches, positive away from the user), move:DX,DY "
                    "(counts) or to:X,Y (pixels). Actions run in order after the move, "
                    "a gap apart. Defaults: hold 60 ms, gap 30 ms. Needs a kernel of "
                    "version 2 or newer. Exit codes: 0 played, 1 refused or bad "
                    "action, 5 busy, 2 connect, 3 protocol.")
    mouse_parser.add_argument("--abs", action="store_true",
                              help="X Y are pixels on the screen, not counts")
    mouse_parser.add_argument("--hold", metavar="MS", type=int, default=MOUSE_HOLD_MS,
                              help="how long a click holds a button (60 ms)")
    mouse_parser.add_argument("--gap", metavar="MS", type=int, default=MOUSE_GAP_MS,
                              help="how long to wait between parts (30 ms)")
    mouse_parser.add_argument("tokens", metavar="X Y [ACTION...]",
                              nargs=argparse.REMAINDER,
                              help="the move and the actions to play")
    joy_parser = commands.add_parser(
        "joy", help="press the switches of a joystick on Hombre",
        description="Plays the joystick in PORT (1 or 2). ACTION may be a switch, "
                    "switches joined with + (all down in order, hold, all up in "
                    "reverse), NAME:MS (hold MS milliseconds), +NAME or +NAME+NAME "
                    "(down only), -NAME or -NAME+NAME (up only, in reverse), release "
                    "(all six switches up) or unplug (port 1 only). Switches are up, "
                    "down, left, right, fire and fire2, and names are case-insensitive. "
                    "Port 1 shows on JOY0DAT from its first press until unplug or the "
                    "connection closes, with fire on CIA-A port A bit 6 and fire2 on "
                    "POTGOR bit 10; port 2 shows on JOY1DAT, with fire on CIA-A port A "
                    "bit 7 and fire2 on POTGOR bit 14. The switches reach a program "
                    "only while it has the chips. Defaults: "
                    "hold 100 ms, gap 60 ms. Needs a kernel of version 2 or newer. "
                    "Exit codes: 0 played, 1 refused or bad action, 5 busy, 2 connect, "
                    "3 protocol.")
    joy_parser.add_argument("--hold", metavar="MS", type=int, default=JOY_HOLD_MS,
                            help="how long to hold the switches (100 ms)")
    joy_parser.add_argument("--gap", metavar="MS", type=int, default=JOY_GAP_MS,
                            help="how long to wait between actions (60 ms)")
    joy_parser.add_argument("tokens", metavar="PORT [ACTION...]",
                            nargs=argparse.REMAINDER,
                            help="the port, then the actions to play")
    script_parser = commands.add_parser(
        "script", help="play a script of input commands on Hombre",
        description="Runs a script of input commands over one connection: key, type, "
                    "mouse and joy take the same arguments and options as the "
                    "commands, wait SECONDS sleeps on the PC (pinging Hombre so its "
                    "idle timeout does not fire), and release lets go of every key, "
                    "mouse button and joystick switch. Commands are separated by "
                    "newlines or ';'; '#' starts a comment, even inside a word, and "
                    "words are quoted as in a shell, so a backslash escape of type "
                    "needs single quotes: type 'echo hi\\n'. The whole script is checked before connecting, and a "
                    "failure names the line it happened on. Keys held with +NAME stay "
                    "down across lines until -NAME, release or the end of the script; "
                    "the connection then ends and the kernel lets go. With -e, TEXT "
                    "is the script; FILE '-' or no FILE reads standard input. Needs a "
                    "kernel of version 2 or newer. Exit codes: 0 played, 1 refused or "
                    "bad script, 5 busy, 2 connect, 3 protocol. Example: "
                    "devlink.py script -e 'key f12; wait 1; key f12'")
    script_parser.add_argument("-e", "--eval", metavar="TEXT",
                               help="run TEXT as the script")
    script_parser.add_argument("file", metavar="FILE", nargs="?",
                               help="the script to run ('-' for standard input)")
    token_parsers = {"key": key_parser, "type": type_parser,
                     "mouse": mouse_parser, "joy": joy_parser}
    argv = sys.argv[1:] if argv is None else list(argv)
    args = parser.parse_args(insert_separator(argv))
    if args.command in token_parsers:
        args.help_text = token_parsers[args.command].format_help()
    config = Config(args.config)
    try:
        return {"key": cmd_key, "type": cmd_type,
                "mouse": cmd_mouse, "joy": cmd_joy, "script": cmd_script,
                "pair": cmd_pair, "ping": cmd_ping, "put": cmd_put,
                "run": cmd_run, "insert": cmd_insert, "eject": cmd_eject,
                "log": cmd_log, "shot": cmd_shot, "install": cmd_install,
                "save": cmd_save, "reboot": cmd_reboot,
                "boot": cmd_boot}[args.command](args, config)
    except KeyboardInterrupt:
        print(file=sys.stderr)
        return 130


if __name__ == "__main__":
    sys.exit(main())
