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
#include "devlink/link_settings.hpp"

#include <cstring>
#include <string>

using namespace hombre;
using namespace hombre::devlink;

namespace {

// The published cacophony responder secret, and the two static public keys
// of the test vectors.
constexpr const char* kSecretHex = "4a3acbfdb163dec651dfa3194dece676d437029c62a408b4c5ea9114246e4893";
constexpr const char* kPcHex = "6bc3822a2aa7f4e6981d6538692b3cdf3e6df9eea6ed269eb41d93c22757b75a";
constexpr const char* kOtherHex = "31e0303fd6418d2f8c0e78b91f22e8caed0fbe48656dcf4767e4834f701b8f62";

void key_from_hex(const char* hex, u8 (&key)[kKeyBytes]) {
    for (usize i = 0; i < kKeyBytes; ++i) {
        key[i] = static_cast<u8>(std::stoi(std::string(hex + 2 * i, 2), nullptr, 16));
    }
}

settings::Text text_of(const std::string& body) {
    settings::Text text;
    std::memcpy(text.data, body.data(), body.size());
    text.length = static_cast<u32>(body.size());
    return text;
}

std::string value_of(const settings::Text& text, const char* key) {
    char value[128];
    return settings::get(text, key, value, sizeof value) ? std::string(value) : std::string("-");
}

void settings_round_trip_and_keep_other_lines() {
    LinkSettings in;
    in.on = true;
    in.has_key = true;
    key_from_hex(kSecretHex, in.secret);
    u8 pc[kKeyBytes];
    u8 other[kKeyBytes];
    key_from_hex(kPcHex, pc);
    key_from_hex(kOtherHex, other);
    CHECK(add_peer(in, pc, "test-pc"));
    CHECK(add_peer(in, other, "laptop two"));

    settings::Text text = text_of("wifi.ssid=6e6574\n");
    CHECK(store_settings(in, text));
    CHECK(value_of(text, "wifi.ssid") == "6e6574");
    CHECK(value_of(text, "devlink.on") == "1");
    CHECK(value_of(text, "devlink.key") == kSecretHex);
    CHECK(value_of(text, "devlink.peer.0") == std::string(kPcHex) + " test-pc");
    CHECK(value_of(text, "devlink.peer.1") == std::string(kOtherHex) + " laptop two");
    CHECK(value_of(text, "devlink.peer.2") == "-");

    LinkSettings out;
    load_settings(text, out);
    CHECK(out.on);
    CHECK(out.has_key);
    CHECK(std::memcmp(out.secret, in.secret, kKeyBytes) == 0);
    CHECK(out.peers[0].used && out.peers[1].used);
    CHECK(!out.peers[2].used && !out.peers[3].used);
    CHECK(std::string(out.peers[0].name) == "test-pc");
    CHECK(std::string(out.peers[1].name) == "laptop two");
    CHECK_EQ(find_peer(out, pc), 0);
    CHECK_EQ(find_peer(out, other), 1);

    out.on = false;
    CHECK(store_settings(out, text));
    CHECK(value_of(text, "devlink.on") == "0");
    load_settings(text, out);
    CHECK(!out.on);
}

void no_key_writes_no_key_line() {
    LinkSettings in;
    settings::Text text = text_of("");
    CHECK(store_settings(in, text));
    CHECK(value_of(text, "devlink.key") == "-");
    CHECK(value_of(text, "devlink.on") == "0");
    LinkSettings out;
    load_settings(text, out);
    CHECK(!out.has_key);
    CHECK(!out.on);
}

void malformed_lines_are_ignored() {
    const std::string pc(kPcHex);
    settings::Text text = text_of(
        "devlink.on=yes\n"
        "devlink.key=" + std::string(kSecretHex).substr(0, 62) + "zz\n"
        "devlink.peer.0=" + pc + "\n"
        "devlink.peer.1=" + pc.substr(0, 63) + " short\n"
        "devlink.peer.2=" + pc + "-name\n"
        "devlink.peer.3=" + pc + " " + std::string(32, 'n') + "\n");
    LinkSettings out;
    load_settings(text, out);
    CHECK(!out.on);
    CHECK(!out.has_key);
    for (u8 byte : out.secret) {
        CHECK_EQ(byte, 0);
    }
    for (const Peer& peer : out.peers) {
        CHECK(!peer.used);
    }

    text = text_of("devlink.key=" + std::string(kSecretHex) + "00\n"
                   "devlink.peer.2=" + pc + " ok\n");
    load_settings(text, out);
    CHECK(!out.has_key);
    CHECK(out.peers[2].used);
    CHECK(std::string(out.peers[2].name) == "ok");
}

void loading_clears_what_was_there() {
    LinkSettings out;
    out.has_key = true;
    std::memset(out.secret, 0x5a, sizeof out.secret);
    out.peers[3].used = true;
    load_settings(text_of(""), out);
    CHECK(!out.has_key);
    CHECK(!out.peers[3].used);
    for (u8 byte : out.secret) {
        CHECK_EQ(byte, 0);
    }
}

void add_peer_renames_and_fills_up() {
    LinkSettings s;
    u8 key[kKeyBytes] = {};
    for (u32 i = 0; i < kMaxPeers; ++i) {
        key[0] = static_cast<u8>(i + 1);
        CHECK(add_peer(s, key, "pc"));
    }
    key[0] = 99;
    CHECK(!add_peer(s, key, "fifth"));
    CHECK_EQ(find_peer(s, key), -1);

    key[0] = 3;
    CHECK(add_peer(s, key, "renamed"));
    CHECK_EQ(find_peer(s, key), 2);
    CHECK(std::string(s.peers[2].name) == "renamed");

    remove_peer(s, 1);
    CHECK(!s.peers[1].used);
    key[0] = 99;
    CHECK(add_peer(s, key, "fifth"));
    CHECK_EQ(find_peer(s, key), 1);
    remove_peer(s, kMaxPeers);  // out of range: nothing happens

    key[0] = 100;
    remove_peer(s, 0);
    CHECK(!add_peer(s, key, ""));
    CHECK(!add_peer(s, key, "tab\there"));
    CHECK(!add_peer(s, key, std::string(32, 'n').c_str()));
    CHECK(add_peer(s, key, std::string(31, 'n').c_str()));
}

void removing_a_peer_removes_its_line() {
    LinkSettings s;
    u8 pc[kKeyBytes];
    key_from_hex(kPcHex, pc);
    u8 other[kKeyBytes];
    key_from_hex(kOtherHex, other);
    CHECK(add_peer(s, pc, "test-pc"));
    CHECK(add_peer(s, other, "other"));
    settings::Text text = text_of("monitor.theme=blue\n");
    CHECK(store_settings(s, text));
    CHECK(value_of(text, "devlink.peer.0") != "-");

    remove_peer(s, 0);
    CHECK(store_settings(s, text));
    CHECK(value_of(text, "devlink.peer.0") == "-");
    CHECK(value_of(text, "devlink.peer.1") == std::string(kOtherHex) + " other");
    CHECK(value_of(text, "monitor.theme") == "blue");
    CHECK(std::string(text.data, text.length).find(kPcHex) == std::string::npos);
}

// Saves the settings into file as the boot store does, with the sensitive
// list beside the wired one; returns how many slots the save wrote.
u32 save(u8* file, const LinkSettings& in) {
    settings::Text newest;
    const settings::Choice choice = settings::choose(file, newest);
    settings::Text text = newest;
    CHECK(store_settings(in, text));
    const settings::SavePlan plan =
        settings::plan_save(choice, newest, text, kSensitiveSettings, kSensitiveSettingCount);
    for (u32 i = 0; i < plan.count; ++i) {
        CHECK(settings::encode_slot(text, plan.sequence[i], file + plan.slot[i] * settings::kSlotBytes));
    }
    return plan.count;
}

bool file_holds(const u8* file, const char* text) {
    const std::string all(reinterpret_cast<const char*>(file), settings::kFileBytes);
    return all.find(text) != std::string::npos;
}

void no_slot_keeps_a_removed_pc_or_an_old_key() {
    CHECK_EQ(kSensitiveSettingCount, 5u);
    CHECK(std::string(kSensitiveSettings[0]) == "devlink.key");
    for (u32 slot = 0; slot < kMaxPeers; ++slot) {
        CHECK(std::string(kSensitiveSettings[1 + slot]) == "devlink.peer." + std::to_string(slot));
    }

    static u8 file[settings::kFileBytes];
    LinkSettings s;
    s.has_key = true;
    key_from_hex(kSecretHex, s.secret);
    u8 pc[kKeyBytes];
    u8 other[kKeyBytes];
    key_from_hex(kPcHex, pc);
    key_from_hex(kOtherHex, other);
    CHECK(add_peer(s, pc, "test-pc"));
    CHECK(add_peer(s, other, "other"));
    CHECK_EQ(save(file, s), 1u);
    s.on = true;
    CHECK_EQ(save(file, s), 1u);  // nothing sensitive changed
    CHECK(file_holds(file, kPcHex));

    remove_peer(s, 0);
    CHECK_EQ(save(file, s), 2u);
    CHECK(!file_holds(file, kPcHex));
    CHECK(file_holds(file, kOtherHex));

    // A new key: neither slot keeps the old one.
    CHECK(file_holds(file, kSecretHex));
    key_from_hex(kOtherHex, s.secret);
    CHECK_EQ(save(file, s), 2u);
    CHECK(!file_holds(file, kSecretHex));

    settings::Text newest;
    settings::choose(file, newest);
    LinkSettings loaded;
    load_settings(newest, loaded);
    CHECK(loaded.on && loaded.has_key);
    CHECK(!loaded.peers[0].used);
    CHECK_EQ(find_peer(loaded, other), 1);
}

void a_failed_save_is_tried_again_later() {
    SaveRetry retry;
    CHECK(retry.due(0));
    CHECK(!retry.failed());
    retry.result(false, 1'000'000);
    CHECK(retry.failed());
    CHECK(!retry.due(1'000'000));
    CHECK(!retry.due(1'000'000 + SaveRetry::kRetryUs - 1));
    CHECK(retry.due(1'000'000 + SaveRetry::kRetryUs));
    retry.result(false, 7'000'000);
    CHECK(!retry.due(7'000'000 + SaveRetry::kRetryUs - 1));
    retry.result(true, 13'000'000);
    CHECK(!retry.failed());
    CHECK(retry.due(13'000'000));
}

}

int main() {
    settings_round_trip_and_keep_other_lines();
    no_key_writes_no_key_line();
    malformed_lines_are_ignored();
    loading_clears_what_was_there();
    add_peer_renames_and_fills_up();
    removing_a_peer_removes_its_line();
    no_slot_keeps_a_removed_pc_or_an_old_key();
    a_failed_save_is_tried_again_later();
    return check::finish("test_devlink_settings");
}
