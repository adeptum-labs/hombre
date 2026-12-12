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
#include "pairing.hpp"
#include "wire.hpp"

namespace hombre::devlink {

enum class Phase : u8 {
    Idle,
    WaitHello,
    WaitFinish,
    PairWaitCommit,
    PairWaitReveal,
    PairConfirm,
    Ready,
    Closing,
    Closed,
};

enum class CloseReason : u8 {
    None,
    PeerClosed,
    Timeout,
    Idle,
    BadFrame,
    BadHandshake,
    BadAuth,
    BadRequest,
    TakenOver,
    NoRandom,
    Pairing,
};

// "peer closed", "timeout", ...
const char* to_string(CloseReason reason);

// What the listener does with a new connection. One session runs at a time:
// a new connection takes over only from a session that has received nothing
// for kTakeOverMs, so a PC that lost its network does not lock the owner
// out, and none is taken within kAcceptSpacingMs of the last one taken.
enum class Accept : u8 { Take, TakeOver, Refuse };

inline constexpr u64 kAcceptSpacingMs = 250;
inline constexpr u64 kTakeOverMs = 25000;

// last_accept_ms counts only when accepted_before; last_input_ms only when
// connected.
inline Accept choose_accept(u64 now_ms, bool accepted_before, u64 last_accept_ms, bool connected,
                            u64 last_input_ms) {
    if (accepted_before && now_ms - last_accept_ms < kAcceptSpacingMs) {
        return Accept::Refuse;
    }
    if (!connected) {
        return Accept::Take;
    }
    return now_ms - last_input_ms >= kTakeOverMs ? Accept::TakeOver : Accept::Refuse;
}

// What the session asks of its owner. All calls come from inside Session's
// own calls, in whatever context those run (the tick, in the kernel).
class SessionHost {
public:
    // Fills out from the seeded pool; false when it is not seeded.
    virtual bool random(u8* out, usize bytes) = 0;
    virtual bool known_peer(const u8 (&key)[kKeyBytes]) = 0;
    // True once per opened pairing window.
    virtual bool take_pairing() = 0;
    virtual void pairing_asks(u32 code, const char* name) = 0;
    // Stores the new peer; false when no slot is free.
    virtual bool pairing_accepted(const u8 (&key)[kKeyBytes], const char* name) = 0;
    virtual void pairing_over(bool paired) = 0;
    virtual void welcome(u32& kernel_bytes, u32& kernel_crc) = 0;
    // A request from a paired PC; false for a malformed one, which closes.
    virtual bool request(MsgType type, const u8* body, usize bytes) = 0;

protected:
    ~SessionHost() = default;
};

// The responder's side of one connection: framing, the Noise handshake,
// pairing and the transport messages, with every limit the protocol sets.
// Nothing received is trusted before the handshake authenticates a paired
// key, and nothing big lives on the stack: in the kernel it is one static
// object.
class Session {
public:
    static constexpr usize kOutBytes = 32 * 1024;
    static constexpr usize kReplyRoom = 512;
    static constexpr u64 kHandshakeMs = 5000;
    static constexpr u64 kPairingMs = 120000;
    static constexpr u64 kIdleMs = 60000;
    static constexpr u64 kClosingMs = 2000;

    explicit Session(SessionHost& host) : host_(host) {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // A new connection with this machine's identity. False (and Closed with
    // NoRandom) when no ephemeral key can be made.
    bool start(const KeyPair& identity, u64 now_ms);
    // Takes received bytes and returns how many it took. It stops at a frame
    // boundary when fewer than kReplyRoom bytes of out buffer are free, and
    // takes nothing once Closing or Closed.
    usize feed(const u8* data, usize bytes, u64 now_ms);
    const u8* pending(usize& bytes) const;
    void sent(usize bytes);
    // Ready only: encrypts one message. False when Ready is not the phase, the
    // message is empty or over kMaxPlain, or there is no room.
    bool send(const u8* plain, usize bytes);
    // The largest plaintext send() takes now, 0 if none.
    usize room() const;
    void tick(u64 now_ms);
    void answer_pairing(bool accept, u64 now_ms);
    // The owner's close: wipes the keys, drops what is pending, Phase::Closed.
    void close(CloseReason reason);
    void peer_closed();
    Phase phase() const { return phase_; }
    CloseReason reason() const { return reason_; }
    u64 last_input_ms() const { return last_input_; }
    const u8 (&peer_key() const)[kKeyBytes] { return rs_; }
    // The pairing name, or "" (the kernel fills it from the settings).
    const char* peer_name() const { return name_; }

private:
    bool pairing_phase() const;
    bool length_allowed(usize n) const;
    void frame(u64 now_ms);
    void handshake_hello();
    void handshake_finish(u64 now_ms);
    void pairing_commit(usize plain_bytes);
    void pairing_reveal(usize plain_bytes, u64 now_ms);
    void ready_message(usize plain_bytes);
    bool queue_raw(const u8* message, usize bytes);
    bool seal(const u8* plain, usize bytes);
    void finish_pairing(bool paired, u64 now_ms);
    void wipe();

    SessionHost& host_;
    Phase phase_ = Phase::Idle;
    CloseReason reason_ = CloseReason::None;
    Handshake hs_{};
    CipherState send_{};
    CipherState recv_{};
    u8 h_[kHashBytes]{};
    u8 rs_[kKeyBytes]{};
    u8 commit_[kCommitBytes]{};
    u8 n_r_[kNonceBytes]{};
    char name_[kMaxName + 1]{};
    bool pairing_reported_ = false;
    u64 started_ = 0;
    u64 last_input_ = 0;
    u64 pair_deadline_ = 0;
    u64 closing_since_ = 0;
    usize have_ = 0;
    usize want_ = 0;
    usize out_len_ = 0;
    u8 in_[2 + kMaxFrame]{};
    u8 plain_[kMaxPlain]{};
    u8 out_[kOutBytes]{};
};

}
