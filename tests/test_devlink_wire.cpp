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

#include "check.hpp"
#include "devlink/wire.hpp"

#include <cstring>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::devlink;

namespace {

using Bytes = std::vector<u8>;

std::string hex(const u8* data, usize bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (usize i = 0; i < bytes; ++i) {
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 0x0f]);
    }
    return out;
}

void put_text(Bytes& out, const std::string& text) { out.insert(out.end(), text.begin(), text.end()); }

void put16(Bytes& out, usize value) {
    out.push_back(static_cast<u8>(value));
    out.push_back(static_cast<u8>(value >> 8));
}

void put32(Bytes& out, u32 value) {
    for (u32 i = 0; i < 4; ++i) {
        out.push_back(static_cast<u8>(value >> (8 * i)));
    }
}

void put_event(Bytes& out, u16 after_ms, u8 kind, u8 code, i16 x = 0, i16 y = 0) {
    put16(out, after_ms);
    out.push_back(kind);
    out.push_back(code);
    put16(out, static_cast<u16>(x));
    put16(out, static_cast<u16>(y));
}

Bytes input_event(InputKind kind, u8 code, i16 x = 0, i16 y = 0, u16 after_ms = 0) {
    Bytes body;
    put_event(body, after_ms, static_cast<u8>(kind), code, x, y);
    return body;
}

bool accepts_one_input(const Bytes& body) {
    InputEvent out[kMaxInputEvents];
    usize count = 0;
    return parse_input(body.data(), body.size(), out, count) && count == 1;
}

Bytes pair_commit_body(usize name_len) {
    Bytes body(32, 0xa5);
    body.push_back(static_cast<u8>(name_len));
    put_text(body, std::string(name_len, 'n'));
    return body;
}

void printable_needs_visible_bytes() {
    const u8 good[] = {0x20, 'a', 0x7e};
    CHECK(printable(good, sizeof good));
    CHECK(!printable(good, 0));
    const u8 low[] = {'a', 0x1f};
    CHECK(!printable(low, sizeof low));
    const u8 high[] = {'a', 0x7f};
    CHECK(!printable(high, sizeof high));
}

void pair_commit_takes_names_of_1_to_31_bytes() {
    u8 commit[32];
    char name[kMaxName + 1];
    for (usize n : {usize{1}, usize{31}}) {
        const Bytes body = pair_commit_body(n);
        CHECK(parse_pair_commit(body.data(), body.size(), commit, name));
        CHECK_EQ(std::strlen(name), n);
        CHECK_EQ(commit[0], 0xa5);
    }
    Bytes body = pair_commit_body(7);
    CHECK(!parse_pair_commit(body.data(), body.size() - 1, commit, name));
    body.push_back('x');
    CHECK(!parse_pair_commit(body.data(), body.size(), commit, name));
    body = pair_commit_body(0);
    CHECK(!parse_pair_commit(body.data(), body.size(), commit, name));
    body = pair_commit_body(32);
    CHECK(!parse_pair_commit(body.data(), body.size(), commit, name));
    body = pair_commit_body(5);
    body[35] = 0x01;
    CHECK(!parse_pair_commit(body.data(), body.size(), commit, name));
    CHECK(!parse_pair_commit(body.data(), 32, commit, name));

    // The plaintext vector: commit, then "test-pc".
    const char* vector = "a834a82f0fc21c0779585fbf303d1a5296a35b8a70771f7253f3fdbc1a2173cb07746573742d7063";
    Bytes v;
    for (usize i = 0; vector[i] != 0; i += 2) {
        v.push_back(static_cast<u8>(std::stoi(std::string(vector + i, 2), nullptr, 16)));
    }
    CHECK(parse_pair_commit(v.data(), v.size(), commit, name));
    CHECK(std::string(name) == "test-pc");
    CHECK(hex(commit, 32) == "a834a82f0fc21c0779585fbf303d1a5296a35b8a70771f7253f3fdbc1a2173cb");
}

Bytes send_begin_body(u8 kind, u32 size, const std::string& path) {
    Bytes body{kind};
    put32(body, size);
    put16(body, path.size());
    put_text(body, path);
    return body;
}

void send_begin_checks_kind_size_and_path() {
    SendBegin out;
    Bytes body = send_begin_body(0, 1234, "RAM:hello");
    CHECK(parse_send_begin(body.data(), body.size(), out));
    CHECK(out.kind == SendKind::File);
    CHECK_EQ(out.bytes, 1234u);
    CHECK(std::string(out.path) == "RAM:hello");

    body = send_begin_body(1, kTransferMax, "");
    CHECK(parse_send_begin(body.data(), body.size(), out));
    CHECK(out.kind == SendKind::Kernel);
    CHECK_EQ(out.path[0], '\0');

    body = send_begin_body(0, 1, std::string(255, 'p'));
    CHECK(parse_send_begin(body.data(), body.size(), out));
    CHECK_EQ(std::strlen(out.path), 255u);

    body = send_begin_body(0, 10, "RAM:x");
    CHECK(!parse_send_begin(body.data(), body.size() - 1, out));
    Bytes longer = body;
    longer.push_back('y');
    CHECK(!parse_send_begin(longer.data(), longer.size(), out));
    CHECK(!parse_send_begin(body.data(), 6, out));

    body = send_begin_body(0, 1, std::string(256, 'p'));
    CHECK(!parse_send_begin(body.data(), body.size(), out));
    body = send_begin_body(0, 1, "");
    CHECK(!parse_send_begin(body.data(), body.size(), out));
    body = send_begin_body(1, 1, "x");
    CHECK(!parse_send_begin(body.data(), body.size(), out));
    body = send_begin_body(2, 1, "");
    CHECK(!parse_send_begin(body.data(), body.size(), out));
    body = send_begin_body(0, 0, "RAM:x");
    CHECK(!parse_send_begin(body.data(), body.size(), out));
    body = send_begin_body(1, kTransferMax + 1, "");
    CHECK(!parse_send_begin(body.data(), body.size(), out));
    body = send_begin_body(0, 1, "RAM:\x7f");
    CHECK(!parse_send_begin(body.data(), body.size(), out));
}

Bytes run_body(const std::string& path, const std::string& args) {
    Bytes body;
    put16(body, path.size());
    put_text(body, path);
    put16(body, args.size());
    put_text(body, args);
    return body;
}

void run_checks_path_and_args() {
    Run out;
    Bytes body = run_body("RAM:hello", "-v 1");
    CHECK(parse_run(body.data(), body.size(), out));
    CHECK(std::string(out.path) == "RAM:hello");
    CHECK(std::string(out.args) == "-v 1");

    body = run_body("C:Dir", "");
    CHECK(parse_run(body.data(), body.size(), out));
    CHECK_EQ(out.args[0], '\0');

    body = run_body(std::string(255, 'p'), std::string(511, 'a'));
    CHECK(parse_run(body.data(), body.size(), out));
    CHECK_EQ(std::strlen(out.path), 255u);
    CHECK_EQ(std::strlen(out.args), 511u);

    body = run_body("C:Dir", "x");
    CHECK(!parse_run(body.data(), body.size() - 1, out));
    Bytes longer = body;
    longer.push_back('y');
    CHECK(!parse_run(longer.data(), longer.size(), out));
    CHECK(!parse_run(body.data(), 1, out));
    CHECK(!parse_run(body.data(), 3, out));

    body = run_body("", "x");
    CHECK(!parse_run(body.data(), body.size(), out));
    body = run_body(std::string(256, 'p'), "");
    CHECK(!parse_run(body.data(), body.size(), out));
    body = run_body("C:Dir", std::string(512, 'a'));
    CHECK(!parse_run(body.data(), body.size(), out));
    body = run_body("C:\tDir", "");
    CHECK(!parse_run(body.data(), body.size(), out));
    body = run_body("C:Dir", "a\nb");
    CHECK(!parse_run(body.data(), body.size(), out));
}

void choices_are_one_byte_in_range() {
    u8 out = 9;
    const u8 values[] = {0, 1, 2, 3};
    CHECK(parse_u8_choice(values, 1, 1, out));
    CHECK_EQ(out, 0);
    CHECK(parse_u8_choice(values + 1, 1, 1, out));
    CHECK_EQ(out, 1);
    CHECK(!parse_u8_choice(values + 2, 1, 1, out));
    CHECK(parse_u8_choice(values + 2, 1, 2, out));
    CHECK_EQ(out, 2);
    CHECK(!parse_u8_choice(values + 3, 1, 2, out));
    CHECK(!parse_u8_choice(values, 0, 2, out));
    CHECK(!parse_u8_choice(values, 2, 2, out));
}

void insert_checks_drive_and_size() {
    Bytes body{3};
    put32(body, 901120);
    u32 drive = 9;
    u32 size = 0;
    CHECK(parse_insert(body.data(), body.size(), drive, size));
    CHECK_EQ(drive, 3u);
    CHECK_EQ(size, 901120u);

    body = Bytes{0};
    put32(body, kDiskMax);
    CHECK(parse_insert(body.data(), body.size(), drive, size));
    CHECK_EQ(drive, 0u);
    CHECK_EQ(size, kDiskMax);
    CHECK(!parse_insert(body.data(), body.size() - 1, drive, size));
    Bytes longer = body;
    longer.push_back(0);
    CHECK(!parse_insert(longer.data(), longer.size(), drive, size));

    body = Bytes{4};
    put32(body, 1);
    CHECK(!parse_insert(body.data(), body.size(), drive, size));
    body = Bytes{0};
    put32(body, 0);
    CHECK(!parse_insert(body.data(), body.size(), drive, size));
    body = Bytes{0};
    put32(body, kDiskMax + 1);
    CHECK(!parse_insert(body.data(), body.size(), drive, size));
}

void eject_takes_drives_0_to_3() {
    u8 out = 9;
    const u8 drives[] = {0, 3, 4};
    CHECK(parse_u8_choice(drives, 1, kDiskDrives - 1, out));
    CHECK_EQ(out, 0);
    CHECK(parse_u8_choice(drives + 1, 1, kDiskDrives - 1, out));
    CHECK_EQ(out, 3);
    CHECK(!parse_u8_choice(drives + 2, 1, kDiskDrives - 1, out));
}

void mount_archive_takes_a_size_and_a_name() {
    Bytes body;
    put32(body, 0xFFFFFFFFu);
    body.push_back(8);
    body.push_back(0);
    for (const char c : std::string("Nexus 7.lha")) {
        body.push_back(static_cast<u8>(c));
    }
    body[4] = 11;
    u32 size = 0;
    char name[kMaxPath + 1];
    CHECK(parse_mount_archive(body.data(), body.size(), size, name));
    CHECK_EQ(size, 0xFFFFFFFFu);
    CHECK(std::string(name) == "Nexus 7.lha");
    // A size of zero, a name of none or of 256, a wrong length and bytes
    // that are not wire text are all refused.
    Bytes zero = body;
    zero[0] = zero[1] = zero[2] = zero[3] = 0;
    CHECK(!parse_mount_archive(zero.data(), zero.size(), size, name));
    CHECK(!parse_mount_archive(body.data(), body.size() - 1, size, name));
    Bytes longer = body;
    longer.push_back('x');
    CHECK(!parse_mount_archive(longer.data(), longer.size(), size, name));
    Bytes empty;
    put32(empty, 5);
    empty.push_back(0);
    empty.push_back(0);
    CHECK(!parse_mount_archive(empty.data(), empty.size(), size, name));
    Bytes tilde = body;
    tilde.back() = 0x7f;
    CHECK(!parse_mount_archive(tilde.data(), tilde.size(), size, name));
    Bytes high = body;
    high.back() = 0xe9;
    CHECK(!parse_mount_archive(high.data(), high.size(), size, name));
    // 255 bytes of name is the most.
    Bytes most;
    put32(most, 1);
    most.push_back(255);
    most.push_back(0);
    most.insert(most.end(), 255, 'a');
    CHECK(parse_mount_archive(most.data(), most.size(), size, name));
    CHECK_EQ(std::string(name).size(), 255u);
    Bytes over = most;
    over[4] = 0;
    over[5] = 1;
    over.push_back('a');
    CHECK(!parse_mount_archive(over.data(), over.size(), size, name));
}

void unmount_archive_takes_a_device_with_or_without_a_colon() {
    char device[kMaxDevice + 1];
    const u8 plain[] = {3, 0, 'L', 'H', '0'};
    CHECK(parse_unmount_archive(plain, sizeof plain, device));
    CHECK(std::string(device) == "LH0");
    const u8 colon[] = {4, 0, 'L', 'Z', '1', ':'};
    CHECK(parse_unmount_archive(colon, sizeof colon, device));
    CHECK(std::string(device) == "LZ1");
    const u8 longest[] = {8, 0, 'L', 'H', '1', '2', '3', '4', '5', '6'};
    CHECK(parse_unmount_archive(longest, sizeof longest, device));
    CHECK(std::string(device) == "LH123456");
    const u8 too_long[] = {9, 0, 'L', 'H', '1', '2', '3', '4', '5', '6', '7'};
    CHECK(!parse_unmount_archive(too_long, sizeof too_long, device));
    const u8 none[] = {0, 0};
    CHECK(!parse_unmount_archive(none, sizeof none, device));
    const u8 only_colon[] = {1, 0, ':'};
    CHECK(!parse_unmount_archive(only_colon, sizeof only_colon, device));
    const u8 wrong_size[] = {3, 0, 'L', 'H'};
    CHECK(!parse_unmount_archive(wrong_size, sizeof wrong_size, device));
    const u8 control[] = {3, 0, 'L', 'H', 0x01};
    CHECK(!parse_unmount_archive(control, sizeof control, device));
    CHECK(!parse_unmount_archive(plain, 1, device));
}

void mounted_has_its_layout() {
    u8 out[1 + 2 * (2 + kMaxText) + 8];
    const usize n = encode_mounted(out, sizeof out, "LH0", "Nexus 7", 12, 3);
    CHECK_EQ(n, 1u + 2 + 3 + 2 + 7 + 8);
    CHECK(hex(out, n) == "87" "0300" "4c4830" "0700" "4e6578757320" "37" "0c000000" "03000000");
    // Text that is not wire text shows as '?', as every encoder shows it.
    const usize m = encode_mounted(out, sizeof out, "LZ1", "caf\xe9", 0, 0);
    CHECK(hex(out, m) == "87" "0300" "4c5a31" "0400" "636166" "3f" "00000000" "00000000");
    u8 small[8];
    CHECK_EQ(encode_mounted(small, sizeof small, "LH0", "x", 1, 0), 0u);
    CHECK_EQ(static_cast<u8>(MsgType::MountArchive), 0x62);
    CHECK_EQ(static_cast<u8>(MsgType::UnmountArchive), 0x63);
    CHECK_EQ(static_cast<u8>(MsgType::Mounted), 0x87);
}

void ping_is_four_bytes() {
    const u8 body[] = {0x78, 0x56, 0x34, 0x12, 0};
    u32 token = 0;
    CHECK(parse_ping(body, 4, token));
    CHECK_EQ(token, 0x12345678u);
    CHECK(!parse_ping(body, 3, token));
    CHECK(!parse_ping(body, 5, token));
    CHECK(!parse_ping(body, 0, token));
}

void shot_has_no_body() {
    const u8 body[] = {0xaa, 0xbb, 0xcc, 0xdd};
    CHECK(parse_shot(body, 0));
    CHECK(!parse_shot(body, 1));
    CHECK(!parse_shot(body, 4));
}

void shot_begin_has_its_layout() {
    u8 out[64];
    std::memset(out, 0xee, sizeof out);
    const usize n = encode_shot_begin(out, sizeof out, 1440, 900, 0, 1, 523456, 412000);
    CHECK_EQ(n, 19u);
    CHECK(hex(out, n) == "88" "a0050000" "84030000" "00" "01" "c0fc0700" "60490600");
    CHECK_EQ(out[19], 0xee);
    CHECK(hex(out, encode_shot_begin(out, sizeof out, 1, 1, 1, 1, 2, 3)) ==
          "88" "01000000" "01000000" "01" "01" "02000000" "03000000");
    std::memset(out, 0xee, sizeof out);
    CHECK_EQ(encode_shot_begin(out, 18, 1440, 900, 0, 1, 523456, 412000), 0u);
    CHECK_EQ(encode_shot_begin(out, sizeof out, 0, 900, 0, 1, 523456, 412000), 0u);
    CHECK_EQ(encode_shot_begin(out, sizeof out, 1440, 0, 0, 1, 523456, 412000), 0u);
    CHECK_EQ(encode_shot_begin(out, sizeof out, 1440, 900, 2, 1, 523456, 412000), 0u);
    CHECK_EQ(encode_shot_begin(out, sizeof out, 1440, 900, 0, 0, 523456, 412000), 0u);
    CHECK_EQ(encode_shot_begin(out, sizeof out, 1440, 900, 0, 2, 523456, 412000), 0u);
    CHECK_EQ(out[0], 0xee);
    CHECK_EQ(out[18], 0xee);
    CHECK_EQ(static_cast<u8>(MsgType::Shot), 0x71);
    CHECK_EQ(static_cast<u8>(MsgType::ShotBegin), 0x88);
    CHECK_EQ(static_cast<u8>(MsgType::ShotData), 0x94);
}

void welcome_matches_the_vector() {
    u8 out[64];
    const usize n = encode_welcome(out, sizeof out, 0, 5199800, 0x1a2b3c4d, "Hombre");
    CHECK(hex(out, n) == "80000300b8574f004d3c2b1a06486f6d627265");
    CHECK_EQ(encode_welcome(out, n - 1, 0, 5199800, 0x1a2b3c4d, "Hombre"), 0u);
    CHECK_EQ(encode_welcome(out, sizeof out, 1, 0, 0, std::string(32, 'n').c_str()), 0u);
    CHECK_EQ(encode_welcome(out, sizeof out, 1, 0, 0, "bad\x01"), 0u);
    CHECK(hex(out, encode_welcome(out, sizeof out, 1, 0, 0, "")) == "800103000000000000000000" "00");

    const usize with_commit =
        encode_welcome(out, sizeof out, 0, 5199800, 0x1a2b3c4d, "Hombre", "0123456789ab");
    CHECK_EQ(with_commit, 32u);
    CHECK(hex(out, with_commit) ==
          "80000300b8574f004d3c2b1a06486f6d6272650c303132333435363738396162");
    CHECK(hex(out, encode_welcome(out, sizeof out, 0, 5199800, 0x1a2b3c4d, "Hombre", "")) ==
          "80000300b8574f004d3c2b1a06486f6d627265");
    CHECK_EQ(encode_welcome(out, with_commit - 1, 0, 5199800, 0x1a2b3c4d, "Hombre",
                            "0123456789ab"),
             0u);
    CHECK_EQ(encode_welcome(out, sizeof out, 0, 5199800, 0x1a2b3c4d, "Hombre",
                            std::string(kMaxCommit + 1, 'c').c_str()),
             0u);
    CHECK_EQ(encode_welcome(out, sizeof out, 0, 5199800, 0x1a2b3c4d, "Hombre", "bad\x01"), 0u);
}

void replies_have_their_layouts() {
    u8 out[256];
    CHECK(hex(out, encode_done(out, sizeof out, MsgType::SendBegin, 0x01020304)) == "852004030201");
    CHECK_EQ(encode_done(out, 5, MsgType::SendBegin, 0), 0u);
    CHECK(hex(out, encode_pong(out, sizeof out, 0xdeadbeef)) == "84efbeadde");
    CHECK_EQ(encode_pong(out, 4, 1), 0u);
    CHECK(hex(out, encode_lost(out, sizeof out, 1, 70000)) == "930170110100");
    CHECK(hex(out, encode_pair_result(out, sizeof out, true)) == "8201");
    CHECK(hex(out, encode_pair_result(out, sizeof out, false)) == "8200");
    CHECK_EQ(encode_pair_result(out, 1, true), 0u);

    u8 nonce[32];
    std::memset(nonce, 0x22, sizeof nonce);
    const usize n = encode_pair_nonce(out, sizeof out, nonce);
    CHECK_EQ(n, 33u);
    CHECK(hex(out, n) == "81" + std::string(64, '2'));
    CHECK_EQ(encode_pair_nonce(out, 32, nonce), 0u);
}

void failed_and_exit_clip_and_clean_their_text() {
    u8 out[256];
    CHECK(hex(out, encode_failed(out, sizeof out, MsgType::Run, "busy")) == "863004" "00" "62757379");
    usize n = encode_failed(out, sizeof out, MsgType::Save, "a\tb\x80");
    CHECK(hex(out, n) == "865104" "00" "613f623f");
    n = encode_failed(out, sizeof out, MsgType::Run, std::string(300, 'x').c_str());
    CHECK_EQ(n, 4 + kMaxText);
    CHECK_EQ(out[2] | out[3] << 8, static_cast<int>(kMaxText));
    CHECK_EQ(encode_failed(out, 3 + kMaxText, MsgType::Run, "x"), 0u);

    n = encode_exit(out, sizeof out, 20, 0, "");
    CHECK(hex(out, n) == "911400000000" "0000");
    n = encode_exit(out, sizeof out, 0xffffffff, 1, "no\nfile");
    CHECK(hex(out, n) == "91ffffffff01" "0700" "6e6f3f66696c65");
    n = encode_exit(out, sizeof out, 0, 2, std::string(250, 'y').c_str());
    CHECK_EQ(n, 8 + kMaxText);
    CHECK_EQ(encode_exit(out, 7 + kMaxText, 0, 0, ""), 0u);
}

void discovery_asks_and_answers() {
    Bytes ask{'H', 'O', 'M', 'B', 'R', 'E', '?', 0};
    put32(ask, 1);
    CHECK(parse_discover_ask(ask.data(), ask.size()));
    CHECK(!parse_discover_ask(ask.data(), ask.size() - 1));
    Bytes longer = ask;
    longer.push_back(0);
    CHECK(!parse_discover_ask(longer.data(), longer.size()));
    Bytes later = ask;
    later[8] = 7;
    CHECK(parse_discover_ask(later.data(), later.size()));
    Bytes zero = ask;
    zero[8] = 0;
    CHECK(!parse_discover_ask(zero.data(), zero.size()));
    Bytes other = ask;
    other[6] = '!';
    CHECK(!parse_discover_ask(other.data(), other.size()));

    u8 key[kKeyBytes];
    for (u32 i = 0; i < kKeyBytes; ++i) {
        key[i] = static_cast<u8>(i);
    }
    u8 answer[kDiscoverAnswerBytes];
    CHECK_EQ(encode_discover_answer(answer, kPort, true, key), 48u);
    CHECK(hex(answer, 16) == "484f4d4252452100" "03000000" "6e19" "0100");
    CHECK(hex(answer + 16, 32) == hex(key, 32));
    encode_discover_answer(answer, kPort, false, key);
    CHECK_EQ(answer[14], 0);
}

void limits_are_as_the_protocol_states() {
    CHECK_EQ(kPort, 6510);
    CHECK_EQ(kMaxPlain, 16384u);
    CHECK_EQ(kMaxFrame, 16400u);
    CHECK_EQ(kMaxData, 16383u);
    CHECK_EQ(kTransferMax, 12u * 1024 * 1024);
    CHECK_EQ(kDiskMax, 4u * 1024 * 1024);
    CHECK_EQ(kDiskDrives, 4u);
    CHECK_EQ(static_cast<u8>(MsgType::Insert), 0x60);
    CHECK_EQ(static_cast<u8>(MsgType::Eject), 0x61);
    CHECK_EQ(static_cast<u8>(MsgType::Input), 0x70);
    CHECK_EQ(kVersion, 3);
    CHECK_EQ(kInputEventBytes, 8u);
    CHECK_EQ(kMaxInputEvents, 2047u);
}

void input_needs_whole_events_within_a_frame() {
    Bytes body((kMaxInputEvents + 1) * kInputEventBytes, 0);
    InputEvent events[kMaxInputEvents];
    usize count = 5;
    CHECK(parse_input(body.data(), kInputEventBytes, events, count));
    CHECK_EQ(count, 1u);
    CHECK(parse_input(body.data(), 2 * kInputEventBytes, events, count));
    CHECK_EQ(count, 2u);
    CHECK(parse_input(body.data(), kMaxInputEvents * kInputEventBytes, events, count));
    CHECK_EQ(count, kMaxInputEvents);
    count = 5;
    const usize bad_sizes[] = {0,
                               7,
                               9,
                               kInputEventBytes * kMaxInputEvents + 1,
                               kInputEventBytes * kMaxInputEvents + kInputEventBytes};
    for (const usize n : bad_sizes) {
        CHECK(!parse_input(body.data(), n, events, count));
        CHECK_EQ(count, 5u);
    }
}

void input_events_check_kind_fields() {
    CHECK(accepts_one_input(input_event(InputKind::Wait, 0)));
    CHECK(!accepts_one_input(input_event(InputKind::Wait, 1)));
    CHECK(!accepts_one_input(input_event(InputKind::Wait, 0, 1, 0)));
    CHECK(!accepts_one_input(input_event(InputKind::Wait, 0, 0, 1)));

    for (const InputKind k : {InputKind::KeyDown, InputKind::KeyUp}) {
        for (const u8 code : {u8{0x04}, u8{0xa4}, u8{0xe0}, u8{0xe7}}) {
            CHECK(accepts_one_input(input_event(k, code)));
        }
        for (const u8 code : {u8{0x00}, u8{0x03}, u8{0xa5}, u8{0xdf}, u8{0xe8}, u8{0xff}}) {
            CHECK(!accepts_one_input(input_event(k, code)));
        }
        CHECK(!accepts_one_input(input_event(k, 0x04, 1, 0)));
        CHECK(!accepts_one_input(input_event(k, 0x04, 0, -1)));
    }

    for (const InputKind k : {InputKind::ButtonDown, InputKind::ButtonUp}) {
        for (const u8 code : {u8{0}, u8{1}, u8{2}}) {
            CHECK(accepts_one_input(input_event(k, code)));
        }
        for (const u8 code : {u8{3}, u8{0xff}}) {
            CHECK(!accepts_one_input(input_event(k, code)));
        }
        CHECK(!accepts_one_input(input_event(k, 0, 1, 0)));
        CHECK(!accepts_one_input(input_event(k, 0, 0, -1)));
    }

    CHECK(accepts_one_input(input_event(InputKind::Move, 0, -32768, 32767)));
    CHECK(accepts_one_input(input_event(InputKind::Move, 0, 300, -300)));
    CHECK(!accepts_one_input(input_event(InputKind::Move, 1, 0, 0)));

    CHECK(accepts_one_input(input_event(InputKind::MoveTo, 0, 0, 0)));
    CHECK(accepts_one_input(input_event(InputKind::MoveTo, 0, 32767, 32767)));
    CHECK(!accepts_one_input(input_event(InputKind::MoveTo, 0, -1, 0)));
    CHECK(!accepts_one_input(input_event(InputKind::MoveTo, 0, 0, -1)));
    CHECK(!accepts_one_input(input_event(InputKind::MoveTo, 0, 1, -1)));
    CHECK(!accepts_one_input(input_event(InputKind::MoveTo, 1, 1, 1)));

    CHECK(accepts_one_input(input_event(InputKind::Wheel, 0, 1, 0)));
    CHECK(accepts_one_input(input_event(InputKind::Wheel, 0, -32768, 0)));
    CHECK(!accepts_one_input(input_event(InputKind::Wheel, 0, 0, 1)));
    CHECK(!accepts_one_input(input_event(InputKind::Wheel, 0, 0, -1)));
    CHECK(!accepts_one_input(input_event(InputKind::Wheel, 1, 0, 0)));

    for (const InputKind k : {InputKind::StickDown, InputKind::StickUp}) {
        for (u8 port = 1; port <= 2; ++port) {
            for (u8 sw = 0; sw <= 5; ++sw) {
                CHECK(accepts_one_input(input_event(k, static_cast<u8>((port << 4) | sw))));
            }
        }
        for (const u8 code : {u8{0x00}, u8{0x05}, u8{0x16}, u8{0x26}, u8{0x30}, u8{0x1f}, u8{0xff}}) {
            CHECK(!accepts_one_input(input_event(k, code)));
        }
        CHECK(!accepts_one_input(input_event(k, 0x10, 1, 0)));
        CHECK(!accepts_one_input(input_event(k, 0x10, 0, -1)));
    }

    CHECK(accepts_one_input(input_event(InputKind::Unplug, 1)));
    CHECK(!accepts_one_input(input_event(InputKind::Unplug, 0)));
    CHECK(!accepts_one_input(input_event(InputKind::Unplug, 2)));
    CHECK(!accepts_one_input(input_event(InputKind::Unplug, 1, 1, 0)));
    CHECK(!accepts_one_input(input_event(InputKind::Unplug, 1, 0, 1)));

    CHECK(accepts_one_input(input_event(InputKind::Release, 0)));
    CHECK(!accepts_one_input(input_event(InputKind::Release, 1)));
    CHECK(!accepts_one_input(input_event(InputKind::Release, 0, -1, 0)));
    CHECK(!accepts_one_input(input_event(InputKind::Release, 0, 0, 1)));

    Bytes unknown = input_event(InputKind::Wait, 0);
    unknown[2] = 12;
    CHECK(!accepts_one_input(unknown));
    unknown[2] = 255;
    CHECK(!accepts_one_input(unknown));
}

void input_decodes_every_field() {
    Bytes body;
    put_event(body, 65535, static_cast<u8>(InputKind::Wait), 0);
    put_event(body, 0, static_cast<u8>(InputKind::KeyDown), 0x04);
    put_event(body, 17, static_cast<u8>(InputKind::Move), 0, -12, 34);
    put_event(body, 600, static_cast<u8>(InputKind::MoveTo), 0, 1234, 5678);
    put_event(body, 600, static_cast<u8>(InputKind::Wheel), 0, -3, 0);
    put_event(body, 601, static_cast<u8>(InputKind::StickDown), 0x25);
    put_event(body, 602, static_cast<u8>(InputKind::Unplug), 1);
    put_event(body, 603, static_cast<u8>(InputKind::Release), 0);
    InputEvent events[kMaxInputEvents];
    usize count = 0;
    CHECK(parse_input(body.data(), body.size(), events, count));
    CHECK_EQ(count, 8u);
    CHECK_EQ(events[0].after_ms, 65535u);
    CHECK(events[0].kind == InputKind::Wait);
    CHECK_EQ(events[0].code, 0);
    CHECK(events[1].kind == InputKind::KeyDown);
    CHECK_EQ(events[1].code, 0x04);
    CHECK_EQ(events[2].after_ms, 17u);
    CHECK(events[2].kind == InputKind::Move);
    CHECK(events[2].x == -12);
    CHECK(events[2].y == 34);
    CHECK(events[3].after_ms == 600);
    CHECK(events[3].kind == InputKind::MoveTo);
    CHECK(events[3].x == 1234);
    CHECK(events[3].y == 5678);
    CHECK(events[4].kind == InputKind::Wheel);
    CHECK(events[4].x == -3);
    CHECK(events[5].after_ms == 601);
    CHECK(events[5].kind == InputKind::StickDown);
    CHECK_EQ(events[5].code, 0x25);
    CHECK(events[6].after_ms == 602);
    CHECK(events[6].kind == InputKind::Unplug);
    CHECK_EQ(events[6].code, 1);
    CHECK(events[7].after_ms == 603);
    CHECK(events[7].kind == InputKind::Release);
    CHECK_EQ(events[7].code, 0);
}

}

int main() {
    printable_needs_visible_bytes();
    pair_commit_takes_names_of_1_to_31_bytes();
    send_begin_checks_kind_size_and_path();
    run_checks_path_and_args();
    choices_are_one_byte_in_range();
    insert_checks_drive_and_size();
    eject_takes_drives_0_to_3();
    mount_archive_takes_a_size_and_a_name();
    unmount_archive_takes_a_device_with_or_without_a_colon();
    mounted_has_its_layout();
    ping_is_four_bytes();
    shot_has_no_body();
    shot_begin_has_its_layout();
    welcome_matches_the_vector();
    replies_have_their_layouts();
    failed_and_exit_clip_and_clean_their_text();
    discovery_asks_and_answers();
    input_needs_whole_events_within_a_frame();
    input_events_check_kind_fields();
    input_decodes_every_field();
    limits_are_as_the_protocol_states();
    return check::finish("test_devlink_wire");
}
