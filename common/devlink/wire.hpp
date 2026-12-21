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

#include "noise.hpp"

namespace hombre::devlink {

// Every frame is a 2-byte big-endian length and one Noise message. After the
// handshake the message holds one plaintext: a type byte, then the body,
// with little-endian integers and text of bytes 0x20 to 0x7E without a
// terminator.

inline constexpr u16 kPort = 6510;
// Version 2 is the first that knows INPUT, version 3 the first that knows
// SHOT; a tool that sees a lower version in WELCOME must not send either.
inline constexpr u16 kVersion = 3;
inline constexpr usize kMaxPlain = 16384;
inline constexpr usize kMaxFrame = kMaxPlain + kTagBytes;
inline constexpr usize kMaxData = kMaxPlain - 1;
inline constexpr u32 kTransferMax = 12u << 20;
// A floppy image for INSERT: as large as a file the monitor inserts.
inline constexpr u32 kDiskMax = 4u << 20;
inline constexpr u32 kDiskDrives = 4;
inline constexpr usize kMaxPath = 255;
inline constexpr usize kMaxArgs = 511;
inline constexpr usize kMaxName = 31;
inline constexpr usize kMaxCommit = 70;  // a full hash and "-dirty"
inline constexpr usize kMaxText = 200;
// An archive volume's device name, "LH0" and the like, the colon not counted.
inline constexpr usize kMaxDevice = 8;
inline constexpr usize kDiscoverAskBytes = 12;
inline constexpr usize kDiscoverAnswerBytes = 48;
inline constexpr u8 kDiscoverAsk[8] = {'H', 'O', 'M', 'B', 'R', 'E', '?', 0};
inline constexpr u8 kDiscoverAnswer[8] = {'H', 'O', 'M', 'B', 'R', 'E', '!', 0};
inline constexpr usize kInputEventBytes = 8;
inline constexpr usize kMaxInputEvents = kMaxData / kInputEventBytes;

enum class MsgType : u8 {
    PairCommit = 0x01,
    PairReveal = 0x02,
    Ping = 0x10,
    SendBegin = 0x20,
    SendData = 0x21,
    Run = 0x30,
    Break = 0x31,
    Log = 0x40,
    Boot = 0x50,
    Save = 0x51,
    Reboot = 0x52,
    Insert = 0x60,
    Eject = 0x61,
    MountArchive = 0x62,
    UnmountArchive = 0x63,
    Input = 0x70,
    Shot = 0x71,
    Welcome = 0x80,
    PairNonce = 0x81,
    PairResult = 0x82,
    Refused = 0x83,
    Pong = 0x84,
    Done = 0x85,
    Failed = 0x86,
    Mounted = 0x87,
    ShotBegin = 0x88,
    Output = 0x90,
    Exit = 0x91,
    LogText = 0x92,
    Lost = 0x93,
    ShotData = 0x94,
};

enum class SendKind : u8 { File = 0, Kernel = 1 };

enum class InputKind : u8 {
    Wait = 0,
    KeyDown = 1,
    KeyUp = 2,
    ButtonDown = 3,
    ButtonUp = 4,
    Move = 5,
    MoveTo = 6,
    Wheel = 7,
    StickDown = 8,
    StickUp = 9,
    Unplug = 10,
    Release = 11,
};

struct InputEvent {
    u16 after_ms = 0;
    InputKind kind = InputKind::Wait;
    u8 code = 0;
    i16 x = 0;
    i16 y = 0;
};

struct SendBegin {
    SendKind kind = SendKind::File;
    u32 bytes = 0;
    char path[kMaxPath + 1]{};
};

struct Run {
    char path[kMaxPath + 1]{};
    char args[kMaxArgs + 1]{};
};

namespace wire_detail {

inline u16 le16(const u8* p) { return static_cast<u16>(p[0] | p[1] << 8); }

inline i16 le_i16(const u8* p) { return static_cast<i16>(le16(p)); }

inline u32 le32(const u8* p) {
    return static_cast<u32>(p[0]) | static_cast<u32>(p[1]) << 8 | static_cast<u32>(p[2]) << 16 |
           static_cast<u32>(p[3]) << 24;
}

inline void put16(u8* p, u16 value) {
    p[0] = static_cast<u8>(value);
    p[1] = static_cast<u8>(value >> 8);
}

inline void put32(u8* p, u32 value) {
    for (u32 i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(value >> (8 * i));
    }
}

inline usize length_of(const char* text) {
    usize length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

// Copies n bytes of received text and terminates it; out holds n + 1.
inline void copy_text(const u8* p, usize n, char* out) {
    for (usize i = 0; i < n; ++i) {
        out[i] = static_cast<char>(p[i]);
    }
    out[n] = '\0';
}

// Writes a u16 length and the text, clipped to kMaxText, with every byte
// that is not printable shown as '?'. Returns the bytes written.
inline usize put_text(u8* p, const char* text) {
    usize n = 0;
    while (n < kMaxText && text[n] != '\0') {
        const u8 c = static_cast<u8>(text[n]);
        p[2 + n] = c >= 0x20 && c <= 0x7e ? c : '?';
        ++n;
    }
    put16(p, static_cast<u16>(n));
    return 2 + n;
}

inline bool valid_input_event(const InputEvent& event) {
    const bool centered = event.x == 0 && event.y == 0;
    switch (event.kind) {
    case InputKind::Wait:
    case InputKind::Release:
        return centered && event.code == 0;
    case InputKind::KeyDown:
    case InputKind::KeyUp:
        return centered && ((event.code >= 0x04 && event.code <= 0xa4) ||
                            (event.code >= 0xe0 && event.code <= 0xe7));
    case InputKind::ButtonDown:
    case InputKind::ButtonUp:
        return centered && event.code <= 2;
    case InputKind::Move:
        return event.code == 0;
    case InputKind::MoveTo:
        return event.code == 0 && event.x >= 0 && event.y >= 0;
    case InputKind::Wheel:
        return event.code == 0 && event.y == 0;
    case InputKind::StickDown:
    case InputKind::StickUp:
        return centered && ((event.code >> 4) == 1 || (event.code >> 4) == 2) &&
               (event.code & 0x0f) <= 5;
    case InputKind::Unplug:
        return centered && event.code == 1;
    }
    return false;
}

}

// Bytes 0x20 to 0x7E, and at least one.
inline bool printable(const u8* p, usize n) {
    if (n == 0) {
        return false;
    }
    for (usize i = 0; i < n; ++i) {
        if (p[i] < 0x20 || p[i] > 0x7e) {
            return false;
        }
    }
    return true;
}

// The parsers take the body after the type byte and refuse any size or
// content error.

// commit[32] u8 name_len (1..31) name.
inline bool parse_pair_commit(const u8* body, usize bytes, u8 (&commit)[32],
                              char (&name)[kMaxName + 1]) {
    if (bytes < 33) {
        return false;
    }
    const usize n = body[32];
    if (n < 1 || n > kMaxName || bytes != 33 + n || !printable(body + 33, n)) {
        return false;
    }
    for (usize i = 0; i < 32; ++i) {
        commit[i] = body[i];
    }
    wire_detail::copy_text(body + 33, n, name);
    return true;
}

// u8 kind, u32 bytes (1..kTransferMax), u16 path_len, path: a file needs a
// path of 1..255 bytes, a kernel none.
inline bool parse_send_begin(const u8* body, usize bytes, SendBegin& out) {
    if (bytes < 7 || body[0] > 1) {
        return false;
    }
    const u32 size = wire_detail::le32(body + 1);
    const usize path_len = wire_detail::le16(body + 5);
    const bool file = body[0] == 0;
    if (size < 1 || size > kTransferMax || bytes != 7 + path_len) {
        return false;
    }
    if (file ? path_len > kMaxPath || !printable(body + 7, path_len) : path_len != 0) {
        return false;
    }
    out.kind = static_cast<SendKind>(body[0]);
    out.bytes = size;
    wire_detail::copy_text(body + 7, path_len, out.path);
    return true;
}

// u16 path_len (1..255), path, u16 args_len (0..511), args.
inline bool parse_run(const u8* body, usize bytes, Run& out) {
    if (bytes < 2) {
        return false;
    }
    const usize path_len = wire_detail::le16(body);
    if (path_len > kMaxPath || bytes < 2 + path_len + 2 || !printable(body + 2, path_len)) {
        return false;
    }
    const usize args_len = wire_detail::le16(body + 2 + path_len);
    if (args_len > kMaxArgs || bytes != 4 + path_len + args_len ||
        (args_len != 0 && !printable(body + 4 + path_len, args_len))) {
        return false;
    }
    wire_detail::copy_text(body + 2, path_len, out.path);
    wire_detail::copy_text(body + 4 + path_len, args_len, out.args);
    return true;
}

// u8 drive (0..3), u32 bytes (1..kDiskMax): the image its SEND_DATA frames
// bring for the floppy drive.
inline bool parse_insert(const u8* body, usize bytes, u32& drive, u32& size) {
    if (bytes != 5 || body[0] >= kDiskDrives) {
        return false;
    }
    const u32 n = wire_detail::le32(body + 1);
    if (n < 1 || n > kDiskMax) {
        return false;
    }
    drive = body[0];
    size = n;
    return true;
}

// u32 bytes (1..0xFFFFFFFF), u16 name_len (1..255), name: the archive file
// the SEND_DATA frames bring and the name it goes by. The name is wire text.
inline bool parse_mount_archive(const u8* body, usize bytes, u32& size,
                                char (&name)[kMaxPath + 1]) {
    if (bytes < 6) {
        return false;
    }
    const u32 n = wire_detail::le32(body);
    const usize name_len = wire_detail::le16(body + 4);
    if (n < 1 || name_len < 1 || name_len > kMaxPath || bytes != 6 + name_len ||
        !printable(body + 6, name_len)) {
        return false;
    }
    size = n;
    wire_detail::copy_text(body + 6, name_len, name);
    return true;
}

// u16 name_len (1..8), name: the device of the archive volume to unmount,
// "LH0", with or without a trailing colon, which is not kept.
inline bool parse_unmount_archive(const u8* body, usize bytes, char (&device)[kMaxDevice + 1]) {
    if (bytes < 2) {
        return false;
    }
    usize name_len = wire_detail::le16(body);
    if (name_len < 1 || name_len > kMaxDevice || bytes != 2 + name_len ||
        !printable(body + 2, name_len)) {
        return false;
    }
    if (body[2 + name_len - 1] == ':') {
        --name_len;
    }
    if (name_len == 0) {
        return false;
    }
    wire_detail::copy_text(body + 2, name_len, device);
    return true;
}

// One or more events of u16 after_ms, u8 kind, u8 code, i16 x, i16 y. Wait
// and Release have a zero code; KeyDown and KeyUp take a HID usage
// (0x04..0xA4 or 0xE0..0xE7); ButtonDown and ButtonUp 0 left, 1 right or 2
// middle; Move takes any x and y, MoveTo none negative, Wheel any x and no y;
// StickDown and StickUp a switch (0..5: up, down, left, right, fire, fire2)
// under its port (1 or 2); Unplug code 1. Every field not named is zero.
inline bool parse_input(const u8* body, usize bytes, InputEvent* out, usize& count) {
    if (bytes == 0 || bytes % kInputEventBytes != 0 ||
        bytes > kMaxInputEvents * kInputEventBytes) {
        return false;
    }
    const usize events = bytes / kInputEventBytes;
    for (usize i = 0; i < events; ++i) {
        const u8* p = body + i * kInputEventBytes;
        InputEvent event;
        event.after_ms = wire_detail::le16(p);
        const u8 kind = p[2];
        if (kind > static_cast<u8>(InputKind::Release)) {
            return false;
        }
        event.kind = static_cast<InputKind>(kind);
        event.code = p[3];
        event.x = wire_detail::le_i16(p + 4);
        event.y = wire_detail::le_i16(p + 6);
        if (!wire_detail::valid_input_event(event)) {
            return false;
        }
        out[i] = event;
    }
    count = events;
    return true;
}

// One byte of at most max: LOG (1), SAVE (2), REBOOT (1) and EJECT (3).
inline bool parse_u8_choice(const u8* body, usize bytes, u8 max, u8& out) {
    if (bytes != 1 || body[0] > max) {
        return false;
    }
    out = body[0];
    return true;
}

inline bool parse_ping(const u8* body, usize bytes, u32& token) {
    if (bytes != 4) {
        return false;
    }
    token = wire_detail::le32(body);
    return true;
}

// SHOT has no body.
inline bool parse_shot(const u8*, usize bytes) {
    return bytes == 0;
}

// The encoders return the bytes written, or 0 when they do not fit.

// u8 mode, u16 version, u32 kernel bytes, u32 kernel crc, u8 name_len, name,
// and, when commit is not empty, u8 commit_len, commit.
inline usize encode_welcome(u8* out, usize capacity, u8 mode, u32 kernel_bytes, u32 kernel_crc,
                            const char* name, const char* commit = nullptr) {
    const usize n = wire_detail::length_of(name);
    const usize c = commit != nullptr ? wire_detail::length_of(commit) : 0;
    const usize tail = c != 0 ? 1 + c : 0;
    if (n > kMaxName || c > kMaxCommit || capacity < 13 + n + tail ||
        (n != 0 && !printable(reinterpret_cast<const u8*>(name), n)) ||
        (c != 0 && !printable(reinterpret_cast<const u8*>(commit), c))) {
        return 0;
    }
    out[0] = static_cast<u8>(MsgType::Welcome);
    out[1] = mode;
    wire_detail::put16(out + 2, kVersion);
    wire_detail::put32(out + 4, kernel_bytes);
    wire_detail::put32(out + 8, kernel_crc);
    out[12] = static_cast<u8>(n);
    for (usize i = 0; i < n; ++i) {
        out[13 + i] = static_cast<u8>(name[i]);
    }
    usize at = 13 + n;
    if (c != 0) {
        out[at++] = static_cast<u8>(c);
        for (usize i = 0; i < c; ++i) {
            out[at++] = static_cast<u8>(commit[i]);
        }
    }
    return at;
}

inline usize encode_done(u8* out, usize capacity, MsgType request, u32 value) {
    if (capacity < 6) {
        return 0;
    }
    out[0] = static_cast<u8>(MsgType::Done);
    out[1] = static_cast<u8>(request);
    wire_detail::put32(out + 2, value);
    return 6;
}

// u32 width, u32 height, u8 format (0 BGRX8, 1 RGBX8), u8 encoding (1: rows,
// see shot.hpp), u32 bytes (the encoded picture in all), u32 capture_us
// (microseconds Hombre spent reading the display): the answer to SHOT,
// followed by SHOT_DATA frames and a DONE for SHOT.
inline usize encode_shot_begin(u8* out, usize capacity, u32 width, u32 height, u8 format,
                               u8 encoding, u32 bytes, u32 capture_us) {
    if (capacity < 19 || width == 0 || height == 0 || format > 1 || encoding != 1) {
        return 0;
    }
    out[0] = static_cast<u8>(MsgType::ShotBegin);
    wire_detail::put32(out + 1, width);
    wire_detail::put32(out + 5, height);
    out[9] = format;
    out[10] = encoding;
    wire_detail::put32(out + 11, bytes);
    wire_detail::put32(out + 15, capture_us);
    return 19;
}

// u16 device_len, device, u16 volume_len, volume, u32 files, u32
// damaged_after (0 when every header read cleanly): the answer to the last
// SEND_DATA of a MOUNT_ARCHIVE. Both texts are wire text.
inline usize encode_mounted(u8* out, usize capacity, const char* device, const char* volume,
                            u32 files, u32 damaged_after) {
    if (capacity < 1 + 2 * (2 + kMaxText) + 8) {
        return 0;
    }
    out[0] = static_cast<u8>(MsgType::Mounted);
    usize at = 1;
    at += wire_detail::put_text(out + at, device);
    at += wire_detail::put_text(out + at, volume);
    wire_detail::put32(out + at, files);
    wire_detail::put32(out + at + 4, damaged_after);
    return at + 8;
}

inline usize encode_failed(u8* out, usize capacity, MsgType request, const char* text) {
    if (capacity < 4 + kMaxText) {
        return 0;
    }
    out[0] = static_cast<u8>(MsgType::Failed);
    out[1] = static_cast<u8>(request);
    return 2 + wire_detail::put_text(out + 2, text);
}

// how: 0 returned, 1 not loaded, 2 stopped.
inline usize encode_exit(u8* out, usize capacity, u32 rc, u8 how, const char* text) {
    if (capacity < 8 + kMaxText) {
        return 0;
    }
    out[0] = static_cast<u8>(MsgType::Exit);
    wire_detail::put32(out + 1, rc);
    out[5] = how;
    return 6 + wire_detail::put_text(out + 6, text);
}

// stream: 0 output, 1 log.
inline usize encode_lost(u8* out, usize capacity, u8 stream, u32 bytes) {
    if (capacity < 6) {
        return 0;
    }
    out[0] = static_cast<u8>(MsgType::Lost);
    out[1] = stream;
    wire_detail::put32(out + 2, bytes);
    return 6;
}

inline usize encode_pong(u8* out, usize capacity, u32 token) {
    if (capacity < 5) {
        return 0;
    }
    out[0] = static_cast<u8>(MsgType::Pong);
    wire_detail::put32(out + 1, token);
    return 5;
}

inline usize encode_pair_nonce(u8* out, usize capacity, const u8 (&n_r)[32]) {
    if (capacity < 33) {
        return 0;
    }
    out[0] = static_cast<u8>(MsgType::PairNonce);
    for (usize i = 0; i < 32; ++i) {
        out[1 + i] = n_r[i];
    }
    return 33;
}

inline usize encode_pair_result(u8* out, usize capacity, bool accepted) {
    if (capacity < 2) {
        return 0;
    }
    out[0] = static_cast<u8>(MsgType::PairResult);
    out[1] = accepted ? 1 : 0;
    return 2;
}

// "HOMBRE?\0" and a version of at least 1.
inline bool parse_discover_ask(const u8* p, usize n) {
    if (n != kDiscoverAskBytes) {
        return false;
    }
    for (usize i = 0; i < sizeof kDiscoverAsk; ++i) {
        if (p[i] != kDiscoverAsk[i]) {
            return false;
        }
    }
    return wire_detail::le32(p + 8) >= 1;
}

// "HOMBRE!\0", u32 version, u16 port, u16 flags (bit 0: pairing open), the
// public key.
inline usize encode_discover_answer(u8 (&out)[kDiscoverAnswerBytes], u16 port, bool pairing_open,
                                    const u8 (&public_key)[kKeyBytes]) {
    for (usize i = 0; i < sizeof kDiscoverAnswer; ++i) {
        out[i] = kDiscoverAnswer[i];
    }
    wire_detail::put32(out + 8, kVersion);
    wire_detail::put16(out + 12, port);
    wire_detail::put16(out + 14, pairing_open ? 1 : 0);
    for (usize i = 0; i < kKeyBytes; ++i) {
        out[16 + i] = public_key[i];
    }
    return kDiscoverAnswerBytes;
}

}
