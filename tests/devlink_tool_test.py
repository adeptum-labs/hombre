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
"""Tests of tools/devlink.py."""
import ast
import contextlib
import importlib.util
import io
import os
import re
import select
import socket
import stat
import struct
import sys
import tempfile
import threading
import time
import unittest
import zlib
from pathlib import Path
from unittest import mock

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tools", "devlink.py")
spec = importlib.util.spec_from_file_location("devlink", TOOL)
devlink = importlib.util.module_from_spec(spec)
spec.loader.exec_module(devlink)

from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey  # noqa: E402

H = bytes.fromhex

# The published cacophony keys: the PC is the initiator, Hombre the responder.
PC_STATIC = "e61ef9919cde45dd5f82166404bd08e38bceb5dfdfded0a34c8df7ed542214d1"
PC_EPHEMERAL = "893e28b9dc6ca8d611ab664754b8ceb7bac5117349a4439a6b0569da977c464a"
HOMBRE_STATIC = "4a3acbfdb163dec651dfa3194dece676d437029c62a408b4c5ea9114246e4893"
HOMBRE_EPHEMERAL = "bbdb4cdbd309f1a1f2e1456967fe288cadd6f712d65dc7b7793d5e63da6b375b"

CACOPHONY_PAYLOADS = [
    "4c756477696720766f6e204d69736573", "4d757272617920526f746862617264",
    "462e20412e20486179656b", "4361726c204d656e676572",
    "4a65616e2d426170746973746520536179", "457567656e2042f6686d20766f6e2042617765726b"]
CACOPHONY_MESSAGES = [
    "ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c79444c756477696720766f6e204d69736573",
    "95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f1448088430505b6745ce64a5f33f0e8e3b83f11ce"
    "8802bca507f4f2d8b564dbe277e1966116e132faa2dfd70b8b077b9f94b913df5056ae1319469b824a98d54bbaa82c32"
    "5595587064f978c4b6d104f7596e6f",
    "99579e1c1ee15e422a57ddd6b16d37087b17558e8369c18991b4b2ca3a824abf904cdcf5458b5431a75af034ca9e9b98"
    "2de039eaaf156775e2d580cd4e5ebae89c3f8cb2594b556d8a8169",
    "fc56eea290b3f3a21aac0c70cd5787b5ee99be37d2f4d751329b55",
    "bb31c9da10d5639a4cdb88a12f5c61de41bbc7df09bf75d94f8184fe4157f5c68f",
    "f6199cadb152fb27f82be0a0891ec76a33598ae92a46cab2fb5a8ed5bf48b7f267f8370af7"]
CACOPHONY_HASH = ("8cf47d7b3cb5804c0109d48e8bcdbee2cbb65687d8ea2c92994ca361fb86151ad93627b98936cbb3"
                  "2de56e8abb21def3925011ac3e35db9cbeea73ab9a4392c2")

HOMBRE_M1 = "ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c7944"
HOMBRE_M2 = ("95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f1448088430505b6745ce64a5f33f0e8"
             "e3b83f11ce8802bca507f4f2d8b564dbe277e19661328d86fd63f77657df58cf6f58c916fcb9b9ece1ed2e"
             "2f33753621d6cbd3ba01")
HOMBRE_M3 = ("99579e1c1ee15e422a57ddd6b16d37087b17558e8369c18991b4b2ca3a824abf646c59d65af68cbe044825"
             "4ff6439e17b082a327f4f2042619c4d38d6c1fe919")
HOMBRE_HASH = ("1b07519510dc04a6c113b4ba8690649d8fd747497a8121576e9055db4d84184e45c0ea2b8a4bfa431dc6c5"
               "0babf3165d99325d67f4fac9295624ec32463d4685")
KEY_TO_HOMBRE = "3acb28e9f096f552129371df67cafa4d4693bec67d288a9b5bf7311649790514"
KEY_TO_PC = "c3afbe61fd5761493bc55a143def98f3c8e12991c8371b0916351bc841727f89"
WELCOME_FRAME = "00233f379fce08a9d9cc30f5556415978e2a17c695cc980ba283c8293a2ae63ae6fbf8dee9"
WELCOME_PLAIN = "80000300b8574f004d3c2b1a06486f6d627265"
WELCOME_PLAIN_V2 = "80000200b8574f004d3c2b1a06486f6d627265"
WELCOME_PLAIN_V1 = "80000100b8574f004d3c2b1a06486f6d627265"
PAIR_COMMIT_PLAIN = ("01a834a82f0fc21c0779585fbf303d1a5296a35b8a70771f7253f3fdbc1a2173cb07746573742d"
                     "7063")
PAIR_COMMIT_FRAME = ("0039f0fc9c1c1298c0f63fcba38af54c0fa56a112b83d444b07aea4b7ff92597b9e3d77181370e83"
                     "bc5d7244c63566d49c651b8fe17ccff9b76149")


def key(hex_text):
    return X25519PrivateKey.from_private_bytes(H(hex_text))


class Responder:
    """Noise XX as the responder, from the tool's primitives."""

    def __init__(self, s, e, prologue):
        self.s, self.e = s, e
        self.h = devlink.PROTOCOL + b"\x00" * (devlink.HASHLEN - len(devlink.PROTOCOL))
        self.ck = self.h
        self.c = devlink.Cipher()
        self.mix_hash(prologue)
        self.re = self.rs = None

    def mix_hash(self, data):
        self.h = devlink.blake2b(self.h + data)

    def mix_key(self, ikm):
        self.ck, temp = devlink.hkdf2(self.ck, ikm)
        self.c = devlink.Cipher(temp[:32])

    def enc_hash(self, p):
        c = self.c.enc(self.h, p)
        self.mix_hash(c)
        return c

    def dec_hash(self, c):
        p = self.c.dec(self.h, c)
        self.mix_hash(c)
        return p

    def read1(self, msg):                          # -> e
        self.re = msg[:32]
        self.mix_hash(self.re)
        return self.dec_hash(msg[32:])

    def write2(self, payload=b""):                 # <- e, ee, s, es
        epub = devlink.raw_pub(self.e)
        self.mix_hash(epub)
        self.mix_key(devlink.dh(self.e, self.re))
        cs = self.enc_hash(devlink.raw_pub(self.s))
        self.mix_key(devlink.dh(self.s, self.re))
        return epub + cs + self.enc_hash(payload)

    def read3(self, msg):                          # -> s, se
        self.rs = self.dec_hash(msg[:48])
        self.mix_key(devlink.dh(self.e, self.rs))
        return self.dec_hash(msg[48:])

    def split(self):
        k1, k2 = devlink.hkdf2(self.ck, b"")
        return devlink.Cipher(k2[:32]), devlink.Cipher(k1[:32])    # (send, receive)


class NoiseTest(unittest.TestCase):
    def test_cacophony(self):
        prologue = H("4a6f686e2047616c74")
        ini = devlink.Initiator(key(PC_STATIC), key(PC_EPHEMERAL), prologue)
        res = Responder(key(HOMBRE_STATIC), key(HOMBRE_EPHEMERAL), prologue)
        payloads = [H(p) for p in CACOPHONY_PAYLOADS]
        m0 = ini.write1(payloads[0])
        self.assertEqual(m0.hex(), CACOPHONY_MESSAGES[0])
        self.assertEqual(res.read1(m0), payloads[0])
        m1 = res.write2(payloads[1])
        self.assertEqual(m1.hex(), CACOPHONY_MESSAGES[1])
        self.assertEqual(ini.read2(m1), payloads[1])
        m2 = ini.write3(payloads[2])
        self.assertEqual(m2.hex(), CACOPHONY_MESSAGES[2])
        self.assertEqual(res.read3(m2), payloads[2])
        self.assertEqual(ini.h.hex(), CACOPHONY_HASH)
        self.assertEqual(res.h, ini.h)

        ini_send, ini_recv = ini.split()
        res_send, res_recv = res.split()
        for i in range(3, 6):
            sender, receiver = (res_send, ini_recv) if i % 2 == 1 else (ini_send, res_recv)
            c = sender.enc(b"", payloads[i])
            self.assertEqual(c.hex(), CACOPHONY_MESSAGES[i])
            self.assertEqual(receiver.dec(b"", c), payloads[i])

    def test_hombre_vectors(self):
        ini = devlink.Initiator(key(PC_STATIC), key(PC_EPHEMERAL), devlink.PROLOGUE)
        self.assertEqual(ini.write1().hex(), HOMBRE_M1)
        self.assertEqual(ini.read2(H(HOMBRE_M2)), b"")
        self.assertEqual(ini.write3().hex(), HOMBRE_M3)
        self.assertEqual(ini.h.hex(), HOMBRE_HASH)
        self.assertEqual(ini.rs, devlink.raw_pub(key(HOMBRE_STATIC)))
        send, recv = ini.split()
        self.assertEqual(send.k.hex(), KEY_TO_HOMBRE)
        self.assertEqual(recv.k.hex(), KEY_TO_PC)

        frame = H(WELCOME_FRAME)
        self.assertEqual(struct.unpack(">H", frame[:2])[0], len(frame) - 2)
        welcome = recv.dec(b"", frame[2:])
        self.assertEqual(welcome.hex(), WELCOME_PLAIN)
        self.assertEqual(devlink.parse_welcome(welcome),
                         (0, 3, 5199800, 0x1a2b3c4d, "Hombre", ""))

        n_i, n_r = b"\x11" * 32, b"\x22" * 32
        commit = devlink.pair_commit(ini.h, n_i)
        plain = bytes([devlink.PAIR_COMMIT]) + commit + bytes([7]) + b"test-pc"
        self.assertEqual(plain.hex(), PAIR_COMMIT_PLAIN)
        sealed = send.enc(b"", plain)
        self.assertEqual((struct.pack(">H", len(sealed)) + sealed).hex(), PAIR_COMMIT_FRAME)
        code = devlink.pair_code(ini.h, n_i, n_r)
        self.assertEqual(code, 811759)
        self.assertEqual(devlink.format_code(code), "811 759")
        self.assertEqual(devlink.format_code(5), "000 005")
        fp = devlink.fingerprint(devlink.raw_pub(key(HOMBRE_STATIC)))
        self.assertEqual(devlink.format_fingerprint(fp), "4113 b32f 2b67 8712")

    def test_low_order_key_fails(self):
        ini = devlink.Initiator(key(PC_STATIC), key(PC_EPHEMERAL), devlink.PROLOGUE)
        ini.write1()
        with self.assertRaises(ValueError):
            ini.read2(bytes(96))

    def test_welcome_may_carry_a_commit(self):
        plain = H(WELCOME_PLAIN) + bytes([12]) + b"0123456789ab"
        self.assertEqual(devlink.parse_welcome(plain),
                         (0, 3, 5199800, 0x1a2b3c4d, "Hombre", "0123456789ab"))
        with self.assertRaises(devlink.LinkClosed):
            devlink.parse_welcome(plain + b"x")

    def test_ping_line_reports_the_commit(self):
        self.assertEqual(devlink.ping_line("name", 5, 0xabcd, "0123456789ab", 0.0017),
                         "name: kernel 5 bytes, crc 0000abcd, commit 0123456789ab, 1.7 ms")
        self.assertEqual(devlink.ping_line("name", 5, 0xabcd, "", 0.0017),
                         "name: kernel 5 bytes, crc 0000abcd, 1.7 ms")


def frame(message):
    return struct.pack(">H", len(message)) + message


def read_frame(sock):
    length = struct.unpack(">H", devlink.recv_exact(sock, 2))[0]
    return devlink.recv_exact(sock, length)


class FakeHombre(threading.Thread):
    """Hombre's side over one socket: the handshake, WELCOME, then PONGs."""

    def __init__(self, sock, replay=False):
        super().__init__(daemon=True)
        self.sock, self.replay, self.error = sock, replay, None

    def run(self):
        try:
            res = Responder(key(HOMBRE_STATIC), key(HOMBRE_EPHEMERAL), devlink.PROLOGUE)
            res.read1(read_frame(self.sock))
            self.sock.sendall(frame(res.write2()))
            res.read3(read_frame(self.sock))
            send, recv = res.split()
            welcome = frame(send.enc(b"", H(WELCOME_PLAIN)))
            self.sock.sendall(welcome)
            while True:
                plain = recv.dec(b"", read_frame(self.sock))
                if plain[0] == devlink.PING:
                    self.sock.sendall(frame(send.enc(b"", bytes([devlink.PONG]) + plain[1:])))
                if self.replay:
                    self.sock.sendall(welcome)
        except devlink.LinkClosed:
            pass
        except Exception as error:  # reported by the test
            self.error = error
        finally:
            self.sock.close()


class LinkTest(unittest.TestCase):
    def connect(self, replay=False):
        pc_sock, hombre_sock = socket.socketpair()
        pc_sock.settimeout(5)
        hombre = FakeHombre(hombre_sock, replay)
        hombre.start()
        link = devlink.Link.connect_sock(pc_sock, key(PC_STATIC), key(PC_EPHEMERAL))
        return link, hombre

    def test_handshake_and_ping(self):
        link, hombre = self.connect()
        self.assertEqual(link.remote_static, devlink.raw_pub(key(HOMBRE_STATIC)))
        self.assertEqual(link.h.hex(), HOMBRE_HASH)
        self.assertEqual(link.recv().hex(), WELCOME_PLAIN)
        link.send(struct.pack("<BI", devlink.PING, 0x01020304))
        self.assertEqual(link.recv(), bytes([devlink.PONG, 4, 3, 2, 1]))
        with self.assertRaises(ValueError):
            link.send(b"")
        link.close()
        hombre.join(5)
        self.assertIsNone(hombre.error)

    def test_replayed_frame_raises(self):
        link, hombre = self.connect(replay=True)
        link.recv()
        link.send(struct.pack("<BI", devlink.PING, 1))
        link.recv()
        with self.assertRaises(devlink.LinkClosed):
            link.recv()
        link.close()
        hombre.join(5)

    def test_closed_connection_raises(self):
        pc_sock, hombre_sock = socket.socketpair()
        hombre_sock.close()
        with self.assertRaises((devlink.LinkClosed, OSError)):
            devlink.Link.connect_sock(pc_sock, key(PC_STATIC))

    def test_wrong_reply_size_raises(self):
        pc_sock, hombre_sock = socket.socketpair()
        pc_sock.settimeout(5)
        hombre_sock.sendall(frame(bytes(95)))
        with self.assertRaises(devlink.LinkClosed):
            devlink.Link.connect_sock(pc_sock, key(PC_STATIC))
        hombre_sock.close()


class ConfigTest(unittest.TestCase):
    def test_key_is_private_and_kept(self):
        with tempfile.TemporaryDirectory() as directory:
            config = devlink.Config(os.path.join(directory, "hombre"))
            first = config.key()
            # Windows has no such mode bits; the user's own folder guards the key.
            if sys.platform != "win32":
                mode = stat.S_IMODE(os.stat(config.key_path).st_mode)
                self.assertEqual(mode, 0o600)
                self.assertEqual(stat.S_IMODE(os.stat(config.dir).st_mode) & 0o077, 0)
            self.assertEqual(devlink.raw_pub(config.key()), devlink.raw_pub(first))

    def test_default_directory_follows_xdg(self):
        saved = os.environ.get("XDG_CONFIG_HOME")
        try:
            os.environ["XDG_CONFIG_HOME"] = "/nowhere"
            self.assertEqual(devlink.Config().dir, Path("/nowhere") / "hombre")
        finally:
            if saved is None:
                del os.environ["XDG_CONFIG_HOME"]
            else:
                os.environ["XDG_CONFIG_HOME"] = saved

    def test_hosts_round_trip(self):
        with tempfile.TemporaryDirectory() as directory:
            config = devlink.Config(directory)
            self.assertEqual(config.hosts(), [])
            pub = devlink.raw_pub(key(HOMBRE_STATIC))
            config.save_hosts([devlink.Host(pub, "192.0.2.7", 6510, "hombre"),
                               devlink.Host(bytes(32), "192.0.2.8", 7000, "two words")])
            if sys.platform != "win32":
                mode = stat.S_IMODE(os.stat(config.hosts_path).st_mode)
                self.assertEqual(mode, 0o600)
            with open(config.hosts_path, "a", encoding="utf-8") as f:
                f.write("not a host line\n")
            hosts = config.hosts()
            self.assertEqual([(h.pub, h.addr, h.port, h.name) for h in hosts],
                             [(pub, "192.0.2.7", 6510, "hombre"),
                              (bytes(32), "192.0.2.8", 7000, "two words")])

    def test_addresses_take_an_optional_port(self):
        self.assertEqual(devlink.split_address("192.0.2.7"), ("192.0.2.7", 6510))
        self.assertEqual(devlink.split_address("192.0.2.7:7000"), ("192.0.2.7", 7000))


class Args:
    def __init__(self, host=None):
        self.host = host


class HostTest(unittest.TestCase):
    def test_names_are_printable_and_short(self):
        self.assertEqual(devlink.clean_name("test-pc"), "test-pc")
        self.assertEqual(devlink.clean_name("a" * 40), "a" * 31)
        self.assertEqual(devlink.clean_name("café"), "caf")
        self.assertEqual(devlink.clean_name(""), "pc")

    def test_a_host_is_named_or_is_the_only_one(self):
        with tempfile.TemporaryDirectory() as directory:
            config = devlink.Config(directory)
            one = devlink.Host(bytes(32), "192.0.2.7", 6510, "one")
            two = devlink.Host(b"\x01" * 32, "192.0.2.8", 7000, "two")
            config.save_hosts([one, two])
            self.assertEqual(devlink.chosen_host(Args("two"), config).addr, "192.0.2.8")
            self.assertEqual(devlink.chosen_host(Args("192.0.2.7:6510"), config).name, "one")
            self.assertIsNone(devlink.chosen_host(Args("192.0.2.9"), config))
            self.assertIsNone(devlink.chosen_host(Args(), config))
            config.save_hosts([one])
            self.assertEqual(devlink.chosen_host(Args(), config).name, "one")

    def test_pairing_replaces_the_same_key_or_place(self):
        with tempfile.TemporaryDirectory() as directory:
            config = devlink.Config(directory)
            one = bytes(32)
            two = b"\x01" * 32
            config.save_hosts([devlink.Host(one, "192.0.2.7", 6510, "old")])
            devlink.store_host(config, one, "192.0.2.8", 7000, "new")
            self.assertEqual([(h.addr, h.port, h.name) for h in config.hosts()],
                             [("192.0.2.8", 7000, "new")])
            devlink.store_host(config, two, "192.0.2.8", 7000, "other")
            self.assertEqual([h.pub for h in config.hosts()], [two])


class ScriptedHombre(threading.Thread):
    """Hombre's side over one socket: the handshake, WELCOME, then scripted frames."""

    def __init__(self, sock, answer, welcome=H(WELCOME_PLAIN)):
        super().__init__(daemon=True)
        self.sock, self.answer, self.welcome = sock, answer, welcome
        self.received = []
        self.error = None

    def run(self):
        try:
            res = Responder(key(HOMBRE_STATIC), key(HOMBRE_EPHEMERAL), devlink.PROLOGUE)
            res.read1(read_frame(self.sock))
            self.sock.sendall(frame(res.write2()))
            res.read3(read_frame(self.sock))
            send, recv = res.split()
            self.sock.sendall(frame(send.enc(b"", self.welcome)))
            while True:
                plain = recv.dec(b"", read_frame(self.sock))
                self.received.append(plain)
                if plain[0] == devlink.PING:
                    replies = [bytes([devlink.PONG]) + plain[1:]]
                else:
                    replies = self.answer(plain)
                for reply in replies:
                    if isinstance(reply, float):
                        time.sleep(reply)
                        continue
                    self.sock.sendall(frame(send.enc(b"", reply)))
        except (devlink.LinkClosed, OSError):
            pass
        except Exception as error:  # reported by the test
            self.error = error
        finally:
            self.sock.close()


def done(request, value):
    return bytes([devlink.DONE, request]) + struct.pack("<I", value)


def failed(request, text):
    return bytes([devlink.FAILED, request]) + struct.pack("<H", len(text)) + text


def exit_message(rc, how, text=b""):
    return bytes([devlink.EXIT]) + struct.pack("<IBH", rc, how, len(text)) + text


def mount_archive(size, name):
    return bytes([devlink.MOUNT_ARCHIVE]) + struct.pack("<IH", size, len(name)) + name


def unmount_archive(device):
    return bytes([devlink.UNMOUNT_ARCHIVE]) + struct.pack("<H", len(device)) + device


def mounted(device, volume, files, damaged_after=0):
    return (bytes([devlink.MOUNTED]) + struct.pack("<H", len(device)) + device +
            struct.pack("<H", len(volume)) + volume +
            struct.pack("<II", files, damaged_after))


def input_events(plain):
    """The events of an INPUT message, unpacked from the wire."""
    return [struct.unpack("<HBBhh", plain[at:at + 8])
            for at in range(1, len(plain), 8)]


def key_strokes(events):
    """(usage, modifiers held) of each non-modifier key pressed in events."""
    modifiers, strokes = [], []
    for _, kind, code, _, _ in events:
        if kind == devlink.IN_KEY_DOWN and code >= 0xE0:
            modifiers.append(code)
        elif kind == devlink.IN_KEY_UP and code >= 0xE0:
            modifiers.remove(code)
        elif kind == devlink.IN_KEY_DOWN:
            strokes.append((code, tuple(modifiers)))
    return strokes


class DelayedHombre(threading.Thread):
    """Hombre's side over one socket: WELCOME, PONGs, and INPUT after a delay."""

    def __init__(self, sock, delay):
        super().__init__(daemon=True)
        self.sock, self.delay = sock, delay
        self.received = []
        self.error = None

    def run(self):
        try:
            res = Responder(key(HOMBRE_STATIC), key(HOMBRE_EPHEMERAL), devlink.PROLOGUE)
            res.read1(read_frame(self.sock))
            self.sock.sendall(frame(res.write2()))
            res.read3(read_frame(self.sock))
            send, recv = res.split()
            self.sock.sendall(frame(send.enc(b"", H(WELCOME_PLAIN))))
            due = []
            while True:
                if due and time.monotonic() >= due[0][0]:
                    self.sock.sendall(frame(send.enc(b"", due.pop(0)[1])))
                    continue
                self.sock.settimeout(0.01)
                try:
                    plain = recv.dec(b"", read_frame(self.sock))
                except socket.timeout:
                    continue
                self.received.append(plain)
                if plain[0] == devlink.PING:
                    self.sock.sendall(frame(send.enc(b"", bytes([devlink.PONG]) + plain[1:])))
                elif plain[0] == devlink.INPUT:
                    due.append((time.monotonic() + self.delay,
                                done(devlink.INPUT, (len(plain) - 1) // 8)))
        except (devlink.LinkClosed, OSError):
            pass
        except Exception as error:  # reported by the test
            self.error = error
        finally:
            self.sock.close()


def shot_begin(width, height, fmt, encoding, size, us):
    return (bytes([devlink.SHOT_BEGIN]) +
            struct.pack("<IIBBII", width, height, fmt, encoding, size, us))


def shot_data(chunk):
    return bytes([devlink.SHOT_DATA]) + chunk


def decode_png(data):
    """(width, height, rgb) of an 8-bit 24-bit PNG, checking the CRCs and filters."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    chunks = []
    at = 8
    while at < len(data):
        length = struct.unpack(">I", data[at:at + 4])[0]
        kind = data[at + 4:at + 8]
        body = data[at + 8:at + 8 + length]
        crc = struct.unpack(">I", data[at + 8 + length:at + 12 + length])[0]
        if crc != zlib.crc32(kind + body):
            raise ValueError("a bad CRC on %s" % kind)
        chunks.append((kind, body))
        at += 12 + length
    if at != len(data) or [kind for kind, _ in chunks] != [b"IHDR", b"IDAT", b"IEND"]:
        raise ValueError("a malformed PNG")
    width, height, depth, colour, compression, filter_, interlace = struct.unpack(
        ">IIBBBBB", chunks[0][1])
    if (depth, colour, compression, filter_, interlace) != (8, 2, 0, 0, 0):
        raise ValueError("not an 8-bit 24-bit PNG")
    raw = zlib.decompress(chunks[1][1])
    stride = 1 + 3 * width
    if len(raw) != height * stride:
        raise ValueError("wrong decoded size")
    rows = []
    for row in range(height):
        line = raw[row * stride:(row + 1) * stride]
        if line[0] != 0:
            raise ValueError("a filter other than 0")
        rows.append(line[1:])
    return width, height, b"".join(rows)


class ScriptedTest(unittest.TestCase):
    """A link over a socketpair to a ScriptedHombre that answers as `answer` says."""

    def connect(self, answer, welcome=H(WELCOME_PLAIN)):
        pc_sock, hombre_sock = socket.socketpair()
        pc_sock.settimeout(5)
        hombre = ScriptedHombre(hombre_sock, answer, welcome)
        hombre.start()
        link = devlink.Link.connect_sock(pc_sock, key(PC_STATIC), key(PC_EPHEMERAL))
        link.welcome = devlink.parse_welcome(link.recv())

        def finish():
            link.close()
            hombre.join(5)
            if hombre.error is not None:
                raise hombre.error

        self.addCleanup(finish)
        return link, hombre


class PutRunTest(ScriptedTest):
    def setUp(self):
        self.saved_retry = devlink.RETRY_SECONDS
        devlink.RETRY_SECONDS = 0.0
        self.addCleanup(self.restore_retry)

    def restore_retry(self):
        devlink.RETRY_SECONDS = self.saved_retry

    def test_put_announces_the_file_then_sends_its_chunks(self):
        data = bytes(range(256)) * 160
        chunks = []

        def answer(plain):
            if plain[0] == devlink.SEND_BEGIN:
                self.assertEqual(struct.unpack("<BIH", plain[1:8]), (0, len(data), 15))
                self.assertEqual(plain[8:], b"RAM:pattern.bin")
                return [done(devlink.SEND_BEGIN, 0)]
            if plain[0] == devlink.SEND_DATA:
                chunks.append(len(plain) - 1)
                if sum(chunks) == len(data):
                    return [done(devlink.SEND_DATA, len(data))]
            return []

        link, hombre = self.connect(answer)
        with tempfile.TemporaryDirectory() as directory:
            local = Path(directory) / "pattern.bin"
            local.write_bytes(data)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                devlink.put_file(link, str(local), None, 5)
            self.assertEqual(out.getvalue(),
                             "Sent %d bytes to RAM:pattern.bin.\n" % len(data))
        self.assertEqual(chunks, [16383, 16383, 8194])
        self.assertEqual([message[0] for message in hombre.received],
                         [devlink.SEND_BEGIN] + [devlink.SEND_DATA] * 3)

    def test_run_retries_while_hombre_is_not_ready(self):
        runs = []

        def answer(plain):
            runs.append(plain)
            if len(runs) == 1:
                return [failed(devlink.RUN, b"not ready")]
            return [bytes([devlink.OUTPUT]) + b"started\n", exit_message(0, 0)]

        link, _ = self.connect(answer)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = devlink.run_program(link, "RAM:slow", [], 5)
        self.assertEqual(rc, 0)
        self.assertEqual(out.getvalue(), "started\n")
        self.assertEqual(len(runs), 2)

    def test_run_retries_while_hombre_says_what_holds_it_back(self):
        runs = []

        def answer(plain):
            runs.append(plain)
            if len(runs) == 1:
                return [failed(devlink.RUN, b"not ready: close the monitor")]
            return [exit_message(0, 0)]

        link, _ = self.connect(answer)
        self.assertEqual(devlink.run_program(link, "RAM:slow", [], 5), 0)
        self.assertEqual(len(runs), 2)

    def test_giving_up_names_what_holds_hombre_back(self):
        link, _ = self.connect(
            lambda plain: [failed(devlink.RUN, b"not ready: close the monitor")])
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.run_program(link, "RAM:x", [], 0.2)
        self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)
        self.assertEqual(str(raised.exception), "Hombre is not ready: close the monitor.")

    def test_a_late_refusal_of_the_last_try_is_no_start(self):
        runs = []

        def answer(plain):
            runs.append(plain)
            if len(runs) == 2:
                time.sleep(0.2)
            return [failed(devlink.RUN, b"not ready: close the monitor")]

        link, _ = self.connect(answer)
        with mock.patch.object(devlink, "RETRY_SECONDS", 0.5), \
                self.assertRaises(devlink.ToolError):
            devlink.run_program(link, "RAM:x", [], 0.6)
        self.assertEqual(len(runs), 2)

    def test_a_put_retries_while_hombre_is_not_ready(self):
        begins = []

        def answer(plain):
            if plain[0] == devlink.SEND_BEGIN:
                begins.append(plain)
                if len(begins) == 1:
                    return [failed(devlink.SEND_BEGIN, b"not ready")]
                return [done(devlink.SEND_BEGIN, 0)]
            return [done(devlink.SEND_DATA, 3)]

        link, _ = self.connect(answer)
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "small.bin"
            path.write_bytes(b"abc")
            with contextlib.redirect_stdout(io.StringIO()):
                devlink.put_file(link, str(path), None, 5)
        self.assertEqual(len(begins), 2)

    def test_run_refused_as_busy_fails(self):
        link, _ = self.connect(lambda plain: [failed(devlink.RUN, b"busy")])
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.run_program(link, "RAM:x", [], 5)
        self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)
        self.assertEqual(str(raised.exception), "busy")

    def test_output_is_latin_1_and_escapes(self):
        def answer(plain):
            return [bytes([devlink.OUTPUT]) + b"a\x9b1mb\xe9\n", exit_message(0, 0)]

        link, _ = self.connect(answer)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = devlink.run_program(link, "RAM:prog", [], 5)
        self.assertEqual(rc, 0)
        self.assertEqual(out.getvalue(), "a\x1b[1mbé\n")

    def test_exit_gives_the_programs_return_code(self):
        link, _ = self.connect(lambda plain: [exit_message(5, 0)])
        self.assertEqual(devlink.run_program(link, "RAM:prog", [], 5), 5)

    def test_lost_output_is_reported(self):
        def answer(plain):
            return [bytes([devlink.LOST, 0]) + struct.pack("<I", 1234),
                    exit_message(0, 0)]

        link, _ = self.connect(answer)
        err = io.StringIO()
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
            rc = devlink.run_program(link, "RAM:prog", [], 5)
        self.assertEqual(rc, 0)
        self.assertIn("[1234 bytes of output lost]", err.getvalue())

    def test_a_program_that_did_not_load_fails(self):
        def answer(plain):
            return [exit_message(0, 1, b"could not load RAM:nosuch")]

        link, _ = self.connect(answer)
        err = io.StringIO()
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
            rc = devlink.run_program(link, "RAM:nosuch", [], 5)
        self.assertEqual(rc, devlink.EXIT_FAILED)
        self.assertIn("could not load RAM:nosuch", err.getvalue())

    def test_run_names_the_program_and_its_arguments(self):
        runs = []

        def answer(plain):
            runs.append(plain)
            return [exit_message(0, 0)]

        link, _ = self.connect(answer)
        devlink.run_program(link, "RAM:prog", ["one", "two"], 5)
        path, args = b"RAM:prog", b"one two"
        self.assertEqual(runs[0],
                         bytes([devlink.RUN]) + struct.pack("<H", len(path)) + path +
                         struct.pack("<H", len(args)) + args)

    def test_a_local_program_is_put_before_it_runs(self):
        seen = []

        def answer(plain):
            seen.append(plain[0])
            if plain[0] == devlink.SEND_BEGIN:
                return [done(devlink.SEND_BEGIN, 0)]
            if plain[0] == devlink.SEND_DATA:
                return [done(devlink.SEND_DATA, 4)]
            return [exit_message(0, 0)]

        link, hombre = self.connect(answer)
        with tempfile.TemporaryDirectory() as directory:
            local = Path(directory) / "prog"
            local.write_bytes(b"hunk")
            with contextlib.redirect_stdout(io.StringIO()):
                rc = devlink.run_program(link, str(local), [], 5)
        self.assertEqual(rc, 0)
        self.assertEqual(seen, [devlink.SEND_BEGIN, devlink.SEND_DATA, devlink.RUN])
        run_message = [message for message in hombre.received if message[0] == devlink.RUN][0]
        self.assertEqual(run_message,
                         bytes([devlink.RUN]) + struct.pack("<H", 8) + b"RAM:prog" +
                         struct.pack("<H", 0))


class DiskTest(ScriptedTest):
    def setUp(self):
        self.saved_retry = devlink.RETRY_SECONDS
        devlink.RETRY_SECONDS = 0.0
        self.addCleanup(self.restore_retry)
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def restore_retry(self):
        devlink.RETRY_SECONDS = self.saved_retry

    def image(self, data, name="game.adf"):
        path = self.folder / name
        path.write_bytes(data)
        return path

    def run_insert(self, data, drive, final):
        """Inserts through a Hombre that takes INSERT and its data, then answers final."""
        received = []
        size = []

        def answer(plain):
            if plain[0] == devlink.INSERT:
                size.append(struct.unpack("<I", plain[2:6])[0])
                return [done(devlink.INSERT, 0)]
            received.append(len(plain) - 1)
            return [final(size[0])] if sum(received) == size[0] else []

        link, hombre = self.connect(answer)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            devlink.insert_disk(link, data, drive, "game.adf", 5)
        return out.getvalue(), received, hombre

    def test_drives_are_numbers_or_names(self):
        for text, drive in (("0", 0), ("3", 3), ("DF0", 0), ("df1", 1), ("DF2:", 2),
                            (" Df3: ", 3)):
            self.assertEqual(devlink.parse_drive(text), drive)
        for text in ("4", "DF4:", "-1", "DF", "", "DH0:", "DF01", "1:x", "１"):
            with self.assertRaises(devlink.ToolError) as raised:
                devlink.parse_drive(text)
            self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)

    def test_images_are_checked_before_sending(self):
        self.assertEqual(devlink.disk_image(self.image(b"DMS!" * 10)), b"DMS!" * 10)
        self.assertEqual(len(devlink.disk_image(self.image(bytes(devlink.MAX_DISK)))),
                         4 << 20)
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.disk_image(self.image(bytes(devlink.MAX_DISK + 1)))
        self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)
        self.assertIn("at most 4194304 bytes", str(raised.exception))
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.disk_image(self.image(b""))
        self.assertEqual(raised.exception.code, devlink.EXIT_NOT_IMAGE)
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.disk_image(self.folder / "missing.adf")
        self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)

    def test_a_bad_drive_or_file_fails_without_connecting(self):
        config = self.folder / "config"
        image = self.image(bytes(901120))
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc = devlink.main(["--config", str(config), "insert", str(image), "DF4:"])
        self.assertEqual(rc, devlink.EXIT_FAILED)
        self.assertIn("'DF4:' is not a floppy drive", err.getvalue())
        with contextlib.redirect_stderr(err):
            rc = devlink.main(["--config", str(config), "insert",
                               str(self.image(bytes(devlink.MAX_DISK + 1))), "1"])
        self.assertEqual(rc, devlink.EXIT_FAILED)
        with contextlib.redirect_stderr(err):
            rc = devlink.main(["--config", str(config), "eject", "5"])
        self.assertEqual(rc, devlink.EXIT_FAILED)
        self.assertFalse(config.exists())

    def test_insert_names_the_drive_then_sends_the_image(self):
        data = bytes(range(256)) * 3520
        out, received, hombre = self.run_insert(
            data, 1, lambda size: done(devlink.SEND_DATA, size))
        self.assertEqual(out, "Inserted game.adf in DF1:.\n")
        self.assertEqual(hombre.received[0],
                         bytes([devlink.INSERT, 1]) + struct.pack("<I", len(data)))
        self.assertEqual(sum(received), len(data))
        self.assertTrue(all(n <= devlink.MAX_DATA for n in received))
        self.assertEqual([m[0] for m in hombre.received[1:]],
                         [devlink.SEND_DATA] * len(received))

    def test_insert_retries_while_the_link_is_not_ready(self):
        begins = []

        def answer(plain):
            if plain[0] == devlink.INSERT:
                begins.append(plain)
                if len(begins) == 1:
                    return [failed(devlink.INSERT, b"not ready")]
                return [done(devlink.INSERT, 0)]
            return [done(devlink.SEND_DATA, 4)]

        link, _ = self.connect(answer)
        with contextlib.redirect_stdout(io.StringIO()):
            devlink.insert_disk(link, b"DMS!", 0, "a.dms", 5)
        self.assertEqual(len(begins), 2)

    def check_refusal(self, text, code):
        with self.assertRaises(devlink.ToolError) as raised:
            self.run_insert(bytes(1000), 2, lambda size: failed(devlink.SEND_DATA, text))
        self.assertEqual(raised.exception.code, code)
        self.assertEqual(str(raised.exception), "DF2: %s." % text.decode())

    def test_not_a_disk_image_has_its_own_exit_code(self):
        self.check_refusal(b"not a disk image", devlink.EXIT_NOT_IMAGE)
        self.check_refusal(b"not a disk image: DMS unpack failed", devlink.EXIT_NOT_IMAGE)

    def test_a_busy_drive_has_its_own_exit_code(self):
        self.check_refusal(b"drive busy: Forbid held", devlink.EXIT_BUSY)

    def test_other_refusals_fail(self):
        self.check_refusal(b"not bootable: not a DOS disk", devlink.EXIT_FAILED)

    def test_a_busy_link_refuses_the_insert(self):
        link, hombre = self.connect(lambda plain: [failed(devlink.INSERT, b"busy")])
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.insert_disk(link, b"DMS!", 0, "a.dms", 5)
        self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)
        self.assertEqual([m[0] for m in hombre.received], [devlink.INSERT])

    def test_eject_names_the_drive(self):
        link, hombre = self.connect(lambda plain: [done(devlink.EJECT, 0)])
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            devlink.eject_disk(link, 3, 5)
        self.assertEqual(out.getvalue(), "Ejected DF3:.\n")
        self.assertEqual(hombre.received, [bytes([devlink.EJECT, 3])])

    def test_eject_of_a_busy_drive_fails(self):
        link, _ = self.connect(
            lambda plain: [failed(devlink.EJECT, b"drive busy: DOS list locked")])
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.eject_disk(link, 0, 5)
        self.assertEqual(raised.exception.code, devlink.EXIT_BUSY)


class ArchiveTest(ScriptedTest):
    def setUp(self):
        self.saved_retry = devlink.RETRY_SECONDS
        devlink.RETRY_SECONDS = 0.0
        self.addCleanup(self.restore_retry)
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def restore_retry(self):
        devlink.RETRY_SECONDS = self.saved_retry

    def write(self, data, name="game.lha"):
        path = self.folder / name
        path.write_bytes(data)
        return path

    def lha_archive(self, name=b"hello.txt"):
        header = bytearray(22 + len(name) + 2)
        header[0] = len(header) - 2
        header[2:7] = b"-lh0-"
        struct.pack_into("<II", header, 7, 0, 0)
        struct.pack_into("<I", header, 15, 0)
        header[19] = 0x20
        header[21] = len(name)
        header[22:22 + len(name)] = name
        header[1] = sum(header[2:2 + header[0]]) % 256
        return bytes(header)

    def lzx_archive(self):
        return b"LZX\x00" + bytes(range(6))

    def hombre_taking_archives(self, final):
        """A Hombre that takes MOUNT_ARCHIVE and its data, then answers final(size)."""
        received = []
        size = []

        def answer(plain):
            if plain[0] == devlink.MOUNT_ARCHIVE:
                size.append(struct.unpack("<I", plain[1:5])[0])
                return [done(devlink.MOUNT_ARCHIVE, 0)]
            received.append(len(plain) - 1)
            return [final(size[0])] if sum(received) == size[0] else []

        return answer, received

    def run_tool(self, link, argv):
        saved = devlink.open_link
        devlink.open_link = lambda args, config: link
        out, err = io.StringIO(), io.StringIO()
        try:
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                rc = devlink.main(["--config", str(self.folder / "cfg")] + argv)
        finally:
            devlink.open_link = saved
        return rc, out.getvalue(), err.getvalue()

    def check_mount(self, path, data, device, volume, damaged_after, text, name=None):
        answer, received = self.hombre_taking_archives(
            lambda size: mounted(device, volume, 5, damaged_after))
        link, hombre = self.connect(answer)
        rc, out, err = self.run_tool(link, ["insert", str(path)])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out, text)
        self.assertEqual(err, "")
        name = name if name is not None else os.fsencode(Path(path).name)
        self.assertEqual(hombre.received[0], mount_archive(len(data), name))
        self.assertEqual(sum(received), len(data))
        self.assertTrue(all(n <= devlink.MAX_DATA for n in received))
        self.assertEqual([m[0] for m in hombre.received[1:]],
                         [devlink.SEND_DATA] * len(received))

    def test_sniffing_finds_lha_and_lzx_archives(self):
        self.assertEqual(devlink.archive_kind(self.lha_archive()), "lha")
        self.assertEqual(devlink.archive_kind(self.lzx_archive()), "lzx")
        self.assertIsNone(devlink.archive_kind(b"ADF" + bytes(1000)))
        self.assertIsNone(devlink.archive_kind(b"LZX\x00" + bytes(5)))
        self.assertIsNone(devlink.archive_kind(self.lha_archive()[:10]))
        bad = bytearray(self.lha_archive())
        bad[1] ^= 1
        self.assertIsNone(devlink.archive_kind(bytes(bad)))
        packed = bytearray(self.lha_archive())
        packed[2:7] = b"-pm0-"
        packed[1] = sum(packed[2:2 + packed[0]]) % 256
        self.assertEqual(devlink.archive_kind(bytes(packed)), "lha")
        level2 = bytearray(22)
        level2[0:2] = struct.pack("<H", 24)
        level2[2:7] = b"-lh5-"
        level2[20] = 2
        self.assertEqual(devlink.archive_kind(bytes(level2)), "lha")
        level2[0:2] = struct.pack("<H", 23)
        self.assertIsNone(devlink.archive_kind(bytes(level2)))

    def test_mounted_message_parses_device_volume_and_damage(self):
        plain = mounted(b"LH0", b"Caf\xe9", 12, 3)
        self.assertEqual(devlink.parse_mounted(plain), ("LH0", "Café", 12, 3))
        with self.assertRaises(devlink.LinkClosed):
            devlink.parse_mounted(plain[:-1])
        with self.assertRaises(devlink.LinkClosed):
            devlink.parse_mounted(plain[:12])

    def test_insert_mounts_a_lha_archive(self):
        data = self.lha_archive()
        path = self.write(data)
        self.check_mount(path, data, b"LH0", b"My Archive", 0,
                         "Mounted My Archive as LH0:.\n")

    def test_insert_mounts_an_lzx_archive(self):
        data = self.lzx_archive()
        path = self.write(data, "demo.lzx")
        self.check_mount(path, data, b"LZ0", b"Demo", 0,
                         "Mounted Demo as LZ0:.\n")

    def test_a_damaged_archive_reports_where_the_damage_begins(self):
        data = self.lha_archive()
        path = self.write(data)
        self.check_mount(path, data, b"LH0", b"My Archive", 4,
                         "Mounted My Archive as LH0:, damaged after 4 entries.\n")

    def test_a_non_archive_still_goes_through_insert(self):
        data = bytes(range(256)) * 10
        path = self.write(data, "game.adf")
        asked = []

        def answer(plain):
            asked.append(plain)
            if plain[0] == devlink.INSERT:
                return [done(devlink.INSERT, 0)]
            return [done(devlink.SEND_DATA, len(data))]

        link, _ = self.connect(answer)
        rc, out, err = self.run_tool(link, ["insert", str(path)])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out, "Inserted game.adf in DF0:.\n")
        self.assertEqual(asked[0],
                         bytes([devlink.INSERT, 0]) + struct.pack("<I", len(data)))
        self.assertNotIn(devlink.MOUNT_ARCHIVE, [m[0] for m in asked])

    def test_an_archive_with_a_drive_fails_and_sends_nothing(self):
        path = self.write(self.lha_archive())
        saved = devlink.open_link
        devlink.open_link = lambda args, config: self.fail("insert connected")
        self.addCleanup(setattr, devlink, "open_link", saved)
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc = devlink.main(["--config", str(self.folder / "cfg"),
                               "insert", str(path), "DF0"])
        self.assertEqual(rc, devlink.EXIT_FAILED)
        self.assertEqual(err.getvalue(),
                         "an archive mounts as the lowest free LH<n> or LZ<n>\n")
        self.assertFalse((self.folder / "cfg").exists())

    @unittest.skipIf(os.name != "posix", "raw byte file names are POSIX")
    def test_archive_names_outside_printable_ascii_become_underscores(self):
        data = self.lha_archive()
        raw = os.path.join(os.fsencode(self.folder), b"caf\xe9 \xff.lha")
        answer, _ = self.hombre_taking_archives(
            lambda size: mounted(b"LH0", b"My Archive", 1, 0))
        link, hombre = self.connect(answer)
        with contextlib.redirect_stdout(io.StringIO()):
            devlink.mount_archive(link, os.fsdecode(raw), data, 5)
        self.assertEqual(hombre.received[0], mount_archive(len(data), b"caf_ _.lha"))
        self.assertEqual(devlink.archive_name(""), b"archive")

    def test_archive_names_longer_than_255_bytes_are_cut(self):
        data = self.lha_archive()
        answer, _ = self.hombre_taking_archives(
            lambda size: mounted(b"LH0", b"My Archive", 1, 0))
        link, hombre = self.connect(answer)
        with contextlib.redirect_stdout(io.StringIO()):
            devlink.mount_archive(link, "a" * 300 + ".lha", data, 5)
        self.assertEqual(hombre.received[0], mount_archive(len(data), b"a" * 255))

    def test_an_archive_over_4_mib_is_accepted(self):
        data = self.lha_archive()
        path = self.write(data, "big.lha")
        with open(path, "r+b") as f:
            f.truncate(devlink.MAX_DISK + 1)
        answer, received = self.hombre_taking_archives(
            lambda size: mounted(b"LH0", b"Big", 1, 0))
        link, hombre = self.connect(answer)
        rc, out, err = self.run_tool(link, ["insert", str(path)])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out, "Mounted Big as LH0:.\n")
        self.assertEqual(hombre.received[0],
                         mount_archive(devlink.MAX_DISK + 1, b"big.lha"))
        self.assertEqual(sum(received), devlink.MAX_DISK + 1)
        self.assertTrue(all(n <= devlink.MAX_DATA for n in received))

    def test_refused_mounts_have_their_exit_codes(self):
        data = self.lha_archive()
        path = self.write(data)
        for reply, code in (
                (failed(devlink.MOUNT_ARCHIVE, b"no memory"), devlink.EXIT_FAILED),
                (failed(devlink.MOUNT_ARCHIVE, b"busy: another transfer"),
                 devlink.EXIT_BUSY)):
            with self.subTest(reply=reply):
                link, hombre = self.connect(lambda plain, reply=reply: [reply])
                with self.assertRaises(devlink.ToolError) as raised:
                    devlink.mount_archive(link, str(path), data, 5)
                self.assertEqual(raised.exception.code, code)
                self.assertIn(str(path), str(raised.exception))
                self.assertEqual([m[0] for m in hombre.received],
                                 [devlink.MOUNT_ARCHIVE])

    def test_mounting_data_that_is_no_archive_is_not_an_image(self):
        data = self.lha_archive()
        path = self.write(data)
        for text in (b"not an archive", b"mount: not an LHA or LZX archive"):
            with self.subTest(text=text):
                answer, _ = self.hombre_taking_archives(
                    lambda size, text=text: failed(devlink.SEND_DATA, text))
                link, hombre = self.connect(answer)
                with self.assertRaises(devlink.ToolError) as raised:
                    devlink.mount_archive(link, str(path), data, 5)
                self.assertEqual(raised.exception.code, devlink.EXIT_NOT_IMAGE)
                self.assertIn(str(path), str(raised.exception))
                self.assertEqual(hombre.received[-1][0], devlink.SEND_DATA)

    def test_eject_of_an_archive_sends_unmount(self):
        for argument, device in (("LH0", b"LH0"), ("lz1:", b"LZ1")):
            with self.subTest(argument=argument):
                link, hombre = self.connect(
                    lambda plain: [done(devlink.UNMOUNT_ARCHIVE, 0)])
                rc, out, err = self.run_tool(link, ["eject", argument])
                self.assertEqual(rc, 0, err)
                self.assertEqual(out, "Ejected %s:.\n" % device.decode())
                self.assertEqual(hombre.received, [unmount_archive(device)])

    def test_eject_of_an_archive_times_out_busy(self):
        saved = devlink.DISK_SECONDS
        devlink.DISK_SECONDS = 0.0
        self.addCleanup(setattr, devlink, "DISK_SECONDS", saved)
        link, hombre = self.connect(lambda plain: [])
        rc, out, err = self.run_tool(link, ["--timeout", "0", "eject", "LH0"])
        hombre.join(5)
        self.assertEqual(rc, devlink.EXIT_BUSY)
        self.assertEqual(out, "")
        self.assertEqual(err, "LH0: eject waiting, files or locks open.\n")
        self.assertEqual(hombre.received, [unmount_archive(b"LH0")])

    def test_unmount_refusals_use_busy_and_failed(self):
        for text, code in ((b"busy", devlink.EXIT_BUSY),
                           (b"cancelled", devlink.EXIT_FAILED),
                           (b"no such archive", devlink.EXIT_FAILED)):
            with self.subTest(text=text):
                link, _ = self.connect(
                    lambda plain, text=text: [failed(devlink.UNMOUNT_ARCHIVE, text)])
                with self.assertRaises(devlink.ToolError) as raised:
                    devlink.unmount_archive(link, "LH0", 5)
                self.assertEqual(raised.exception.code, code)
                self.assertIn("LH0", str(raised.exception))

    def test_eject_of_a_floppy_drive_still_sends_eject(self):
        link, hombre = self.connect(lambda plain: [done(devlink.EJECT, 0)])
        rc, out, err = self.run_tool(link, ["eject", "0"])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out, "Ejected DF0:.\n")
        self.assertEqual(hombre.received, [bytes([devlink.EJECT, 0])])


class KernelTest(ScriptedTest):
    def setUp(self):
        self.saved_retry = devlink.RETRY_SECONDS
        devlink.RETRY_SECONDS = 0.0
        self.addCleanup(self.restore_retry)
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def restore_retry(self):
        devlink.RETRY_SECONDS = self.saved_retry

    def kernel(self, size=40000):
        return (b"\x7fELF" + bytes(range(256)) * (size // 256 + 1))[:size]

    def hombre_taking_kernels(self, checked, saved):
        """A Hombre that takes a kernel, answers its checks and its SAVE as given."""
        received = []
        size = []

        def answer(plain):
            if plain[0] == devlink.SEND_BEGIN:
                kind, bytes_, path_len = struct.unpack("<BIH", plain[1:8])
                self.assertEqual((kind, path_len, len(plain)), (1, 0, 8))
                size.append(bytes_)
                return [done(devlink.SEND_BEGIN, 0)]
            if plain[0] == devlink.SEND_DATA:
                received.append(len(plain) - 1)
                return [checked(size[0])] if sum(received) == size[0] else []
            if plain[0] == devlink.SAVE:
                return [saved(plain[1], size[0] if size else 0)]
            return []
        return answer, received

    def test_install_sends_the_kernel_then_saves_it(self):
        data = self.kernel()
        answer, received = self.hombre_taking_kernels(
            lambda n: done(devlink.SEND_DATA, n), lambda what, n: done(devlink.SAVE, n))
        link, hombre = self.connect(answer)
        devlink.send_kernel(link, data, 5)
        self.assertEqual(devlink.save_slot(link, 1, 5), len(data))
        self.assertEqual(sum(received), len(data))
        self.assertEqual([m[0] for m in hombre.received],
                         [devlink.SEND_BEGIN] + [devlink.SEND_DATA] * 3 + [devlink.SAVE])
        self.assertEqual(hombre.received[-1], bytes([devlink.SAVE, 1]))

    def test_a_slow_reader_does_not_time_the_send_out(self):
        # The wait before the send leaves the short wait slice on the socket.
        saved = devlink.WAIT_SLICE
        devlink.WAIT_SLICE = 0.05
        self.addCleanup(setattr, devlink, "WAIT_SLICE", saved)
        data = self.kernel(3 << 20)
        answer, received = self.hombre_taking_kernels(
            lambda n: done(devlink.SEND_DATA, n), lambda what, n: done(devlink.SAVE, n))
        slept = []

        def slow(plain):
            if plain[0] == devlink.SEND_DATA and not slept:
                slept.append(True)
                time.sleep(0.6)
            return answer(plain)

        link, _ = self.connect(slow)
        link.sock.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 4096)
        devlink.send_kernel(link, data, 5)
        self.assertEqual(sum(received), len(data))

    def test_a_refused_kernel_is_not_saved(self):
        answer, _ = self.hombre_taking_kernels(
            lambda n: failed(devlink.SEND_DATA, b"not a kernel ELF"),
            lambda what, n: done(devlink.SAVE, n))
        link, hombre = self.connect(answer)
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.send_kernel(link, self.kernel(), 5)
        self.assertEqual(str(raised.exception), "Hombre refused the kernel: not a kernel ELF.")
        self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)
        self.assertNotIn(devlink.SAVE, [m[0] for m in hombre.received])

    def test_a_failed_save_says_why(self):
        def answer(plain):
            return [failed(devlink.SAVE, b"no room on the stick for HOMBRE.KRN (12.5 MiB)")]

        link, _ = self.connect(answer)
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.save_slot(link, 0, 5)
        self.assertEqual(str(raised.exception), "no room on the stick for HOMBRE.KRN (12.5 MiB)")

    def test_save_waits_while_hombre_is_not_ready(self):
        asked = []

        def answer(plain):
            asked.append(plain)
            if len(asked) < 3:
                return [failed(devlink.SAVE, b"not ready")]
            return [done(devlink.SAVE, 5199800)]

        link, _ = self.connect(answer)
        self.assertEqual(devlink.save_slot(link, 0, 5), 5199800)
        self.assertEqual(asked, [bytes([devlink.SAVE, 0])] * 3)

    def test_clearing_and_rebooting_name_what_they_ask(self):
        def answer(plain):
            if plain[0] == devlink.SAVE:
                return [done(devlink.SAVE, 0)]
            return [done(devlink.REBOOT, 0)]

        link, hombre = self.connect(answer)
        self.assertEqual(devlink.save_slot(link, 2, 5), 0)
        devlink.reboot(link, False, 5)
        devlink.reboot(link, True, 5)
        self.assertEqual(hombre.received, [bytes([devlink.SAVE, 2]),
                                           bytes([devlink.REBOOT, 0]),
                                           bytes([devlink.REBOOT, 1])])

    def test_a_busy_hombre_refuses_the_reboot(self):
        link, _ = self.connect(lambda plain: [failed(devlink.REBOOT, b"busy")])
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.reboot(link, True, 5)
        self.assertEqual(str(raised.exception), "busy")

    def test_boot_sends_the_kernel_then_starts_it(self):
        data = self.kernel()
        answer, _ = self.hombre_taking_kernels(lambda n: done(devlink.SEND_DATA, n),
                                               lambda what, n: done(devlink.SAVE, n))

        def answer_boot(plain):
            if plain[0] == devlink.BOOT:
                return [done(devlink.BOOT, 0)]
            return answer(plain)

        link, hombre = self.connect(answer_boot)
        devlink.send_kernel(link, data, 5)
        devlink.start_kernel(link)
        self.assertEqual(hombre.received[-1], bytes([devlink.BOOT]))
        self.assertNotIn(devlink.SAVE, [m[0] for m in hombre.received])

    def test_a_kernel_that_cannot_start_says_why(self):
        link, _ = self.connect(lambda plain: [failed(
            devlink.BOOT, b"a disk image lies where the new kernel goes; eject DF0: first")])
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.start_kernel(link)
        self.assertIn("eject DF0: first", str(raised.exception))

    def test_boot_waits_for_the_kernel_to_answer(self):
        saved = devlink.BOOT_RETRY_SECONDS, devlink.open_link
        devlink.BOOT_RETRY_SECONDS = 0.0

        def restore():
            devlink.BOOT_RETRY_SECONDS, devlink.open_link = saved
        self.addCleanup(restore)

        class Answered:
            def __init__(self, crc):
                self.welcome = (0, 1, 1000, crc, "hombre", "")

            def close(self):
                pass

        tries = []

        def open_link(args, config):
            tries.append(1)
            if len(tries) < 3:
                raise devlink.ToolError("Connection refused", devlink.EXIT_CONNECT)
            return Answered(0 if len(tries) == 3 else 0x1234ABCD)

        devlink.open_link = open_link
        self.assertEqual(devlink.running_kernel(None, None, 5), 0x1234ABCD)
        self.assertEqual(len(tries), 4)

        def never(args, config):
            raise devlink.ToolError("Connection refused.", devlink.EXIT_CONNECT)

        devlink.open_link = never
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.running_kernel(None, None, 0)
        self.assertEqual(str(raised.exception),
                         "Hombre did not come back within 0 s: Connection refused")
        self.assertEqual(raised.exception.code, devlink.EXIT_CONNECT)

    def test_kernels_are_checked_before_sending(self):
        not_elf = self.folder / "kernel.bin"
        not_elf.write_bytes(b"MZ" + bytes(100))
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.kernel_image(str(not_elf))
        self.assertIn("is not an ELF file", str(raised.exception))
        big = self.folder / "big.elf"
        with open(big, "wb") as f:
            f.write(b"\x7fELF")
            f.truncate(devlink.MAX_TRANSFER + 1)
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.kernel_image(str(big))
        self.assertIn("a kernel is at most", str(raised.exception))
        with self.assertRaises(devlink.ToolError):
            devlink.kernel_image(str(self.folder / "missing.elf"))
        # A bad file fails before any connection is tried.
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc = devlink.main(["--config", str(self.folder / "cfg"), "install", str(not_elf)])
        self.assertEqual(rc, devlink.EXIT_FAILED)
        self.assertFalse((self.folder / "cfg").exists())


class LogTest(ScriptedTest):
    def test_log_shows_the_ring_and_ends_at_the_end_mark(self):
        def answer(plain):
            self.assertEqual(plain, bytes([devlink.LOG, 0]))
            return [done(devlink.LOG, 0),
                    bytes([devlink.LOG_TEXT]) + b"Hombre kernel booted\n",
                    bytes([devlink.LOST, 1]) + struct.pack("<I", 1234),
                    bytes([devlink.LOG_TEXT]) + b"caf\xe9\n",
                    done(devlink.LOG, 1)]

        link, _ = self.connect(answer)
        out = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = devlink.log_stream(link, False, 5)
        self.assertEqual(rc, 0)
        self.assertEqual(out.getvalue(), "Hombre kernel booted\ncafé\n")
        self.assertIn("[1234 bytes lost]", err.getvalue())

    def test_follow_runs_until_ctrl_c(self):
        stop = devlink.StopOnCtrlC()

        def answer(plain):
            self.assertEqual(plain, bytes([devlink.LOG, 1]))
            return [done(devlink.LOG, 0), bytes([devlink.LOG_TEXT]) + b"live\n"]

        link, _ = self.connect(answer)
        timer = threading.Timer(0.4, lambda: stop(None, None))
        timer.start()
        out = io.StringIO()
        try:
            with contextlib.redirect_stdout(out):
                with self.assertRaises(KeyboardInterrupt):
                    devlink.log_stream(link, True, 5, stop)
        finally:
            timer.cancel()
        self.assertEqual(out.getvalue(), "live\n")


class KeySpecTest(unittest.TestCase):
    def test_a_key_is_pressed_held_and_released(self):
        self.assertEqual(devlink.parse_key_specs(["f12"], 50, 30),
                         [(0, devlink.IN_KEY_DOWN, 0x45, 0, 0),
                          (50, devlink.IN_KEY_UP, 0x45, 0, 0)])

    def test_a_chord_presses_in_order_and_releases_in_reverse(self):
        self.assertEqual(devlink.parse_key_specs(["ctrl+alt+2"], 50, 30),
                         [(0, devlink.IN_KEY_DOWN, 0xE0, 0, 0),
                          (0, devlink.IN_KEY_DOWN, 0xE2, 0, 0),
                          (0, devlink.IN_KEY_DOWN, 0x1F, 0, 0),
                          (50, devlink.IN_KEY_UP, 0x1F, 0, 0),
                          (0, devlink.IN_KEY_UP, 0xE2, 0, 0),
                          (0, devlink.IN_KEY_UP, 0xE0, 0, 0)])

    def test_down_and_up_keep_a_key_held_between_tokens(self):
        self.assertEqual(devlink.parse_key_specs(["+shift", "a", "-shift"], 50, 30),
                         [(0, devlink.IN_KEY_DOWN, 0xE1, 0, 0),
                          (30, devlink.IN_KEY_DOWN, 0x04, 0, 0),
                          (50, devlink.IN_KEY_UP, 0x04, 0, 0),
                          (30, devlink.IN_KEY_UP, 0xE1, 0, 0)])

    def test_down_and_up_chains_keep_their_written_order(self):
        self.assertEqual(devlink.parse_key_specs(["+ctrl+shift"], 50, 30),
                         [(0, devlink.IN_KEY_DOWN, 0xE0, 0, 0),
                          (0, devlink.IN_KEY_DOWN, 0xE1, 0, 0)])
        self.assertEqual(devlink.parse_key_specs(["-ctrl+shift"], 50, 30),
                         [(0, devlink.IN_KEY_UP, 0xE1, 0, 0),
                          (0, devlink.IN_KEY_UP, 0xE0, 0, 0)])

    def test_a_key_may_name_its_hold(self):
        self.assertEqual(devlink.parse_key_specs(["f12:500"], 50, 30),
                         [(0, devlink.IN_KEY_DOWN, 0x45, 0, 0),
                          (500, devlink.IN_KEY_UP, 0x45, 0, 0)])
        self.assertEqual(devlink.parse_key_specs(["ctrl+a:80"], 50, 30),
                         [(0, devlink.IN_KEY_DOWN, 0xE0, 0, 0),
                          (0, devlink.IN_KEY_DOWN, 0x04, 0, 0),
                          (80, devlink.IN_KEY_UP, 0x04, 0, 0),
                          (0, devlink.IN_KEY_UP, 0xE0, 0, 0)])

    def test_amiga_codes_pick_the_pc_key_of_that_raw_code(self):
        self.assertEqual(devlink.parse_key_specs(["amiga:5f"], 50, 30),
                         [(0, devlink.IN_KEY_DOWN, 0x49, 0, 0),
                          (50, devlink.IN_KEY_UP, 0x49, 0, 0)])
        for code, usage in (("63", 0xE0), ("60", 0xE1), ("64", 0xE2), ("66", 0xE3)):
            with self.subTest(code=code):
                events = devlink.parse_key_specs(["amiga:" + code], 50, 30)
                self.assertEqual(events[0][2], usage)
        events = devlink.parse_key_specs(["amiga:5f:70"], 50, 30)
        self.assertEqual(events[1], (70, devlink.IN_KEY_UP, 0x49, 0, 0))
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.parse_key_specs(["amiga:fe"], 50, 30)
        self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)

    def test_key_names_are_case_insensitive(self):
        self.assertEqual(devlink.parse_key_specs(["F12"], 50, 30),
                         devlink.parse_key_specs(["f12"], 50, 30))
        self.assertEqual(devlink.parse_key_specs(["Ctrl+A"], 50, 30),
                         [(0, devlink.IN_KEY_DOWN, 0xE0, 0, 0),
                          (0, devlink.IN_KEY_DOWN, 0x04, 0, 0),
                          (50, devlink.IN_KEY_UP, 0x04, 0, 0),
                          (0, devlink.IN_KEY_UP, 0xE0, 0, 0)])

    def test_unknown_or_bad_keys_fail_with_exit_one(self):
        for token, text in (("foo", "unknown key 'foo'"),
                            ("ctrl+foo", "unknown key 'foo'"),
                            ("f12:abc", "bad key spec 'f12:abc'"),
                            ("+a:100", "a hold needs a press")):
            with self.subTest(token=token):
                with self.assertRaises(devlink.ToolError) as raised:
                    devlink.parse_key_specs([token], 50, 30)
                self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)
                self.assertIn(text, str(raised.exception))

    def test_a_long_hold_is_carried_by_wait_events(self):
        events = devlink.parse_key_specs(["f12:140000"], 50, 30)
        self.assertEqual(events[0], (0, devlink.IN_KEY_DOWN, 0x45, 0, 0))
        self.assertEqual([event[1] for event in events],
                         [devlink.IN_KEY_DOWN, devlink.IN_WAIT, devlink.IN_WAIT,
                          devlink.IN_KEY_UP])
        self.assertTrue(all(0 <= event[0] <= 65535 for event in events))
        self.assertEqual(sum(event[0] for event in events[1:]), 140000)

    def test_a_long_gap_is_carried_by_wait_events(self):
        events = devlink.parse_key_specs(["a", "b"], 40, 70000)
        self.assertEqual(events[2], (65535, devlink.IN_WAIT, 0, 0, 0))
        self.assertEqual(events[3], (4465, devlink.IN_KEY_DOWN, 0x05, 0, 0))
        self.assertEqual(sum(event[0] for event in events[2:4]), 70000)

    def test_gaps_fall_between_keys_and_the_first_event_starts_at_zero(self):
        self.assertEqual(devlink.parse_key_specs(["a", "b"], 40, 10),
                         [(0, devlink.IN_KEY_DOWN, 0x04, 0, 0),
                          (40, devlink.IN_KEY_UP, 0x04, 0, 0),
                          (10, devlink.IN_KEY_DOWN, 0x05, 0, 0),
                          (40, devlink.IN_KEY_UP, 0x05, 0, 0)])

    def test_options_only_lead_the_tokens(self):
        options, rest = devlink.split_options(
            ["--", "--hold", "40", "a", "--gap", "10"], devlink.KEY_OPTIONS)
        self.assertEqual((options["--hold"], options["--gap"]), (40, 30))
        self.assertEqual(rest, ["a", "--gap", "10"])
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.parse_key_specs(rest, 50, 30)
        self.assertEqual(str(raised.exception), "unknown key '--gap'")


class TypeTest(unittest.TestCase):
    def test_swedish_layout_types_shifted_characters(self):
        events = devlink.build_type_events("echo Link:test/1=(ok)", "se", False, 30, 30)
        self.assertEqual(key_strokes(events), [
            (0x08, ()), (0x06, ()), (0x0B, ()), (0x12, ()), (0x2C, ()),
            (0x0F, (0xE1,)), (0x0C, ()), (0x11, ()), (0x0E, ()),
            (0x37, (0xE1,)), (0x17, ()), (0x08, ()), (0x16, ()), (0x17, ()),
            (0x24, (0xE1,)), (0x1E, ()), (0x27, (0xE1,)), (0x25, (0xE1,)),
            (0x12, ()), (0x0E, ()), (0x26, (0xE1,))])

    def test_swedish_layout_types_altgr_characters(self):
        events = devlink.build_type_events("@~{", "se", False, 30, 30)
        self.assertEqual(key_strokes(events),
                         [(0x1F, (0xE6,)), (0x30, (0xE6,)), (0x24, (0xE6,))])

    def test_swedish_letters_and_the_micro_sign(self):
        events = devlink.build_type_events("åäöÅµ", "se", False, 30, 30)
        self.assertEqual(key_strokes(events),
                         [(0x2F, ()), (0x34, ()), (0x33, ()), (0x2F, (0xE1,)),
                          (0x10, (0xE6,))])

    def test_each_character_presses_modifiers_around_its_key(self):
        self.assertEqual(devlink.build_type_events("A", "se", False, 30, 30),
                         [(0, devlink.IN_KEY_DOWN, 0xE1, 0, 0),
                          (0, devlink.IN_KEY_DOWN, 0x04, 0, 0),
                          (30, devlink.IN_KEY_UP, 0x04, 0, 0),
                          (0, devlink.IN_KEY_UP, 0xE1, 0, 0)])
        self.assertEqual(devlink.build_type_events("ab", "se", False, 30, 30),
                         [(0, devlink.IN_KEY_DOWN, 0x04, 0, 0),
                          (30, devlink.IN_KEY_UP, 0x04, 0, 0),
                          (30, devlink.IN_KEY_DOWN, 0x05, 0, 0),
                          (30, devlink.IN_KEY_UP, 0x05, 0, 0)])

    def test_newline_tab_and_enter(self):
        self.assertEqual(devlink.unescape("a\\nb\\tc\\\\d"), "a\nb\tc\\d")
        strokes = key_strokes(devlink.build_type_events("a\nb", "se", False, 30, 30))
        self.assertEqual([usage for usage, _ in strokes], [0x04, 0x28, 0x05])
        strokes = key_strokes(devlink.build_type_events("a\tb", "us", False, 30, 30))
        self.assertEqual([usage for usage, _ in strokes], [0x04, 0x2B, 0x05])
        events = devlink.build_type_events("x", "se", True, 30, 5)
        self.assertEqual(events[-2:], [(5, devlink.IN_KEY_DOWN, 0x28, 0, 0),
                                       (30, devlink.IN_KEY_UP, 0x28, 0, 0)])

    def test_untypeable_characters_fail_with_the_keymap_named(self):
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.build_type_events("é", "se", False, 30, 30)
        self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)
        self.assertEqual(str(raised.exception), "cannot type 'é' with the se keymap")
        with self.assertRaises(devlink.ToolError) as raised:
            devlink.build_type_events("€", "us", False, 30, 30)
        self.assertEqual(str(raised.exception), "cannot type '€' with the us keymap")

    def test_us_layout_types_its_printable_characters(self):
        self.assertEqual(set(devlink.US_CHARS), {chr(code) for code in range(0x20, 0x7F)})
        events = devlink.build_type_events("Hello, World! {x}", "us", False, 30, 30)
        self.assertEqual(key_strokes(events), [
            (0x0B, (0xE1,)), (0x08, ()), (0x0F, ()), (0x0F, ()), (0x12, ()),
            (0x36, ()), (0x2C, ()), (0x1A, (0xE1,)), (0x12, ()), (0x15, ()),
            (0x0F, ()), (0x07, ()), (0x1E, (0xE1,)), (0x2C, ()),
            (0x2F, (0xE1,)), (0x1B, ()), (0x30, (0xE1,))])


class InputTest(ScriptedTest):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.config = os.path.join(folder.name, "cfg")

    def answer_input(self, plain):
        self.assertEqual(plain[0], devlink.INPUT)
        return [done(devlink.INPUT, (len(plain) - 1) // 8)]

    def run_tool(self, link, argv):
        saved = devlink.open_link
        devlink.open_link = lambda args, config: link
        out, err = io.StringIO(), io.StringIO()
        try:
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                rc = devlink.main(["--config", self.config] + argv)
        finally:
            devlink.open_link = saved
        return rc, out.getvalue(), err.getvalue()

    def test_done_ends_with_exit_zero_and_no_output(self):
        link, hombre = self.connect(self.answer_input)
        rc, out, err = self.run_tool(link, ["key", "f12"])
        self.assertEqual((rc, out, err), (devlink.EXIT_OK, "", ""))
        self.assertEqual(input_events(hombre.received[0]),
                         [(0, devlink.IN_KEY_DOWN, 0x45, 0, 0),
                          (50, devlink.IN_KEY_UP, 0x45, 0, 0)])

    def test_input_message_has_the_wire_layout(self):
        link, hombre = self.connect(self.answer_input)
        events = devlink.parse_key_specs(["a", "b"], 40, 10)
        devlink.send_input(link, events, 5)
        self.assertEqual(hombre.received[0],
                         bytes([devlink.INPUT]) +
                         struct.pack("<HBBhh", 0, devlink.IN_KEY_DOWN, 0x04, 0, 0) +
                         struct.pack("<HBBhh", 40, devlink.IN_KEY_UP, 0x04, 0, 0) +
                         struct.pack("<HBBhh", 10, devlink.IN_KEY_DOWN, 0x05, 0, 0) +
                         struct.pack("<HBBhh", 40, devlink.IN_KEY_UP, 0x05, 0, 0))

    def test_failed_busy_is_exit_five(self):
        link, _ = self.connect(lambda plain: [failed(devlink.INPUT, b"busy")])
        rc, out, err = self.run_tool(link, ["key", "f12"])
        self.assertEqual((rc, out, err), (devlink.EXIT_BUSY, "", "busy\n"))

    def test_other_refusals_are_exit_one_with_their_text(self):
        link, _ = self.connect(
            lambda plain: [failed(devlink.INPUT, b"more than six keys down")])
        rc, out, err = self.run_tool(link, ["key", "f12"])
        self.assertEqual((rc, out, err),
                         (devlink.EXIT_FAILED, "", "more than six keys down\n"))

    def test_a_done_for_another_request_is_a_protocol_error(self):
        link, _ = self.connect(lambda plain: [done(devlink.RUN, 1)])
        rc, out, err = self.run_tool(link, ["key", "f12"])
        self.assertEqual(rc, devlink.EXIT_PROTOCOL)
        self.assertEqual(out, "")
        self.assertIn("DONE", err)

    def test_an_old_kernel_is_refused_before_sending(self):
        old = H(WELCOME_PLAIN)
        old = old[:2] + struct.pack("<H", 1) + old[4:]
        link, hombre = self.connect(self.answer_input, welcome=old)
        rc, out, err = self.run_tool(link, ["key", "f12"])
        self.assertEqual(rc, devlink.EXIT_FAILED)
        self.assertEqual(out, "")
        self.assertEqual(err, "Hombre's kernel takes no input over the link: "
                             "boot a newer one.\n")
        self.assertEqual(hombre.received, [])

    def test_many_events_split_into_full_input_messages(self):
        counts = []

        def answer(plain):
            counts.append((len(plain) - 1) // 8)
            if len(counts) < 3:
                readable, _, _ = select.select([hombre.sock], [], [], 0.05)
                self.assertEqual(readable, [], "next INPUT came before DONE")
            return [done(devlink.INPUT, counts[-1])]

        link, hombre = self.connect(answer)
        events = [(0, devlink.IN_KEY_DOWN, 0x04, 0, 0)] * 5000
        devlink.send_input(link, events, 5)
        self.assertEqual(counts, [2047, 2047, 906])
        self.assertEqual([message[0] for message in hombre.received],
                         [devlink.INPUT] * 3)

    def test_a_long_play_pings_while_waiting(self):
        saved = devlink.PING_SECONDS, devlink.WAIT_SLICE
        devlink.PING_SECONDS = 0.05
        devlink.WAIT_SLICE = 0.02

        def restore():
            devlink.PING_SECONDS, devlink.WAIT_SLICE = saved
        self.addCleanup(restore)
        pc_sock, hombre_sock = socket.socketpair()
        pc_sock.settimeout(5)
        hombre = DelayedHombre(hombre_sock, 0.3)
        hombre.start()
        link = devlink.Link.connect_sock(pc_sock, key(PC_STATIC), key(PC_EPHEMERAL))
        link.welcome = devlink.parse_welcome(link.recv())

        def finish():
            link.close()
            hombre.join(5)
            if hombre.error is not None:
                raise hombre.error
        self.addCleanup(finish)
        devlink.send_input(link, [(0, devlink.IN_KEY_DOWN, 0x45, 0, 0)], 5)
        link.close()
        hombre.join(5)
        self.assertIsNone(hombre.error)
        self.assertIn(devlink.PING, [message[0] for message in hombre.received])

    def test_key_list_prints_every_row_without_connecting(self):
        saved = devlink.open_link
        devlink.open_link = lambda args, config: self.fail("--list connected")
        self.addCleanup(setattr, devlink, "open_link", saved)
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = devlink.main(["--config", self.config, "key", "--list"])
        self.assertEqual((rc, err.getvalue()), (devlink.EXIT_OK, ""))
        lines = out.getvalue().splitlines()
        self.assertEqual(len(lines), len(devlink.KEYS))
        self.assertIn("f12  0x45  -", lines)
        self.assertIn("ret, enter, return  0x28  44", lines)
        self.assertFalse(Path(self.config).exists())

    def test_key_help_prints_help_and_exits_zero(self):
        for option in ("--help", "-h"):
            with self.subTest(option=option):
                out = io.StringIO()
                with contextlib.redirect_stdout(out):
                    rc = devlink.main(["--config", self.config, "key", option])
                self.assertEqual(rc, devlink.EXIT_OK)
                self.assertIn("HID", out.getvalue())
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = devlink.main(["--config", self.config, "type", "--help"])
        self.assertEqual(rc, devlink.EXIT_OK)
        self.assertIn("keymap", out.getvalue())

    def test_dash_tokens_reach_the_command(self):
        link, hombre = self.connect(self.answer_input)
        rc, out, err = self.run_tool(link, ["key", "-shift"])
        self.assertEqual((rc, out, err), (devlink.EXIT_OK, "", ""))
        self.assertEqual(input_events(hombre.received[0]),
                         [(0, devlink.IN_KEY_UP, 0xE1, 0, 0)])
        link, hombre = self.connect(self.answer_input)
        rc, out, err = self.run_tool(link, ["type", "-10"])
        self.assertEqual((rc, out, err), (devlink.EXIT_OK, "", ""))
        self.assertEqual(key_strokes(input_events(hombre.received[0])),
                         [(0x38, ()), (0x1E, ()), (0x27, ())])

    def test_bad_keys_and_text_fail_before_connecting(self):
        saved = devlink.open_link
        calls = []

        def connect(args, config):
            calls.append(1)
            raise AssertionError("connected")
        devlink.open_link = connect
        self.addCleanup(setattr, devlink, "open_link", saved)
        cases = [
            (["key", "foo"], "unknown key 'foo'"),
            (["key"], "key needs a key"),
            (["key", "--hold", "abc", "a"], "'abc' is not a number"),
            (["type", "é"], "cannot type 'é' with the se keymap"),
            (["type", "--keymap", "us", "é"], "cannot type 'é' with the us keymap"),
            (["type"], "type needs text"),
        ]
        for argv, text in cases:
            with self.subTest(argv=argv):
                err = io.StringIO()
                with contextlib.redirect_stdout(io.StringIO()), \
                        contextlib.redirect_stderr(err):
                    rc = devlink.main(["--config", self.config] + argv)
                self.assertEqual(rc, devlink.EXIT_FAILED)
                self.assertIn(text, err.getvalue())
        self.assertEqual(calls, [])
        self.assertFalse(Path(self.config).exists())

    def test_type_command_sends_typed_characters(self):
        link, hombre = self.connect(self.answer_input)
        rc, out, err = self.run_tool(
            link, ["type", "--hold", "20", "--gap", "10", "--enter", "a\\nb"])
        self.assertEqual((rc, out, err), (devlink.EXIT_OK, "", ""))
        events = input_events(hombre.received[0])
        self.assertEqual(key_strokes(events),
                         [(0x04, ()), (0x28, ()), (0x05, ()), (0x28, ())])
        self.assertEqual([event[0] for event in events],
                         [0, 20, 10, 20, 10, 20, 10, 20])

    def test_type_keymap_option_selects_the_layout(self):
        link, hombre = self.connect(self.answer_input)
        rc, out, err = self.run_tool(link, ["type", "--keymap", "us", "{x}"])
        self.assertEqual((rc, out, err), (devlink.EXIT_OK, "", ""))
        self.assertEqual(key_strokes(input_events(hombre.received[0])),
                         [(0x2F, (0xE1,)), (0x1B, ()), (0x30, (0xE1,))])

    def input_of(self, argv):
        """The INPUT events a command sent, checked to succeed with one message."""
        link, hombre = self.connect(self.answer_input)
        rc, out, err = self.run_tool(link, argv)
        self.assertEqual((rc, out, err), (devlink.EXIT_OK, "", ""))
        self.assertEqual(len(hombre.received), 1)
        return input_events(hombre.received[0])

    def test_mouse_moves_by_counts(self):
        self.assertEqual(self.input_of(["mouse", "40", "-10"]),
                         [(0, devlink.IN_MOVE, 0, 40, -10)])
        self.assertEqual(self.input_of(["mouse", "-5", "7"]),
                         [(0, devlink.IN_MOVE, 0, -5, 7)])

    def test_mouse_abs_moves_in_pixels_then_clicks(self):
        self.assertEqual(self.input_of(["mouse", "--abs", "363", "18", "left"]),
                         [(0, devlink.IN_MOVE_TO, 0, 363, 18),
                          (30, devlink.IN_BUTTON_DOWN, 0, 0, 0),
                          (60, devlink.IN_BUTTON_UP, 0, 0, 0)])

    def test_mouse_clicks_any_button_in_order(self):
        self.assertEqual(self.input_of(["mouse", "left", "right", "middle"]),
                         [(0, devlink.IN_BUTTON_DOWN, 0, 0, 0),
                          (60, devlink.IN_BUTTON_UP, 0, 0, 0),
                          (30, devlink.IN_BUTTON_DOWN, 1, 0, 0),
                          (60, devlink.IN_BUTTON_UP, 1, 0, 0),
                          (30, devlink.IN_BUTTON_DOWN, 2, 0, 0),
                          (60, devlink.IN_BUTTON_UP, 2, 0, 0)])

    def test_mouse_double_clicks_80_ms_apart(self):
        self.assertEqual(self.input_of(["mouse", "double"]),
                         [(0, devlink.IN_BUTTON_DOWN, 0, 0, 0),
                          (60, devlink.IN_BUTTON_UP, 0, 0, 0),
                          (80, devlink.IN_BUTTON_DOWN, 0, 0, 0),
                          (60, devlink.IN_BUTTON_UP, 0, 0, 0)])

    def test_mouse_drag_holds_the_button_across_parts(self):
        self.assertEqual(
            self.input_of(["mouse", "--abs", "100", "50", "+left", "move:200,0", "-left"]),
            [(0, devlink.IN_MOVE_TO, 0, 100, 50),
             (30, devlink.IN_BUTTON_DOWN, 0, 0, 0),
             (30, devlink.IN_MOVE, 0, 200, 0),
             (30, devlink.IN_BUTTON_UP, 0, 0, 0)])

    def test_mouse_wheel_notches(self):
        self.assertEqual(self.input_of(["mouse", "wheel:-3"]),
                         [(0, devlink.IN_WHEEL, 0, -3, 0)])
        events = self.input_of(["mouse", "wheel:70000"])
        self.assertEqual([event[1] for event in events], [devlink.IN_WHEEL] * 3)
        self.assertEqual(sum(event[3] for event in events), 70000)
        self.assertTrue(all(abs(event[3]) <= 32767 for event in events))

    def test_mouse_large_moves_split_without_gaps(self):
        self.assertEqual(self.input_of(["mouse", "70000", "0"]),
                         [(0, devlink.IN_MOVE, 0, 32767, 0),
                          (0, devlink.IN_MOVE, 0, 32767, 0),
                          (0, devlink.IN_MOVE, 0, 4466, 0)])
        events = self.input_of(["mouse", "move:-70000,0"])
        self.assertEqual([event[3] for event in events], [-32767, -32767, -4466])
        self.assertEqual([event[0] for event in events], [0, 0, 0])

    def test_mouse_click_hold_and_options(self):
        self.assertEqual(self.input_of(["mouse", "left:500"]),
                         [(0, devlink.IN_BUTTON_DOWN, 0, 0, 0),
                          (500, devlink.IN_BUTTON_UP, 0, 0, 0)])
        self.assertEqual(self.input_of(["mouse", "--hold", "200", "left"]),
                         [(0, devlink.IN_BUTTON_DOWN, 0, 0, 0),
                          (200, devlink.IN_BUTTON_UP, 0, 0, 0)])
        self.assertEqual(self.input_of(["mouse", "--gap", "10", "left", "right"]),
                         [(0, devlink.IN_BUTTON_DOWN, 0, 0, 0),
                          (60, devlink.IN_BUTTON_UP, 0, 0, 0),
                          (10, devlink.IN_BUTTON_DOWN, 1, 0, 0),
                          (60, devlink.IN_BUTTON_UP, 1, 0, 0)])

    def test_mouse_actions_are_case_insensitive(self):
        self.assertEqual(self.input_of(["mouse", "LEFT"]), self.input_of(["mouse", "left"]))
        self.assertEqual(self.input_of(["mouse", "WHEEL:-3"]),
                         [(0, devlink.IN_WHEEL, 0, -3, 0)])
        self.assertEqual(self.input_of(["mouse", "Move:10,20"]),
                         [(0, devlink.IN_MOVE, 0, 10, 20)])
        self.assertEqual(self.input_of(["mouse", "--abs", "100", "50", "To:200,60"]),
                         [(0, devlink.IN_MOVE_TO, 0, 100, 50),
                          (30, devlink.IN_MOVE_TO, 0, 200, 60)])

    def test_bad_mouse_and_joy_tokens_fail_before_connecting(self):
        saved = devlink.open_link
        calls = []

        def connect(args, config):
            calls.append(1)
            raise AssertionError("connected")
        devlink.open_link = connect
        self.addCleanup(setattr, devlink, "open_link", saved)
        cases = [
            (["mouse"], "mouse needs a move or an action"),
            (["mouse", "40"], "mouse needs both X and Y"),
            (["mouse", "foo"], "unknown mouse action 'foo'"),
            (["mouse", "left:abc"], "bad mouse action 'left:abc'"),
            (["mouse", "--abs", "-1", "5"], "--abs needs positions of 0 or more"),
            (["mouse", "--abs", "40000", "5"], "--abs needs positions of 0 or more"),
            (["mouse", "to:-1,5"], "to needs positions of 0 or more"),
            (["joy"], "the port is 1 or 2"),
            (["joy", "3", "up"], "the port is 1 or 2"),
            (["joy", "2"], "joy needs an action"),
            (["joy", "1", "foo"], "unknown joystick action 'foo'"),
            (["joy", "1", "up:abc"], "bad joystick action 'up:abc'"),
            (["joy", "2", "unplug"], "only port 1 can be unplugged"),
        ]
        for argv, text in cases:
            with self.subTest(argv=argv):
                err = io.StringIO()
                with contextlib.redirect_stdout(io.StringIO()), \
                        contextlib.redirect_stderr(err):
                    rc = devlink.main(["--config", self.config] + argv)
                self.assertEqual(rc, devlink.EXIT_FAILED)
                self.assertIn(text, err.getvalue())
        self.assertEqual(calls, [])
        self.assertFalse(Path(self.config).exists())

    def test_mouse_and_joy_help_print_help_and_exit_zero(self):
        saved = devlink.open_link
        devlink.open_link = lambda args, config: self.fail("--help connected")
        self.addCleanup(setattr, devlink, "open_link", saved)
        for command, words in (("mouse", ("counts", "corner", "wheel", "version 2")),
                               ("joy", ("JOY0DAT", "JOY1DAT", "POTGOR", "chips",
                                        "version 2"))):
            for option in ("--help", "-h"):
                with self.subTest(command=command, option=option):
                    out, err = io.StringIO(), io.StringIO()
                    with contextlib.redirect_stdout(out), \
                            contextlib.redirect_stderr(err):
                        rc = devlink.main(["--config", self.config, command, option])
                    self.assertEqual((rc, err.getvalue()), (devlink.EXIT_OK, ""))
                    help_text = " ".join(out.getvalue().split())
                    for word in words:
                        self.assertIn(word, help_text)
        self.assertFalse(Path(self.config).exists())

    def test_joy_switch_codes_on_both_ports(self):
        names = ["up", "down", "left", "right", "fire", "fire2"]
        for port in (1, 2):
            for number, name in enumerate(names):
                with self.subTest(port=port, switch=name):
                    code = (port << 4) | number
                    self.assertEqual(self.input_of(["joy", str(port), name]),
                                     [(0, devlink.IN_STICK_DOWN, code, 0, 0),
                                      (100, devlink.IN_STICK_UP, code, 0, 0)])

    def test_joy_chord_presses_in_order_and_releases_in_reverse(self):
        self.assertEqual(self.input_of(["joy", "1", "up+fire"]),
                         [(0, devlink.IN_STICK_DOWN, (1 << 4) | 0, 0, 0),
                          (0, devlink.IN_STICK_DOWN, (1 << 4) | 4, 0, 0),
                          (100, devlink.IN_STICK_UP, (1 << 4) | 4, 0, 0),
                          (0, devlink.IN_STICK_UP, (1 << 4) | 0, 0, 0)])

    def test_joy_down_only_and_up_only_chords(self):
        self.assertEqual(self.input_of(["joy", "1", "+left+fire"]),
                         [(0, devlink.IN_STICK_DOWN, (1 << 4) | 2, 0, 0),
                          (0, devlink.IN_STICK_DOWN, (1 << 4) | 4, 0, 0)])
        self.assertEqual(self.input_of(["joy", "1", "-left+fire"]),
                         [(0, devlink.IN_STICK_UP, (1 << 4) | 4, 0, 0),
                          (0, devlink.IN_STICK_UP, (1 << 4) | 2, 0, 0)])
        self.assertEqual(self.input_of(["joy", "2", "+left"]),
                         [(0, devlink.IN_STICK_DOWN, (2 << 4) | 2, 0, 0)])
        self.assertEqual(self.input_of(["joy", "2", "-fire"]),
                         [(0, devlink.IN_STICK_UP, (2 << 4) | 4, 0, 0)])

    def test_joy_release_lifts_all_six_switches(self):
        for port in (1, 2):
            with self.subTest(port=port):
                self.assertEqual(self.input_of(["joy", str(port), "release"]),
                                 [(0, devlink.IN_STICK_UP, (port << 4) | switch, 0, 0)
                                  for switch in range(6)])

    def test_joy_unplug_is_port_1_only(self):
        self.assertEqual(self.input_of(["joy", "1", "unplug"]),
                         [(0, devlink.IN_UNPLUG, 1, 0, 0)])

    def test_joy_holds_gaps_and_case_do_not_matter(self):
        self.assertEqual(self.input_of(["joy", "1", "up", "fire"]),
                         [(0, devlink.IN_STICK_DOWN, (1 << 4) | 0, 0, 0),
                          (100, devlink.IN_STICK_UP, (1 << 4) | 0, 0, 0),
                          (60, devlink.IN_STICK_DOWN, (1 << 4) | 4, 0, 0),
                          (100, devlink.IN_STICK_UP, (1 << 4) | 4, 0, 0)])
        self.assertEqual(self.input_of(["joy", "1", "FIRE2:300"]),
                         [(0, devlink.IN_STICK_DOWN, (1 << 4) | 5, 0, 0),
                          (300, devlink.IN_STICK_UP, (1 << 4) | 5, 0, 0)])
        self.assertEqual(self.input_of(["joy", "1", "UP+FIRE:300"]),
                         [(0, devlink.IN_STICK_DOWN, (1 << 4) | 0, 0, 0),
                          (0, devlink.IN_STICK_DOWN, (1 << 4) | 4, 0, 0),
                          (300, devlink.IN_STICK_UP, (1 << 4) | 4, 0, 0),
                          (0, devlink.IN_STICK_UP, (1 << 4) | 0, 0, 0)])
        self.assertEqual(
            self.input_of(["joy", "--hold", "40", "--gap", "10", "1", "up", "fire"]),
            [(0, devlink.IN_STICK_DOWN, (1 << 4) | 0, 0, 0),
             (40, devlink.IN_STICK_UP, (1 << 4) | 0, 0, 0),
             (10, devlink.IN_STICK_DOWN, (1 << 4) | 4, 0, 0),
             (40, devlink.IN_STICK_UP, (1 << 4) | 4, 0, 0)])

    def test_negative_tokens_survive_main(self):
        self.assertEqual(self.input_of(["mouse", "-10", "-20"]),
                         [(0, devlink.IN_MOVE, 0, -10, -20)])
        self.assertEqual(self.input_of(["joy", "1", "-fire"]),
                         [(0, devlink.IN_STICK_UP, (1 << 4) | 4, 0, 0)])


class ScriptParseTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = folder.name
        self.config = os.path.join(self.dir, "cfg")

    def run_without_link(self, argv, stdin=None):
        saved_open, saved_stdin = devlink.open_link, sys.stdin
        calls = []

        def connect(args, config):
            calls.append(1)
            raise devlink.ToolError("connected", devlink.EXIT_CONNECT)
        devlink.open_link = connect
        if stdin is not None:
            sys.stdin = io.StringIO(stdin)
        out, err = io.StringIO(), io.StringIO()
        try:
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                rc = devlink.main(["--config", self.config] + argv)
        finally:
            devlink.open_link, sys.stdin = saved_open, saved_stdin
        return rc, out.getvalue(), err.getvalue(), len(calls)

    def test_semicolons_comments_and_quoting_split_commands(self):
        commands = devlink.parse_script(
            'key f12 # comment\n'
            'key --hold 100 f12; type "a;b # c"\n'
            "type --keymap us 'dir'\n"
            'key +shift a -shift\n')
        self.assertEqual(commands, [
            (1, ("input", devlink.parse_key_specs(["f12"], devlink.KEY_HOLD_MS,
                                                  devlink.KEY_GAP_MS))),
            (2, ("input", devlink.parse_key_specs(["f12"], 100, devlink.KEY_GAP_MS))),
            (2, ("input", devlink.build_type_events("a;b # c", "se", False,
                                                    devlink.TYPE_HOLD_MS,
                                                    devlink.TYPE_GAP_MS))),
            (3, ("input", devlink.build_type_events("dir", "us", False,
                                                    devlink.TYPE_HOLD_MS,
                                                    devlink.TYPE_GAP_MS))),
            (4, ("input", devlink.parse_key_specs(["+shift", "a", "-shift"],
                                                  devlink.KEY_HOLD_MS,
                                                  devlink.KEY_GAP_MS)))])

    def test_wait_parses_decimal_seconds(self):
        self.assertEqual(devlink.parse_script("wait 0.5"), [(1, ("wait", 0.5))])
        self.assertEqual(devlink.parse_script("wait 25"), [(1, ("wait", 25.0))])
        self.assertEqual(devlink.parse_script("wait 0"), [(1, ("wait", 0.0))])

    def test_errors_name_the_command_line(self):
        cases = [
            ("key a\nkey b\nkey nope\nkey c\n", "line 3: unknown key 'nope'"),
            ("key a\nkey b; bogus\n", "line 2: unknown command 'bogus'"),
            ("foo\n", "line 1: unknown command 'foo'"),
            ("wait abc\n", "line 1: 'abc' is not a number of seconds."),
            ("wait -1\n", "line 1: '-1' is not a number of seconds: give zero or more."),
            ("key --help\n", "line 1: --help is not a script command"),
            ("key -h\n", "line 1: -h is not a script command"),
            ("key --list\n", "line 1: --list is not a script command"),
            ("release now\n", "line 1: release takes no arguments"),
        ]
        for text, message in cases:
            with self.subTest(text=text):
                with self.assertRaises(devlink.ToolError) as raised:
                    devlink.parse_script(text)
                self.assertEqual(str(raised.exception), message)
                self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)

    def test_an_empty_script_is_an_error(self):
        for text in ("", "  \n", "# only a comment\n\n"):
            with self.subTest(text=text):
                with self.assertRaises(devlink.ToolError) as raised:
                    devlink.parse_script(text)
                self.assertEqual(str(raised.exception), "the script is empty")
                self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)

    def test_a_parse_error_connects_and_sends_nothing(self):
        rc, out, err, calls = self.run_without_link(
            ["script", "-e", "key a\nfoo\nkey b\n"])
        self.assertEqual((rc, out, err, calls),
                         (devlink.EXIT_FAILED, "", "line 2: unknown command 'foo'\n", 0))

    def test_eval_file_and_standard_input_run_the_same_script(self):
        path = os.path.join(self.dir, "actions.script")
        Path(path).write_text("key f12\n", encoding="utf-8")
        for argv, stdin in ((["script", "-e", "key f12"], None),
                            (["script", path], None),
                            (["script", "-"], "key f12\n"),
                            (["script"], "key f12\n")):
            with self.subTest(argv=argv):
                rc, out, err, calls = self.run_without_link(argv, stdin)
                self.assertEqual((rc, out, err, calls),
                                 (devlink.EXIT_CONNECT, "", "connected\n", 1))

    def test_eval_and_a_file_together_are_refused(self):
        rc, out, err, calls = self.run_without_link(
            ["script", "-e", "key f12", "actions.script"])
        self.assertEqual((rc, out, calls), (devlink.EXIT_FAILED, "", 0))
        self.assertIn("-e", err)

    def test_an_unreadable_file_is_refused(self):
        missing = os.path.join(self.dir, "missing.script")
        rc, out, err, calls = self.run_without_link(["script", missing])
        self.assertEqual((rc, out, calls), (devlink.EXIT_FAILED, "", 0))
        self.assertTrue(err.startswith("cannot read %s: " % missing))


class ScriptTest(ScriptedTest):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = folder.name
        self.config = os.path.join(self.dir, "cfg")

    def answer_input(self, plain):
        self.assertEqual(plain[0], devlink.INPUT)
        return [done(devlink.INPUT, (len(plain) - 1) // 8)]

    def run_tool(self, link, argv):
        saved = devlink.open_link
        connections = []

        def connect(args, config):
            connections.append(1)
            return link
        devlink.open_link = connect
        out, err = io.StringIO(), io.StringIO()
        try:
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                rc = devlink.main(["--config", self.config] + argv)
        finally:
            devlink.open_link = saved
        return rc, out.getvalue(), err.getvalue(), len(connections)

    def patch_sleep(self):
        slices = []
        saved = devlink.sleep_seconds
        devlink.sleep_seconds = slices.append
        self.addCleanup(setattr, devlink, "sleep_seconds", saved)
        return slices

    def test_a_script_runs_every_command_over_one_connection(self):
        slices = self.patch_sleep()
        link, hombre = self.connect(self.answer_input)
        script = ("key a\n"
                  "wait 1\n"
                  "mouse 5 -5\n"
                  "joy 1 fire\n"
                  "release\n"
                  "type --keymap us 'dir'\n")
        rc, out, err, connections = self.run_tool(link, ["script", "-e", script])
        self.assertEqual((rc, out, err, connections),
                         (devlink.EXIT_OK, "", "", 1))
        self.assertEqual(slices, [1.0])
        self.assertEqual([message[0] for message in hombre.received],
                         [devlink.INPUT] * 5)
        self.assertEqual([input_events(message) for message in hombre.received], [
            devlink.parse_key_specs(["a"], devlink.KEY_HOLD_MS, devlink.KEY_GAP_MS),
            devlink.parse_mouse_specs(["5", "-5"], False, devlink.MOUSE_HOLD_MS,
                                      devlink.MOUSE_GAP_MS),
            devlink.parse_joy_specs(1, ["fire"], devlink.JOY_HOLD_MS,
                                    devlink.JOY_GAP_MS),
            [(0, devlink.IN_RELEASE, 0, 0, 0)],
            devlink.build_type_events("dir", "us", False, devlink.TYPE_HOLD_MS,
                                      devlink.TYPE_GAP_MS)])

    def test_wait_sleeps_in_ping_sized_slices_between_pings(self):
        slices = self.patch_sleep()
        saved_ping = devlink.PING_SECONDS
        devlink.PING_SECONDS = 10.0
        self.addCleanup(setattr, devlink, "PING_SECONDS", saved_ping)
        link, hombre = self.connect(self.answer_input)
        rc, out, err, connections = self.run_tool(
            link, ["script", "-e", "key a; wait 25; key b"])
        self.assertEqual((rc, out, err), (devlink.EXIT_OK, "", ""))
        self.assertEqual(slices, [10.0, 10.0, 5.0])
        self.assertEqual([message[0] for message in hombre.received],
                         [devlink.INPUT, devlink.PING, devlink.PING, devlink.INPUT])

    def test_held_keys_stay_down_across_lines(self):
        link, hombre = self.connect(self.answer_input)
        rc, out, err, connections = self.run_tool(
            link, ["script", "-e", "key +shift\nkey a -shift\n"])
        self.assertEqual((rc, out, err, connections),
                         (devlink.EXIT_OK, "", "", 1))
        self.assertEqual([input_events(message) for message in hombre.received], [
            [(0, devlink.IN_KEY_DOWN, 0xE1, 0, 0)],
            [(0, devlink.IN_KEY_DOWN, 0x04, 0, 0),
             (devlink.KEY_HOLD_MS, devlink.IN_KEY_UP, 0x04, 0, 0),
             (devlink.KEY_GAP_MS, devlink.IN_KEY_UP, 0xE1, 0, 0)]])

    def test_a_busy_failure_names_the_line_and_stops_the_script(self):
        seen = []

        def answer(plain):
            seen.append(plain)
            if len(seen) == 2:
                return [failed(devlink.INPUT, b"busy")]
            return [done(devlink.INPUT, (len(plain) - 1) // 8)]

        link, hombre = self.connect(answer)
        rc, out, err, connections = self.run_tool(
            link, ["script", "-e", "key a\nkey b\nkey c\n"])
        self.assertEqual((rc, out, err, connections),
                         (devlink.EXIT_BUSY, "", "line 2: busy\n", 1))
        self.assertEqual(len(hombre.received), 2)

    def test_an_old_kernel_is_refused_before_sending(self):
        old = H(WELCOME_PLAIN)
        old = old[:2] + struct.pack("<H", 1) + old[4:]
        link, hombre = self.connect(self.answer_input, welcome=old)
        rc, out, err, connections = self.run_tool(link, ["script", "-e", "key f12\n"])
        self.assertEqual((rc, out, connections), (devlink.EXIT_FAILED, "", 1))
        self.assertEqual(err, "line 1: Hombre's kernel takes no input over the link: "
                             "boot a newer one.\n")
        self.assertEqual(hombre.received, [])

    def test_negative_tokens_inside_a_script_reach_the_commands(self):
        link, hombre = self.connect(self.answer_input)
        rc, out, err, connections = self.run_tool(
            link, ["script", "-e", "key -shift; mouse -5 -5"])
        self.assertEqual((rc, out, err, connections),
                         (devlink.EXIT_OK, "", "", 1))
        self.assertEqual([input_events(message) for message in hombre.received], [
            [(0, devlink.IN_KEY_UP, 0xE1, 0, 0)],
            [(0, devlink.IN_MOVE, 0, -5, -5)]])

    def test_release_sends_one_release_event(self):
        link, hombre = self.connect(self.answer_input)
        rc, out, err, connections = self.run_tool(link, ["script", "-e", "release"])
        self.assertEqual((rc, out, err, connections),
                         (devlink.EXIT_OK, "", "", 1))
        self.assertEqual(len(hombre.received), 1)
        self.assertEqual(input_events(hombre.received[0]),
                         [(0, devlink.IN_RELEASE, 0, 0, 0)])

    def test_a_script_file_runs_over_the_link(self):
        path = os.path.join(self.dir, "actions.script")
        Path(path).write_text("key a\n", encoding="utf-8")
        link, hombre = self.connect(self.answer_input)
        rc, out, err, connections = self.run_tool(link, ["script", path])
        self.assertEqual((rc, out, err, connections),
                         (devlink.EXIT_OK, "", "", 1))
        self.assertEqual(input_events(hombre.received[0]),
                         [(0, devlink.IN_KEY_DOWN, 0x04, 0, 0),
                          (devlink.KEY_HOLD_MS, devlink.IN_KEY_UP, 0x04, 0, 0)])

    def test_script_help_names_the_grammar_and_needs_version_two(self):
        saved = devlink.open_link
        devlink.open_link = lambda args, config: self.fail("--help connected")
        self.addCleanup(setattr, devlink, "open_link", saved)
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            with self.assertRaises(SystemExit) as raised:
                devlink.main(["--config", self.config, "script", "--help"])
        self.assertEqual((raised.exception.code, err.getvalue()), (0, ""))
        help_text = " ".join(out.getvalue().split())
        for word in ("key", "wait", "release", "version 2",
                     "script -e 'key f12; wait 1; key f12'"):
            self.assertIn(word, help_text)


class KeyTableDriftTest(unittest.TestCase):
    """The key tables stay in step with the kernel's own headers."""

    def setUp(self):
        common = Path(__file__).resolve().parent.parent / "common"
        self.keymap = (common / "keymap_se.hpp").read_text(encoding="utf-8")
        self.rawkey = (common / "hid_rawkey.hpp").read_text(encoding="utf-8")

    def test_swedish_faces_match_keymap_se(self):
        pattern = re.compile(r"'(?:\\.|[^'\\])'|0x[0-9A-Fa-f]+|\d+")

        def value(token):
            return ord(ast.literal_eval(token)) if token.startswith("'") else int(token, 0)

        faces = {}
        for usage, body in re.findall(
                r"case 0x([0-9A-Fa-f]+):\s*\n\s*return KeyFace\{((?:'(?:\\.|[^'\\])'|[^}'])*)\};",
                self.keymap):
            faces[int(usage, 16)] = tuple(value(match.group(0))
                                          for match in pattern.finditer(body))
        self.assertEqual(faces, devlink.SE_FACES)

    def test_swedish_letters_match_keymap_se(self):
        match = re.search(r"constexpr u8 keymap_letter\(u8 usage\) \{(.*?)\n\}",
                          self.keymap, re.S)
        self.assertIsNotNone(match)
        body = match.group(1)
        low, high = (int(value, 16) for value in re.search(
            r"usage >= 0x([0-9A-Fa-f]+) && usage <= 0x([0-9A-Fa-f]+)", body).groups())
        offset = int(re.search(
            r"return static_cast<u8>\('a' \+ \(usage - 0x([0-9A-Fa-f]+)\)\);",
            body).group(1), 16)
        letters = {usage: chr(ord("a") + usage - offset)
                   for usage in range(low, high + 1)}
        for usage, code in re.findall(
                r"case 0x([0-9A-Fa-f]+):\s*return 0x([0-9A-Fa-f]+);", body):
            letters[int(usage, 16)] = chr(int(code, 16))
        self.assertEqual(letters, devlink.SE_LETTERS)

    def test_amiga_codes_match_hid_rawkey(self):
        def hex_list(text):
            return [int(value, 0) for value in text.replace("\n", " ").split(",")
                    if value.strip()]

        header = self.rawkey
        amiga = {}
        letters = hex_list(re.search(r"kLetters\[26\] = \{([^}]*)\}", header).group(1))
        for at, code in enumerate(letters):
            amiga[0x04 + at] = code
        keypad = hex_list(re.search(r"kKeypadKeys\[\] = \{([^}]*)\}", header).group(1))
        low = int(re.search(r"kKeypadLow = 0x([0-9A-Fa-f]+)", header).group(1), 16)
        for at, code in enumerate(keypad):
            amiga[low + at] = code
        function = re.search(r"constexpr u8 hid_to_amiga\(u8 usage\) \{(.*?)\n\}",
                             header, re.S).group(1)
        digits = re.search(
            r"usage >= 0x1E && usage <= 0x27\) \{\s*"
            r"return static_cast<u8>\(usage - 0x([0-9A-Fa-f]+)\);", function)
        for usage in range(0x1E, 0x28):
            amiga[usage] = usage - int(digits.group(1), 16)
        fkeys = re.search(
            r"usage >= 0x3A && usage <= 0x43\) \{\s*"
            r"return static_cast<u8>\(0x([0-9A-Fa-f]+) \+ usage - 0x([0-9A-Fa-f]+)\);",
            function)
        base, offset = (int(value, 16) for value in fkeys.groups())
        for usage in range(0x3A, 0x44):
            amiga[usage] = base + usage - offset
        for usage, code in re.findall(
                r"case 0x([0-9A-Fa-f]+):\s*return 0x([0-9A-Fa-f]+);", function):
            amiga[int(usage, 16)] = int(code, 16)
        caps_usage = int(re.search(r"kUsageCapsLock = 0x([0-9A-Fa-f]+)",
                                   self.keymap).group(1), 16)
        caps_code = int(re.search(r"kAmigaCapsLock = 0x([0-9A-Fa-f]+)",
                                  header).group(1), 16)
        amiga[caps_usage] = caps_code
        no_key = int(re.search(r"kNoAmigaKey = 0x([0-9A-Fa-f]+)", header).group(1), 16)
        expected = {}
        for usage in range(0x04, 0x66):
            code = amiga.get(usage, no_key)
            expected[usage] = None if code == no_key else code
        table = {hid: code for _, hid, code in devlink.KEYS if 0x04 <= hid <= 0x65}
        self.assertEqual(table, expected)
        self.assertEqual({hid for _, hid, _ in devlink.KEYS},
                         set(range(0x04, 0x66)) | set(range(0xE0, 0xE8)))
        modifiers = hex_list(re.search(r"kModifierCodes\[8\] = \{([^}]*)\}",
                                       header).group(1))
        self.assertEqual({0xE0 + at: code for at, code in enumerate(modifiers)},
                         {hid: code for _, hid, code in devlink.KEYS
                          if 0xE0 <= hid <= 0xE7})


class ShotTest(ScriptedTest):
    W, H = 5, 4

    def setUp(self):
        self.saved_retry = devlink.RETRY_SECONDS
        devlink.RETRY_SECONDS = 0.0
        self.addCleanup(self.restore_retry)
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def restore_retry(self):
        devlink.RETRY_SECONDS = self.saved_retry

    def picture(self, fmt):
        """A 5x4 picture using RAW, SAME and RUNS rows, and its expected RGB."""
        def pixel(mark):
            r, g, b = mark, mark + 1, mark + 2
            return bytes([b, g, r, 0xEE]) if fmt == 0 else bytes([r, g, b, 0xEE])

        row0 = [pixel(0x10), pixel(0x10), pixel(0x20), pixel(0x30), pixel(0x40)]
        row2 = [pixel(0x50), pixel(0x60), pixel(0x70), pixel(0x80), pixel(0x90)]
        row3 = [pixel(0xA0)] * self.W
        encoded = (bytes([0x02]) + struct.pack("<H", 0x8001) + row0[0] +
                   struct.pack("<H", 2) + b"".join(row0[2:]) +
                   bytes([0x01]) +
                   bytes([0x00]) + b"".join(row2) +
                   bytes([0x02]) + struct.pack("<H", 0x8004) + row3[0])
        rgb = bytearray()
        for row in (row0, row0, row2, row3):
            for p in row:
                rgb += p[2::-1] if fmt == 0 else p[:3]
        return encoded, bytes(rgb)

    def frames(self, encoded, fmt=0, size=None, done_value=None, data=None, us=41200):
        data = encoded if data is None else data
        size = len(encoded) if size is None else size
        frames = [shot_begin(self.W, self.H, fmt, 1, size, us)]
        frames += [shot_data(data[at:at + 7]) for at in range(0, len(data), 7)]
        frames.append(done(devlink.SHOT, size if done_value is None else done_value))
        return frames

    def run_tool(self, link, argv):
        saved = devlink.open_link
        devlink.open_link = lambda args, config: link
        out, err = io.StringIO(), io.StringIO()
        try:
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                rc = devlink.main(["--config", str(self.folder / "cfg")] + argv)
        finally:
            devlink.open_link = saved
        return rc, out.getvalue(), err.getvalue()

    def test_a_picture_of_every_row_kind_becomes_a_png(self):
        for fmt in (0, 1):
            with self.subTest(fmt=fmt):
                encoded, rgb = self.picture(fmt)
                link, hombre = self.connect(
                    lambda plain, fmt=fmt, encoded=encoded: self.frames(encoded, fmt=fmt))
                path = self.folder / ("shot-%d.png" % fmt)
                out = io.StringIO()
                with contextlib.redirect_stdout(out):
                    rc = devlink.shot(link, str(path), 5)
                self.assertEqual(rc, devlink.EXIT_OK)
                line = out.getvalue()
                prefix = "Saved 5x4 to %s: read in 41 ms, %d bytes in " % (path, len(encoded))
                self.assertTrue(line.startswith(prefix), line)
                self.assertTrue(line.endswith(" s.\n"), line)
                seconds = line[len(prefix):-len(" s.\n")]
                self.assertEqual(len(seconds.split(".")[1]), 1)
                width, height, got = decode_png(path.read_bytes())
                self.assertEqual((width, height), (5, 4))
                self.assertEqual(got, rgb)
                self.assertNotIn(0xEE, got)
                self.assertEqual(hombre.received, [bytes([devlink.SHOT])])

    def test_not_ready_is_retried(self):
        encoded, _ = self.picture(0)
        frames = self.frames(encoded)
        asked = []

        def answer(plain):
            asked.append(plain)
            if len(asked) == 1:
                return [failed(devlink.SHOT, b"not ready: making room for the picture")]
            return frames

        link, hombre = self.connect(answer)
        path = self.folder / "retry.png"
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(devlink.shot(link, str(path), 5), devlink.EXIT_OK)
        self.assertEqual(hombre.received, [bytes([devlink.SHOT])] * 2)
        self.assertEqual(asked, [bytes([devlink.SHOT])] * 2)
        self.assertTrue(path.exists())

    def test_refusals_fail_with_their_text_and_no_file(self):
        texts = (b"no display", b"busy", b"display not readable",
                 b"out of memory: the picture needs 5000000 bytes")
        for text in texts:
            with self.subTest(text=text):
                link, _ = self.connect(
                    lambda plain, text=text: [failed(devlink.SHOT, text)])
                path = self.folder / "refused.png"
                rc, out, err = self.run_tool(link, ["shot", str(path)])
                self.assertEqual(rc, devlink.EXIT_FAILED)
                self.assertIn(text.decode(), err)
                self.assertEqual(out, "")
                self.assertFalse(path.exists())

    def test_the_message_numbers_are_the_wire_formats(self):
        # The same numbers tests/test_devlink_wire.cpp checks in wire.hpp.
        self.assertEqual((devlink.SHOT, devlink.SHOT_BEGIN, devlink.SHOT_DATA),
                         (0x71, 0x88, 0x94))

    def test_an_old_kernel_is_refused_before_sending(self):
        path = self.folder / "old.png"
        link, hombre = self.connect(lambda plain: [], welcome=H(WELCOME_PLAIN_V1))
        with self.assertRaises(devlink.ToolError) as raised:
            with contextlib.redirect_stdout(io.StringIO()):
                devlink.shot(link, str(path), 5)
        self.assertEqual(raised.exception.code, devlink.EXIT_PROTOCOL)
        self.assertIn("does not know shot", str(raised.exception))
        self.assertEqual(hombre.received, [])
        self.assertFalse(path.exists())
        # A kernel that knows INPUT but not SHOT says version 2.
        link, hombre = self.connect(lambda plain: [], welcome=H(WELCOME_PLAIN_V2))
        rc, out, err = self.run_tool(link, ["shot", str(path)])
        self.assertEqual(rc, devlink.EXIT_PROTOCOL)
        self.assertIn("does not know shot", err)
        self.assertEqual(hombre.received, [])
        self.assertFalse(path.exists())

    def test_malformed_pictures_leave_no_file(self):
        encoded, _ = self.picture(0)
        cases = (
            ("a run past the width",
             self.frames(bytes([0x02]) + struct.pack("<H", 5) + bytes(24))),
            ("SAME on row 0", self.frames(bytes([0x01]))),
            ("a bad tag", self.frames(bytes([0x07]))),
            ("trailing bytes", self.frames(encoded + bytes(1))),
            ("more data than SHOT_BEGIN said", self.frames(encoded, size=len(encoded) - 1)),
            ("a DONE value that differs", self.frames(encoded, done_value=len(encoded) + 1)),
            ("data that stops short",
             self.frames(encoded, data=encoded[:len(encoded) // 2])),
            ("SHOT_BEGIN over the bound",
             [shot_begin(self.W, self.H, 0, 1, self.H * (1 + 4 * self.W) + 1, 41200)]),
        )
        for name, frames in cases:
            with self.subTest(name=name):
                link, _ = self.connect(lambda plain, frames=frames: frames)
                path = self.folder / "bad.png"
                with self.assertRaises(devlink.LinkClosed):
                    with contextlib.redirect_stdout(io.StringIO()):
                        devlink.shot(link, str(path), 5)
                self.assertEqual(list(self.folder.glob("*.png")), [])

    def test_shot_begin_is_checked(self):
        good = shot_begin(1440, 900, 0, 1, 1000, 41200)
        self.assertEqual(devlink.parse_shot_begin(good), (1440, 900, 0, 1, 1000, 41200))
        bads = (good[:-1], good + bytes(1), bytes([devlink.MOUNTED]) + good[1:],
                shot_begin(0, 900, 0, 1, 1, 0), shot_begin(65536, 1, 0, 1, 1, 0),
                shot_begin(1, 0, 0, 1, 1, 0), shot_begin(1, 65536, 0, 1, 1, 0),
                shot_begin(1, 1, 2, 1, 1, 0), shot_begin(1, 1, 0, 2, 1, 0),
                shot_begin(2, 1, 0, 1, 10, 0), shot_begin(65535, 65535, 0, 1, 1, 0))
        for bad in bads:
            with self.subTest(bad=bad.hex()):
                with self.assertRaises(devlink.LinkClosed):
                    devlink.parse_shot_begin(bad)

    def test_frames_spaced_wider_than_the_wait_slice_still_complete(self):
        encoded, rgb = self.picture(0)
        frames = [shot_begin(self.W, self.H, 0, 1, len(encoded), 41200),
                  shot_data(encoded[:10]), 0.5, shot_data(encoded[10:]),
                  0.5, done(devlink.SHOT, len(encoded))]
        link, _ = self.connect(lambda plain: frames)
        path = self.folder / "spaced.png"
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(devlink.shot(link, str(path), 5), devlink.EXIT_OK)
        self.assertEqual(decode_png(path.read_bytes()), (5, 4, rgb))

    def test_default_names_use_the_time_and_never_overwrite(self):
        now = time.strptime("20261222-143012", "%Y%m%d-%H%M%S")
        encoded, rgb = self.picture(0)
        cwd = os.getcwd()
        os.chdir(self.folder)
        self.addCleanup(os.chdir, cwd)
        first = self.folder / "hombre-shot-20261222-143012.png"
        second = self.folder / "hombre-shot-20261222-143012-2.png"
        link, _ = self.connect(lambda plain: self.frames(encoded))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(devlink.shot(link, None, 5, now), devlink.EXIT_OK)
        self.assertTrue(first.exists())
        self.assertIn("Saved 5x4 to hombre-shot-20261222-143012.png:", out.getvalue())
        first_bytes = first.read_bytes()
        link, _ = self.connect(lambda plain: self.frames(encoded))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(devlink.shot(link, None, 5, now), devlink.EXIT_OK)
        self.assertTrue(second.exists())
        self.assertIn("Saved 5x4 to hombre-shot-20261222-143012-2.png:", out.getvalue())
        self.assertEqual(first.read_bytes(), first_bytes)
        self.assertEqual(decode_png(second.read_bytes()), (5, 4, rgb))

    def test_an_explicit_file_is_overwritten(self):
        encoded, rgb = self.picture(1)
        link, _ = self.connect(lambda plain: self.frames(encoded, fmt=1))
        path = self.folder / "picture.png"
        path.write_bytes(b"old bytes")
        rc, out, err = self.run_tool(link, ["shot", str(path)])
        self.assertEqual((rc, err), (devlink.EXIT_OK, ""))
        self.assertIn("Saved 5x4 to %s:" % path, out)
        self.assertEqual(decode_png(path.read_bytes()), (5, 4, rgb))

    def test_a_file_that_cannot_be_written_fails(self):
        encoded, _ = self.picture(0)
        link, _ = self.connect(lambda plain: self.frames(encoded))
        path = self.folder / "missing" / "picture.png"
        with self.assertRaises(devlink.ToolError) as raised:
            with contextlib.redirect_stdout(io.StringIO()):
                devlink.shot(link, str(path), 5)
        self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)

    def test_a_write_that_fails_leaves_the_old_file_and_no_part(self):
        encoded, _ = self.picture(0)
        path = self.folder / "picture.png"
        path.write_bytes(b"old")
        link, _ = self.connect(lambda plain: self.frames(encoded))
        real_replace = os.replace

        def failing(src, dst):
            raise OSError(28, "No space left on device")

        os.replace = failing
        try:
            with self.assertRaises(devlink.ToolError) as raised:
                with contextlib.redirect_stdout(io.StringIO()):
                    devlink.shot(link, str(path), 5)
        finally:
            os.replace = real_replace
        self.assertEqual(raised.exception.code, devlink.EXIT_FAILED)
        self.assertEqual(path.read_bytes(), b"old")
        self.assertEqual(sorted(p.name for p in self.folder.iterdir()), ["picture.png"])

    def test_a_default_name_that_cannot_be_filled_is_removed(self):
        path = self.folder / "default.png"
        real_fdopen = os.fdopen

        class Failing:
            def __init__(self, f):
                self.f = f

            def __enter__(self):
                return self

            def __exit__(self, *exc):
                self.f.close()

            def write(self, data):
                raise OSError(28, "No space left on device")

        os.fdopen = lambda fd, mode: Failing(real_fdopen(fd, mode))
        try:
            with self.assertRaises(devlink.ToolError):
                devlink.write_shot_file(str(path), b"data", False)
        finally:
            os.fdopen = real_fdopen
        self.assertFalse(path.exists())


if __name__ == "__main__":
    unittest.main()
