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
"""
import argparse
import hashlib
import hmac
import os
import socket
import struct
import sys
import time

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

PORT = 6510
VERSION = 1
PROLOGUE = b"HOMBRE-DEVLINK/1"
MAX_PLAIN = 16384
MAX_FRAME = MAX_PLAIN + 16
MAX_NAME = 31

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
WELCOME = 0x80
PAIR_NONCE = 0x81
PAIR_RESULT = 0x82
REFUSED = 0x83
PONG = 0x84
DONE = 0x85
FAILED = 0x86
OUTPUT = 0x90
EXIT = 0x91
LOG_TEXT = 0x92
LOST = 0x93

EXIT_OK = 0
EXIT_FAILED = 1
EXIT_CONNECT = 2
EXIT_PROTOCOL = 3

PROTOCOL = b"Noise_XX_25519_ChaChaPoly_BLAKE2b"
HASHLEN = 64
COMMIT_DOMAIN = b"HOMBRE-PAIR-COMMIT"
CODE_DOMAIN = b"HOMBRE-PAIR-CODE"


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
        self.send_cipher = self.recv_cipher = None
        self.remote_static = self.h = None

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

    def read_frame(self):
        length = struct.unpack(">H", recv_exact(self.sock, 2))[0]
        if length == 0 or length > MAX_FRAME:
            raise LinkClosed("a frame of %d bytes" % length)
        return recv_exact(self.sock, length)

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
        return base
    home = os.path.expanduser("~")
    if sys.platform == "win32":
        return os.environ.get("APPDATA") or os.path.join(home, "AppData", "Roaming")
    if sys.platform == "darwin":
        return os.path.join(home, "Library", "Application Support")
    return os.path.join(home, ".config")


class Config:
    """The tool's key and its paired hosts, in one directory."""

    def __init__(self, directory=None):
        if directory is None:
            directory = os.path.join(config_base(), "hombre")
        self.dir = directory
        self.key_path = os.path.join(directory, "key")
        self.hosts_path = os.path.join(directory, "hosts")

    def key(self):
        """This PC's private key, made on first use and kept with mode 0600."""
        os.makedirs(self.dir, mode=0o700, exist_ok=True)
        try:
            fd = os.open(self.key_path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
        except FileExistsError:
            with open(self.key_path, encoding="ascii") as f:
                text = f.read().strip()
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
            with open(self.hosts_path, encoding="utf-8") as f:
                lines = f.read().splitlines()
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
        os.makedirs(self.dir, mode=0o700, exist_ok=True)
        temp = self.hosts_path + ".new"
        with open(temp, "w", encoding="utf-8") as f:
            f.writelines(host.line() for host in hosts)
        os.replace(temp, self.hosts_path)


def split_address(text):
    addr, _, port = text.partition(":")
    return addr, int(port) if port else PORT


def parse_welcome(plain):
    """(mode, version, kernel bytes, kernel CRC, name) of a WELCOME."""
    if len(plain) < 13 or plain[0] != WELCOME or len(plain) != 13 + plain[12]:
        raise LinkClosed("not a WELCOME")
    mode, version, kernel_bytes, kernel_crc = struct.unpack("<BHII", plain[1:12])
    return mode, version, kernel_bytes, kernel_crc, plain[13:].decode("ascii", "replace")


def cmd_ping(args, config):
    addr, port = split_address(args.host)
    known = [h for h in config.hosts() if h.addr == addr and h.port == port]
    if not known:
        print("No paired Hombre at %s:%d: run pair first." % (addr, port), file=sys.stderr)
        return EXIT_PROTOCOL
    try:
        link = Link.connect(addr, port, config.key(), args.timeout)
    except LinkClosed as error:
        print(error, file=sys.stderr)
        return EXIT_PROTOCOL
    except OSError as error:
        print(error, file=sys.stderr)
        return EXIT_CONNECT
    try:
        if link.remote_static != known[0].pub:
            print("Hombre's key changed: run pair again if that is expected.", file=sys.stderr)
            return EXIT_PROTOCOL
        first = link.recv()
        if first[0] == REFUSED:
            print("Hombre does not know this PC: run pair again.", file=sys.stderr)
            return EXIT_FAILED
        mode, _, kernel_bytes, kernel_crc, name = parse_welcome(first)
        if mode != 0:
            print("Hombre is pairing, not ready.", file=sys.stderr)
            return EXIT_PROTOCOL
        token = int.from_bytes(os.urandom(4), "little")
        started = time.monotonic()
        link.send(struct.pack("<BI", PING, token))
        reply = link.recv()
        elapsed = time.monotonic() - started
        if reply != struct.pack("<BI", PONG, token):
            print("The ping got a wrong answer.", file=sys.stderr)
            return EXIT_PROTOCOL
        print("%s: kernel %d bytes, crc %08x, %.1f ms" % (name, kernel_bytes, kernel_crc,
                                                          elapsed * 1000))
        return EXIT_OK
    except LinkClosed as error:
        print(error, file=sys.stderr)
        return EXIT_PROTOCOL
    except OSError as error:
        print(error, file=sys.stderr)
        return EXIT_CONNECT
    finally:
        link.close()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", help="the directory of the key and hosts")
    parser.add_argument("--timeout", type=float, default=10.0, help="seconds to wait")
    commands = parser.add_subparsers(dest="command", required=True)
    ping = commands.add_parser("ping", help="check that a paired Hombre answers")
    ping.add_argument("host", metavar="ADDR[:PORT]")
    args = parser.parse_args(argv)
    config = Config(args.config)
    return {"ping": cmd_ping}[args.command](args, config)


if __name__ == "__main__":
    sys.exit(main())
