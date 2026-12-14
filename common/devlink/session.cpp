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

#include "session.hpp"

#include "../../third_party/monocypher/monocypher.h"
#include "../crypto/wipe.hpp"

namespace hombre::devlink {
namespace {

constexpr u8 kPrologue[] = {'H', 'O', 'M', 'B', 'R', 'E', '-', 'D',
                            'E', 'V', 'L', 'I', 'N', 'K', '/', '1'};
constexpr usize kHelloBytes = kKeyBytes;
constexpr usize kReplyBytes = 2 * kKeyBytes + 2 * kTagBytes;
constexpr usize kFinishBytes = kKeyBytes + 2 * kTagBytes;
constexpr usize kCommitMin = kTagBytes + 1 + kCommitBytes + 1 + 1;
constexpr usize kCommitMax = kTagBytes + 1 + kCommitBytes + 1 + kMaxName;
constexpr usize kRevealBytes = kTagBytes + 1 + kNonceBytes;
constexpr char kName[] = "Hombre";

}

const char* to_string(CloseReason reason) {
    switch (reason) {
    case CloseReason::None: return "none";
    case CloseReason::PeerClosed: return "peer closed";
    case CloseReason::Timeout: return "timeout";
    case CloseReason::Idle: return "idle";
    case CloseReason::BadFrame: return "bad frame";
    case CloseReason::BadHandshake: return "bad handshake";
    case CloseReason::BadAuth: return "bad auth";
    case CloseReason::BadRequest: return "bad request";
    case CloseReason::TakenOver: return "taken over";
    case CloseReason::NoRandom: return "no random";
    case CloseReason::Pairing: return "pairing";
    }
    return "unknown";
}

bool Session::start(const KeyPair& identity, u64 now_ms) {
    wipe();
    started_ = last_input_ = now_ms;
    KeyPair e;
    if (!host_.random(e.secret, kKeyBytes)) {
        crypto::secure_zero(&e, sizeof e);
        phase_ = Phase::Closed;
        reason_ = CloseReason::NoRandom;
        return false;
    }
    key_pair_from_secret(e);
    hs_.start(Handshake::Role::Responder, identity, e, kPrologue, sizeof kPrologue);
    crypto::secure_zero(&e, sizeof e);
    phase_ = Phase::WaitHello;
    return true;
}

bool Session::pairing_phase() const {
    return phase_ == Phase::PairWaitCommit || phase_ == Phase::PairWaitReveal ||
           phase_ == Phase::PairConfirm;
}

bool Session::length_allowed(usize n) const {
    switch (phase_) {
    case Phase::WaitHello: return n == kHelloBytes;
    case Phase::WaitFinish: return n == kFinishBytes;
    case Phase::PairWaitCommit: return n >= kCommitMin && n <= kCommitMax;
    case Phase::PairWaitReveal: return n == kRevealBytes;
    case Phase::Ready: return n > kTagBytes && n <= kMaxFrame;
    default: return false;
    }
}

usize Session::feed(const u8* data, usize bytes, u64 now_ms) {
    usize taken = 0;
    while (taken < bytes) {
        if (phase_ == Phase::Idle || phase_ == Phase::Closing || phase_ == Phase::Closed) {
            break;
        }
        if (have_ == 0 && phase_ == Phase::Ready && room() < kReplyRoom) {
            break;
        }
        if (have_ < 2) {
            in_[have_++] = data[taken++];
            if (have_ == 2) {
                want_ = static_cast<usize>(in_[0]) << 8 | in_[1];
                if (!length_allowed(want_)) {
                    close(CloseReason::BadFrame);
                }
            }
            continue;
        }
        const usize missing = 2 + want_ - have_;
        const usize take = missing < bytes - taken ? missing : bytes - taken;
        __builtin_memcpy(in_ + have_, data + taken, take);
        have_ += take;
        taken += take;
        if (have_ == 2 + want_) {
            have_ = 0;
            last_input_ = now_ms;
            frame(now_ms);
        }
    }
    return taken;
}

void Session::frame(u64 now_ms) {
    if (phase_ == Phase::WaitHello) {
        handshake_hello();
        return;
    }
    if (phase_ == Phase::WaitFinish) {
        handshake_finish(now_ms);
        return;
    }
    if (!recv_.decrypt(nullptr, 0, in_ + 2, want_, plain_)) {
        close(CloseReason::BadAuth);
        return;
    }
    const usize plain_bytes = want_ - kTagBytes;
    switch (phase_) {
    case Phase::PairWaitCommit: pairing_commit(plain_bytes); break;
    case Phase::PairWaitReveal: pairing_reveal(plain_bytes, now_ms); break;
    case Phase::Ready: ready_message(plain_bytes); break;
    default: close(CloseReason::BadFrame); break;
    }
}

void Session::handshake_hello() {
    usize payload_bytes = 0;
    u8 reply[kReplyBytes];
    usize reply_bytes = 0;
    if (!hs_.read_message(in_ + 2, want_, plain_, sizeof plain_, payload_bytes) ||
        !hs_.write_message(plain_, 0, reply, sizeof reply, reply_bytes) ||
        !queue_raw(reply, reply_bytes)) {
        close(CloseReason::BadHandshake);
        return;
    }
    phase_ = Phase::WaitFinish;
}

void Session::handshake_finish(u64 now_ms) {
    usize payload_bytes = 0;
    if (!hs_.read_message(in_ + 2, want_, plain_, sizeof plain_, payload_bytes) ||
        !hs_.split(send_, recv_)) {
        close(CloseReason::BadHandshake);
        return;
    }
    __builtin_memcpy(rs_, hs_.remote_static(), kKeyBytes);
    __builtin_memcpy(h_, hs_.hash(), kHashBytes);
    hs_.wipe();

    u8 message[13 + kMaxName + 1 + kMaxCommit];
    if (host_.known_peer(rs_)) {
        u32 kernel_bytes = 0;
        u32 kernel_crc = 0;
        const char* commit = nullptr;
        host_.welcome(kernel_bytes, kernel_crc, commit);
        seal(message, encode_welcome(message, sizeof message, 0, kernel_bytes, kernel_crc, kName,
                                     commit));
        phase_ = Phase::Ready;
    } else if (host_.take_pairing()) {
        // An unpaired PC learns nothing of the running kernel.
        seal(message, encode_welcome(message, sizeof message, 1, 0, 0, kName));
        phase_ = Phase::PairWaitCommit;
        pair_deadline_ = now_ms + kPairingMs;
    } else {
        message[0] = static_cast<u8>(MsgType::Refused);
        seal(message, 1);
        phase_ = Phase::Closing;
        closing_since_ = now_ms;
    }
}

void Session::pairing_commit(usize plain_bytes) {
    if (static_cast<MsgType>(plain_[0]) != MsgType::PairCommit ||
        !parse_pair_commit(plain_ + 1, plain_bytes - 1, commit_, name_)) {
        close(CloseReason::Pairing);
        return;
    }
    if (!host_.random(n_r_, kNonceBytes)) {
        close(CloseReason::NoRandom);
        return;
    }
    u8 message[1 + kNonceBytes];
    seal(message, encode_pair_nonce(message, sizeof message, n_r_));
    phase_ = Phase::PairWaitReveal;
}

void Session::pairing_reveal(usize plain_bytes, u64 now_ms) {
    if (static_cast<MsgType>(plain_[0]) != MsgType::PairReveal || plain_bytes != 1 + kNonceBytes) {
        close(CloseReason::Pairing);
        return;
    }
    u8 n_i[kNonceBytes];
    __builtin_memcpy(n_i, plain_ + 1, kNonceBytes);
    u8 commit[kCommitBytes];
    pair_commit(h_, n_i, commit);
    if (crypto_verify32(commit, commit_) != 0) {
        finish_pairing(false, now_ms);
        return;
    }
    const u32 code = pair_code(h_, n_i, n_r_);
    phase_ = Phase::PairConfirm;
    host_.pairing_asks(code, name_);
}

void Session::answer_pairing(bool accept, u64 now_ms) {
    if (phase_ != Phase::PairConfirm) {
        return;
    }
    finish_pairing(accept && host_.pairing_accepted(rs_, name_), now_ms);
}

// Sends the result and tells the host; a refused PC is closed once the result
// has gone out.
void Session::finish_pairing(bool paired, u64 now_ms) {
    u8 message[2];
    seal(message, encode_pair_result(message, sizeof message, paired));
    pairing_reported_ = true;
    if (paired) {
        phase_ = Phase::Ready;
        last_input_ = now_ms;
    } else {
        phase_ = Phase::Closing;
        closing_since_ = now_ms;
    }
    host_.pairing_over(paired);
}

void Session::ready_message(usize plain_bytes) {
    const auto type = static_cast<MsgType>(plain_[0]);
    const u8* body = plain_ + 1;
    const usize body_bytes = plain_bytes - 1;
    if (type == MsgType::Ping) {
        u32 token = 0;
        u8 message[5];
        if (!parse_ping(body, body_bytes, token) ||
            !seal(message, encode_pong(message, sizeof message, token))) {
            close(CloseReason::BadRequest);
        }
        return;
    }
    if (plain_[0] < static_cast<u8>(MsgType::Ping) || !host_.request(type, body, body_bytes)) {
        close(CloseReason::BadRequest);
    }
}

bool Session::queue_raw(const u8* message, usize bytes) {
    if (bytes == 0 || bytes > kOutBytes - out_len_ - 2) {
        return false;
    }
    out_[out_len_] = static_cast<u8>(bytes >> 8);
    out_[out_len_ + 1] = static_cast<u8>(bytes);
    __builtin_memcpy(out_ + out_len_ + 2, message, bytes);
    out_len_ += 2 + bytes;
    return true;
}

bool Session::seal(const u8* plain, usize bytes) {
    if (bytes == 0 || bytes > kMaxPlain || out_len_ + 2 + bytes + kTagBytes > kOutBytes) {
        return false;
    }
    const usize frame_bytes = bytes + kTagBytes;
    if (!send_.encrypt(nullptr, 0, plain, bytes, out_ + out_len_ + 2)) {
        return false;
    }
    out_[out_len_] = static_cast<u8>(frame_bytes >> 8);
    out_[out_len_ + 1] = static_cast<u8>(frame_bytes);
    out_len_ += 2 + frame_bytes;
    return true;
}

bool Session::send(const u8* plain, usize bytes) {
    return phase_ == Phase::Ready && seal(plain, bytes);
}

usize Session::room() const {
    if (phase_ != Phase::Ready || out_len_ + 2 + kTagBytes >= kOutBytes) {
        return 0;
    }
    const usize room = kOutBytes - out_len_ - 2 - kTagBytes;
    return room < kMaxPlain ? room : kMaxPlain;
}

const u8* Session::pending(usize& bytes) const {
    bytes = out_len_;
    return out_;
}

void Session::sent(usize bytes) {
    if (bytes >= out_len_) {
        out_len_ = 0;
        return;
    }
    __builtin_memmove(out_, out_ + bytes, out_len_ - bytes);
    out_len_ -= bytes;
}

void Session::tick(u64 now_ms) {
    switch (phase_) {
    case Phase::WaitHello:
    case Phase::WaitFinish:
        if (now_ms - started_ >= kHandshakeMs) {
            close(CloseReason::Timeout);
        }
        break;
    case Phase::PairWaitCommit:
    case Phase::PairWaitReveal:
    case Phase::PairConfirm:
        if (now_ms >= pair_deadline_) {
            close(CloseReason::Timeout);
        }
        break;
    case Phase::Ready:
        if (now_ms - last_input_ >= kIdleMs) {
            close(CloseReason::Idle);
        }
        break;
    case Phase::Closing:
        if (out_len_ == 0) {
            close(CloseReason::None);
        } else if (now_ms - closing_since_ >= kClosingMs) {
            close(CloseReason::Timeout);
        }
        break;
    default: break;
    }
}

void Session::close(CloseReason reason) {
    if (phase_ == Phase::Closed) {
        return;
    }
    if (pairing_phase() && !pairing_reported_) {
        pairing_reported_ = true;
        host_.pairing_over(false);
    }
    send_.wipe();
    recv_.wipe();
    hs_.wipe();
    out_len_ = 0;
    have_ = 0;
    phase_ = Phase::Closed;
    reason_ = reason;
}

void Session::peer_closed() { close(CloseReason::PeerClosed); }

void Session::wipe() {
    send_.wipe();
    recv_.wipe();
    hs_.wipe();
    crypto::secure_zero(plain_, sizeof plain_);
    crypto::secure_zero(h_, sizeof h_);
    crypto::secure_zero(rs_, sizeof rs_);
    crypto::secure_zero(commit_, sizeof commit_);
    crypto::secure_zero(n_r_, sizeof n_r_);
    crypto::secure_zero(name_, sizeof name_);
    phase_ = Phase::Idle;
    reason_ = CloseReason::None;
    pairing_reported_ = false;
    started_ = last_input_ = pair_deadline_ = closing_since_ = 0;
    have_ = want_ = out_len_ = 0;
}

}
