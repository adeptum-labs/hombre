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

#include "../crypto/wipe.hpp"
#include "../net/net_settings.hpp"
#include "../settings_store.hpp"
#include "noise.hpp"
#include "wire.hpp"

namespace hombre::devlink {

inline constexpr u32 kMaxPeers = 4;

struct Peer {
    bool used = false;
    u8 key[kKeyBytes]{};
    char name[kMaxName + 1]{};
};

struct LinkSettings {
    bool on = false;
    bool has_key = false;
    u8 secret[kKeyBytes]{};  // a secret: wipe every copy
    Peer peers[kMaxPeers]{};
};

inline constexpr char kKeySetting[] = "devlink.key";
inline constexpr const char* kPeerSettings[kMaxPeers] = {"devlink.peer.0", "devlink.peer.1",
                                                         "devlink.peer.2", "devlink.peer.3"};
// The settings no slot of HOMBRE.CFG may keep once a save drops or changes
// them: the old key, and a removed PC, which must not come back from the
// older slot.
inline constexpr const char* kSensitiveSettings[] = {kKeySetting, kPeerSettings[0],
                                                     kPeerSettings[1], kPeerSettings[2],
                                                     kPeerSettings[3]};
inline constexpr u32 kSensitiveSettingCount =
    sizeof kSensitiveSettings / sizeof kSensitiveSettings[0];
static_assert(kSensitiveSettingCount == 1 + kMaxPeers);

namespace link_settings_detail {

inline constexpr usize kKeyHex = 2 * kKeyBytes;
// "<64 hex> <name>".
inline constexpr usize kPeerValue = kKeyHex + 1 + kMaxName;

inline bool parse_key_hex(const char* hex, u8 (&key)[kKeyBytes]) {
    for (usize i = 0; i < kKeyBytes; ++i) {
        u8 high = 0;
        u8 low = 0;
        if (!net::net_settings_detail::hex_nibble(hex[2 * i], high) ||
            !net::net_settings_detail::hex_nibble(hex[2 * i + 1], low)) {
            return false;
        }
        key[i] = static_cast<u8>(high << 4 | low);
    }
    return true;
}

inline void copy_name(const char* name, char (&out)[kMaxName + 1]) {
    usize n = 0;
    while (n < kMaxName && name[n] != '\0') {
        out[n] = name[n];
        ++n;
    }
    while (n <= kMaxName) {
        out[n++] = '\0';
    }
}

inline bool load_peer(const char* value, Peer& out) {
    const usize length = wire_detail::length_of(value);
    if (length < kKeyHex + 2 || value[kKeyHex] != ' ' || !parse_key_hex(value, out.key) ||
        !printable(reinterpret_cast<const u8*>(value + kKeyHex + 1), length - kKeyHex - 1)) {
        out = Peer{};
        return false;
    }
    copy_name(value + kKeyHex + 1, out.name);
    out.used = true;
    return true;
}

}

// Reads devlink.on ("1"/"0"), devlink.key (64 hex) and devlink.peer.0..3
// ("<64 hex> <name>"). A malformed line is ignored, as if absent.
inline void load_settings(const settings::Text& text, LinkSettings& out) {
    namespace detail = link_settings_detail;
    crypto::secure_zero(&out, sizeof out);
    out = LinkSettings{};
    char on[2]{};
    out.on = settings::get(text, "devlink.on", on, sizeof on) && on[0] == '1';

    char hex[detail::kKeyHex + 1]{};
    if (settings::get(text, kKeySetting, hex, sizeof hex) &&
        wire_detail::length_of(hex) == detail::kKeyHex) {
        out.has_key = detail::parse_key_hex(hex, out.secret);
        if (!out.has_key) {
            crypto::secure_zero(out.secret, sizeof out.secret);
        }
    }
    crypto::secure_zero(hex, sizeof hex);

    for (u32 slot = 0; slot < kMaxPeers; ++slot) {
        char value[detail::kPeerValue + 1]{};
        if (settings::get(text, kPeerSettings[slot], value, sizeof value)) {
            detail::load_peer(value, out.peers[slot]);
        }
    }
}

// Writes them back. devlink.key is written only when has_key; an empty peer
// slot removes its line. Wipes its own hex buffers.
inline bool store_settings(const LinkSettings& in, settings::Text& text) {
    namespace detail = link_settings_detail;
    bool ok = settings::set(text, "devlink.on", in.on ? "1" : "0");
    if (in.has_key) {
        char hex[detail::kKeyHex + 1];
        net::net_settings_detail::encode_hex(in.secret, kKeyBytes, hex);
        ok = ok && settings::set(text, kKeySetting, hex);
        crypto::secure_zero(hex, sizeof hex);
    }
    for (u32 slot = 0; slot < kMaxPeers; ++slot) {
        const char* key = kPeerSettings[slot];
        const Peer& peer = in.peers[slot];
        if (!peer.used) {
            ok = ok && settings::remove(text, key);
            continue;
        }
        char value[detail::kPeerValue + 1]{};
        net::net_settings_detail::encode_hex(peer.key, kKeyBytes, value);
        value[detail::kKeyHex] = ' ';
        for (usize i = 0; i < kMaxName && peer.name[i] != '\0'; ++i) {
            value[detail::kKeyHex + 1 + i] = peer.name[i];
        }
        ok = ok && settings::set(text, key, value);
    }
    return ok;
}

// The slot of a key, or -1.
inline i32 find_peer(const LinkSettings& s, const u8 (&key)[kKeyBytes]) {
    for (u32 slot = 0; slot < kMaxPeers; ++slot) {
        if (!s.peers[slot].used) {
            continue;
        }
        bool same = true;
        for (usize i = 0; i < kKeyBytes; ++i) {
            same = same && s.peers[slot].key[i] == key[i];
        }
        if (same) {
            return static_cast<i32>(slot);
        }
    }
    return -1;
}

// Adds or renames; false when all slots are used by other keys, or when the
// name is not 1 to 31 printable bytes.
inline bool add_peer(LinkSettings& s, const u8 (&key)[kKeyBytes], const char* name) {
    const usize n = wire_detail::length_of(name);
    if (n > kMaxName || !printable(reinterpret_cast<const u8*>(name), n)) {
        return false;
    }
    i32 slot = find_peer(s, key);
    for (u32 i = 0; slot < 0 && i < kMaxPeers; ++i) {
        if (!s.peers[i].used) {
            slot = static_cast<i32>(i);
        }
    }
    if (slot < 0) {
        return false;
    }
    Peer& peer = s.peers[slot];
    peer.used = true;
    for (usize i = 0; i < kKeyBytes; ++i) {
        peer.key[i] = key[i];
    }
    link_settings_detail::copy_name(name, peer.name);
    return true;
}

// When the settings go to the boot stick again after a save failed. A save
// that drops a key or a PC must not be given up: the old line would come
// back from the stick at the next start.
class SaveRetry {
public:
    static constexpr u64 kRetryUs = 5'000'000;

    bool due(u64 now_us) const { return !failed_ || now_us >= retry_at_us_; }
    void result(bool saved, u64 now_us) {
        failed_ = !saved;
        retry_at_us_ = saved ? 0 : now_us + kRetryUs;
    }
    // The last save failed; it is tried again.
    bool failed() const { return failed_; }

private:
    bool failed_ = false;
    u64 retry_at_us_ = 0;
};

inline void remove_peer(LinkSettings& s, u32 slot) {
    if (slot < kMaxPeers) {
        s.peers[slot] = Peer{};
    }
}

}
