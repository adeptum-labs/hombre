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
#include "devlink/session.hpp"

#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::devlink;

namespace {

using Bytes = std::vector<u8>;

Bytes from_hex(const char* text) {
    Bytes out;
    for (usize i = 0; text[i] != 0 && text[i + 1] != 0; i += 2) {
        out.push_back(static_cast<u8>(std::stoi(std::string(text + i, 2), nullptr, 16)));
    }
    return out;
}

std::string hex(const u8* data, usize bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (usize i = 0; i < bytes; ++i) {
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 0x0f]);
    }
    return out;
}

std::string hex(const Bytes& data) { return hex(data.data(), data.size()); }

// The published cacophony keys: the PC is the initiator, Hombre the responder.
constexpr const char* kPcStatic = "e61ef9919cde45dd5f82166404bd08e38bceb5dfdfded0a34c8df7ed542214d1";
constexpr const char* kPcEphemeral = "893e28b9dc6ca8d611ab664754b8ceb7bac5117349a4439a6b0569da977c464a";
constexpr const char* kHombreStatic = "4a3acbfdb163dec651dfa3194dece676d437029c62a408b4c5ea9114246e4893";
constexpr const char* kHombreEphemeral = "bbdb4cdbd309f1a1f2e1456967fe288cadd6f712d65dc7b7793d5e63da6b375b";

constexpr const char* kM2Frame =
    "0060"
    "95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f1448088430505b6745ce64a5f33f0e8e3b83f"
    "11ce8802bca507f4f2d8b564dbe277e19661328d86fd63f77657df58cf6f58c916fcb9b9ece1ed2e2f33753621d6"
    "cbd3ba01";
constexpr const char* kWelcomeFrame =
    "00233f379dce08a9d9cc30f5556415978e2a17c6950a484c62f291a49ac3a71e60e6633145";
constexpr const char* kPairCommitFrame =
    "0039f0fc9c1c1298c0f63fcba38af54c0fa56a112b83d444b07aea4b7ff92597b9e3d77181370e83bc5d7244c635"
    "66d49c651b8fe17ccff9b76149";

KeyPair key_pair(const char* secret_hex) {
    KeyPair pair;
    const Bytes secret = from_hex(secret_hex);
    std::memcpy(pair.secret, secret.data(), kKeyBytes);
    key_pair_from_secret(pair);
    return pair;
}

Bytes framed(const Bytes& message) {
    Bytes out{static_cast<u8>(message.size() >> 8), static_cast<u8>(message.size())};
    out.insert(out.end(), message.begin(), message.end());
    return out;
}

struct FakeHost final : SessionHost {
    Session* session = nullptr;
    bool random_works = true;
    std::vector<Bytes> randoms;
    bool known = true;
    bool pairing_open = false;
    bool slot_free = true;
    bool flood = false;
    std::vector<std::string> calls;
    u32 code = 0;
    std::string asked_name;
    Bytes stored_key;
    std::string stored_name;
    std::string commit_text;
    std::vector<Bytes> requests;

    bool random(u8* out, usize bytes) override {
        calls.push_back("random");
        if (!random_works || randoms.empty() || randoms.front().size() != bytes) {
            return false;
        }
        std::memcpy(out, randoms.front().data(), bytes);
        randoms.erase(randoms.begin());
        return true;
    }
    bool known_peer(const u8 (&)[kKeyBytes]) override { return known; }
    bool take_pairing() override {
        calls.push_back("take_pairing");
        const bool open = pairing_open;
        pairing_open = false;
        return open;
    }
    void pairing_asks(u32 asked_code, const char* name) override {
        calls.push_back("pairing_asks");
        code = asked_code;
        asked_name = name;
    }
    bool pairing_accepted(const u8 (&key)[kKeyBytes], const char* name) override {
        calls.push_back("pairing_accepted");
        if (!slot_free) {
            return false;
        }
        stored_key.assign(key, key + kKeyBytes);
        stored_name = name;
        return true;
    }
    void pairing_over(bool paired) override {
        calls.push_back(paired ? "pairing_over 1" : "pairing_over 0");
    }
    void welcome(u32& kernel_bytes, u32& kernel_crc, const char*& commit) override {
        kernel_bytes = 5199800;
        kernel_crc = 0x1a2b3c4d;
        commit = commit_text.c_str();
    }
    bool request(MsgType type, const u8* body, usize bytes) override {
        Bytes request{static_cast<u8>(type)};
        request.insert(request.end(), body, body + bytes);
        requests.push_back(request);
        if (type != MsgType::Log) {
            return false;
        }
        // LOG answers with as much as fits, as a log stream would.
        const Bytes chunk(1000, 0x92);
        while (flood && session->room() >= Session::kReplyRoom) {
            CHECK(session->send(chunk.data(), session->room() < 1000 ? session->room() : 1000));
        }
        return true;
    }

    usize count(const std::string& call) const {
        usize n = 0;
        for (const std::string& c : calls) {
            n += c == call ? 1 : 0;
        }
        return n;
    }
};

// A PC: the initiator, with the vector keys, and the transport ciphers once
// the handshake is over.
struct Pc {
    Handshake hs;
    CipherState send;
    CipherState receive;

    Pc() {
        const u8 prologue[] = {'H', 'O', 'M', 'B', 'R', 'E', '-', 'D',
                               'E', 'V', 'L', 'I', 'N', 'K', '/', '1'};
        hs.start(Handshake::Role::Initiator, key_pair(kPcStatic), key_pair(kPcEphemeral), prologue,
                 sizeof prologue);
    }

    Bytes write() {
        u8 out[128];
        usize out_bytes = 0;
        const u8 none = 0;
        CHECK(hs.write_message(&none, 0, out, sizeof out, out_bytes));
        return framed(Bytes(out, out + out_bytes));
    }

    void read(const Bytes& frame) {
        u8 plain[16];
        usize plain_bytes = 0;
        CHECK(hs.read_message(frame.data() + 2, frame.size() - 2, plain, sizeof plain, plain_bytes));
        CHECK_EQ(plain_bytes, 0u);
    }

    void split() { CHECK(hs.split(send, receive)); }

    Bytes seal(const Bytes& plain) {
        Bytes sealed(plain.size() + kTagBytes);
        CHECK(send.encrypt(nullptr, 0, plain.data(), plain.size(), sealed.data()));
        return framed(sealed);
    }

    // Opens every frame in bytes, in order.
    std::vector<Bytes> open_all(const Bytes& bytes) {
        std::vector<Bytes> out;
        usize at = 0;
        while (at + 2 <= bytes.size()) {
            const usize n = static_cast<usize>(bytes[at]) << 8 | bytes[at + 1];
            CHECK(at + 2 + n <= bytes.size());
            Bytes plain(n - kTagBytes + 1);
            CHECK(receive.decrypt(nullptr, 0, bytes.data() + at + 2, n, plain.data()));
            plain.pop_back();
            out.push_back(plain);
            at += 2 + n;
        }
        CHECK_EQ(at, bytes.size());
        return out;
    }
};

struct Rig {
    FakeHost host;
    std::unique_ptr<Session> session = std::make_unique<Session>(host);
    Pc pc;
    u64 now = 1000;

    Rig() {
        host.session = session.get();
        host.randoms.push_back(from_hex(kHombreEphemeral));
        host.randoms.push_back(Bytes(kNonceBytes, 0x22));
    }

    Bytes take() {
        usize n = 0;
        const u8* p = session->pending(n);
        Bytes out(p, p + n);
        session->sent(n);
        return out;
    }

    usize feed(const Bytes& bytes) { return session->feed(bytes.data(), bytes.size(), now); }

    void start() { CHECK(session->start(key_pair(kHombreStatic), now)); }

    // Runs the handshake up to the first message after it.
    Bytes handshake() {
        start();
        CHECK_EQ(feed(pc.write()), 34u);
        pc.read(take());
        CHECK_EQ(feed(pc.write()), 66u);
        pc.split();
        return take();
    }

    void ready() {
        const std::vector<Bytes> welcome = pc.open_all(handshake());
        CHECK_EQ(welcome.size(), 1u);
        CHECK(session->phase() == Phase::Ready);
    }

    // Pairing as far as Hombre asks the owner, with n_i = 32 x 0x11.
    void to_confirm() {
        host.known = false;
        host.pairing_open = true;
        const std::vector<Bytes> welcome = pc.open_all(handshake());
        CHECK(hex(welcome.at(0)) == "80010100000000000000000006486f6d627265");
        CHECK(session->phase() == Phase::PairWaitCommit);
        Bytes commit = from_hex("01a834a82f0fc21c0779585fbf303d1a5296a35b8a70771f7253f3fdbc1a2173cb07"
                                "746573742d7063");
        const Bytes commit_frame = pc.seal(commit);
        CHECK(hex(commit_frame) == kPairCommitFrame);
        CHECK_EQ(feed(commit_frame), commit_frame.size());
        const std::vector<Bytes> nonce = pc.open_all(take());
        CHECK(hex(nonce.at(0)) == "81" + std::string(64, '2'));
        CHECK(session->phase() == Phase::PairWaitReveal);
        Bytes reveal(1 + kNonceBytes, 0x11);
        reveal[0] = static_cast<u8>(MsgType::PairReveal);
        feed(pc.seal(reveal));
        CHECK(session->phase() == Phase::PairConfirm);
    }

    void expect_closed(CloseReason reason) {
        CHECK(session->phase() == Phase::Closed);
        CHECK_EQ(session->reason(), reason);
        usize n = 1;
        session->pending(n);
        CHECK_EQ(n, 0u);
        // Closed means the keys are gone: nothing can be sent.
        const u8 byte = 1;
        CHECK(!session->send(&byte, 1));
        CHECK_EQ(session->room(), 0u);
    }
};

Bytes ping(u32 token) {
    return Bytes{static_cast<u8>(MsgType::Ping), static_cast<u8>(token), static_cast<u8>(token >> 8),
                 static_cast<u8>(token >> 16), static_cast<u8>(token >> 24)};
}

void known_peer_gets_welcome_and_pong() {
    Rig rig;
    rig.start();
    CHECK(rig.session->phase() == Phase::WaitHello);
    for (u8 byte : rig.pc.write()) {
        CHECK_EQ(rig.session->feed(&byte, 1, rig.now), 1u);
    }
    CHECK(rig.session->phase() == Phase::WaitFinish);
    usize n = 0;
    const u8* p = rig.session->pending(n);
    rig.pc.read(Bytes(p, p + n));
    CHECK_EQ(rig.feed(rig.pc.write()), 66u);
    CHECK(rig.session->phase() == Phase::Ready);
    p = rig.session->pending(n);
    CHECK(hex(p, n) == std::string(kM2Frame) + kWelcomeFrame);
    const Bytes welcome(p + 2 + 96, p + n);
    rig.session->sent(n);
    rig.session->pending(n);
    CHECK_EQ(n, 0u);
    CHECK(hex(rig.session->peer_key(), kKeyBytes) ==
          hex(key_pair(kPcStatic).public_key, kKeyBytes));

    rig.pc.split();
    CHECK(hex(rig.pc.open_all(welcome).at(0)) == "80000100b8574f004d3c2b1a06486f6d627265");
    rig.feed(rig.pc.seal(ping(0x01020304)));
    const std::vector<Bytes> replies = rig.pc.open_all(rig.take());
    CHECK_EQ(replies.size(), 1u);
    CHECK(hex(replies[0]) == "8404030201");
    CHECK(rig.host.requests.empty());
}

void known_peer_welcome_carries_the_commit() {
    Rig rig;
    rig.host.commit_text = "0123456789ab";
    const std::vector<Bytes> welcome = rig.pc.open_all(rig.handshake());
    CHECK_EQ(welcome.size(), 1u);
    CHECK(hex(welcome.at(0)) ==
          "80000100b8574f004d3c2b1a06486f6d6272650c303132333435363738396162");
}

void pairing_welcome_leaves_out_the_commit() {
    Rig rig;
    rig.host.known = false;
    rig.host.pairing_open = true;
    rig.host.commit_text = "0123456789ab";
    const std::vector<Bytes> welcome = rig.pc.open_all(rig.handshake());
    CHECK_EQ(welcome.size(), 1u);
    CHECK(hex(welcome.at(0)) == "80010100000000000000000006486f6d627265");
}

void unknown_peer_is_refused() {
    Rig rig;
    rig.host.known = false;
    const std::vector<Bytes> replies = rig.pc.open_all(rig.handshake());
    CHECK_EQ(replies.size(), 1u);
    CHECK(hex(replies[0]) == "83");
    CHECK(rig.session->phase() == Phase::Closing);
    CHECK_EQ(rig.host.count("take_pairing"), 1u);
    rig.session->tick(rig.now);
    rig.expect_closed(CloseReason::None);
    CHECK_EQ(rig.host.count("pairing_over 0"), 0u);
}

void refusal_still_pending_times_out() {
    Rig rig;
    rig.host.known = false;
    rig.start();
    rig.feed(rig.pc.write());
    rig.pc.read(rig.take());
    rig.feed(rig.pc.write());
    CHECK(rig.session->phase() == Phase::Closing);
    rig.session->tick(rig.now + Session::kClosingMs - 1);
    CHECK(rig.session->phase() == Phase::Closing);
    rig.session->tick(rig.now + Session::kClosingMs);
    rig.expect_closed(CloseReason::Timeout);
}

void pairing_accepted_stores_the_pc() {
    Rig rig;
    rig.to_confirm();
    CHECK_EQ(rig.host.code, 811759u);
    CHECK(rig.host.asked_name == "test-pc");
    CHECK(std::string(rig.session->peer_name()) == "test-pc");
    usize n = 1;
    rig.session->pending(n);
    CHECK_EQ(n, 0u);

    rig.now += 30000;
    rig.session->answer_pairing(true, rig.now);
    CHECK(rig.session->phase() == Phase::Ready);
    const KeyPair pc = key_pair(kPcStatic);
    CHECK(rig.host.stored_key == Bytes(pc.public_key, pc.public_key + kKeyBytes));
    CHECK(rig.host.stored_name == "test-pc");
    CHECK_EQ(rig.host.count("pairing_over 1"), 1u);
    CHECK_EQ(rig.session->last_input_ms(), rig.now);
    CHECK(hex(rig.pc.open_all(rig.take()).at(0)) == "8201");

    // Once paired, the same session takes requests, and pairing types are refused.
    rig.feed(rig.pc.seal(ping(7)));
    CHECK(hex(rig.pc.open_all(rig.take()).at(0)) == "8407000000");
    rig.session->tick(rig.now + Session::kPairingMs + 1);
    CHECK(rig.session->phase() == Phase::Closed);  // idle by then
    CHECK_EQ(rig.session->reason(), CloseReason::Idle);
    CHECK_EQ(rig.host.count("pairing_over 0"), 0u);
}

void pairing_rejected_closes() {
    Rig rig;
    rig.to_confirm();
    rig.session->answer_pairing(false, rig.now);
    CHECK(rig.session->phase() == Phase::Closing);
    CHECK(hex(rig.pc.open_all(rig.take()).at(0)) == "8200");
    CHECK_EQ(rig.host.count("pairing_over 0"), 1u);
    CHECK_EQ(rig.host.count("pairing_accepted"), 0u);
    rig.session->tick(rig.now);
    rig.expect_closed(CloseReason::None);
    CHECK_EQ(rig.host.count("pairing_over 0"), 1u);
}

void pairing_without_a_free_slot_fails() {
    Rig rig;
    rig.host.slot_free = false;
    rig.to_confirm();
    rig.session->answer_pairing(true, rig.now);
    CHECK(rig.session->phase() == Phase::Closing);
    CHECK(hex(rig.pc.open_all(rig.take()).at(0)) == "8200");
    CHECK_EQ(rig.host.count("pairing_over 0"), 1u);
}

void wrong_reveal_fails_the_commitment() {
    Rig rig;
    rig.host.known = false;
    rig.host.pairing_open = true;
    rig.pc.open_all(rig.handshake());
    const Bytes commit = from_hex("01a834a82f0fc21c0779585fbf303d1a5296a35b8a70771f7253f3fdbc1a2173cb"
                                  "07746573742d7063");
    rig.feed(rig.pc.seal(commit));
    rig.pc.open_all(rig.take());
    Bytes reveal(1 + kNonceBytes, 0x12);
    reveal[0] = static_cast<u8>(MsgType::PairReveal);
    rig.feed(rig.pc.seal(reveal));
    CHECK(rig.session->phase() == Phase::Closing);
    CHECK(hex(rig.pc.open_all(rig.take()).at(0)) == "8200");
    CHECK_EQ(rig.host.count("pairing_asks"), 0u);
    CHECK_EQ(rig.host.count("pairing_over 0"), 1u);
}

void frame_during_confirm_closes() {
    Rig rig;
    rig.to_confirm();
    const usize taken = rig.feed(rig.pc.seal(ping(1)));
    CHECK_EQ(taken, 2u);
    rig.expect_closed(CloseReason::BadFrame);
    CHECK_EQ(rig.host.count("pairing_over 0"), 1u);
    rig.session->answer_pairing(true, rig.now);
    CHECK_EQ(rig.host.count("pairing_accepted"), 0u);
}

void pairing_times_out() {
    Rig rig;
    rig.to_confirm();
    rig.session->tick(rig.now + Session::kPairingMs - 1);
    CHECK(rig.session->phase() == Phase::PairConfirm);
    rig.session->tick(rig.now + Session::kPairingMs);
    rig.expect_closed(CloseReason::Timeout);
    CHECK_EQ(rig.host.count("pairing_over 0"), 1u);
}

void bad_pairing_messages_close() {
    Rig rig;
    rig.host.known = false;
    rig.host.pairing_open = true;
    rig.pc.open_all(rig.handshake());
    // The right size for a commit, but a ping inside.
    Bytes wrong(1 + 32 + 1 + 1, 0x41);
    wrong[0] = static_cast<u8>(MsgType::Ping);
    wrong[33] = 1;
    rig.feed(rig.pc.seal(wrong));
    rig.expect_closed(CloseReason::Pairing);
    CHECK_EQ(rig.host.count("pairing_over 0"), 1u);

    Rig other;
    other.host.known = false;
    other.host.pairing_open = true;
    other.pc.open_all(other.handshake());
    Bytes commit_with_bad_name = from_hex("01a834a82f0fc21c0779585fbf303d1a5296a35b8a70771f7253f3fdb"
                                          "c1a2173cb0774657374097063");
    other.feed(other.pc.seal(commit_with_bad_name));
    other.expect_closed(CloseReason::Pairing);
}

void hello_lengths_other_than_32_close() {
    for (u16 length : {u16{31}, u16{33}, u16{0}}) {
        Rig rig;
        rig.start();
        const u8 header[] = {static_cast<u8>(length >> 8), static_cast<u8>(length), 0};
        CHECK_EQ(rig.session->feed(header, sizeof header, rig.now), 2u);
        rig.expect_closed(CloseReason::BadFrame);
    }
}

void finish_lengths_other_than_64_close() {
    Rig rig;
    rig.start();
    rig.feed(rig.pc.write());
    rig.pc.read(rig.take());
    Bytes m3 = rig.pc.write();
    m3[1] = 63;
    rig.feed(m3);
    rig.expect_closed(CloseReason::BadFrame);
}

void nothing_past_a_refused_finish_is_taken() {
    Rig rig;
    rig.host.known = false;
    rig.start();
    CHECK_EQ(rig.feed(rig.pc.write()), 34u);
    rig.pc.read(rig.take());
    Bytes m3 = rig.pc.write();
    m3.resize(m3.size() + 100, 0x42);
    CHECK_EQ(rig.feed(m3), 66u);
    CHECK(rig.session->phase() == Phase::Closing);
    CHECK_EQ(rig.feed(m3), 0u);
}

void frames_after_the_handshake_follow_in_one_feed() {
    Rig rig;
    rig.start();
    rig.feed(rig.pc.write());
    rig.pc.read(rig.take());
    Bytes all = rig.pc.write();
    rig.pc.split();
    const Bytes p = rig.pc.seal(ping(9));
    all.insert(all.end(), p.begin(), p.end());
    CHECK_EQ(rig.feed(all), all.size());
    const std::vector<Bytes> replies = rig.pc.open_all(rig.take());
    CHECK_EQ(replies.size(), 2u);
    CHECK(hex(replies[1]) == "8409000000");
}

void handshake_garbage_closes() {
    Rig rig;
    rig.start();
    Bytes m1 = rig.pc.write();
    rig.feed(m1);
    rig.take();
    Bytes m3(66, 0x33);
    m3[0] = 0;
    m3[1] = 64;
    rig.feed(m3);
    rig.expect_closed(CloseReason::BadHandshake);

    Rig zero;
    zero.start();
    Bytes low_order(34, 0);
    low_order[1] = 32;
    zero.feed(low_order);
    zero.expect_closed(CloseReason::BadHandshake);
}

void ready_frame_lengths_are_bounded() {
    for (usize length : {kMaxFrame + 1, kTagBytes, usize{0}}) {
        Rig rig;
        rig.ready();
        const u8 header[] = {static_cast<u8>(length >> 8), static_cast<u8>(length)};
        rig.session->feed(header, sizeof header, rig.now);
        rig.expect_closed(CloseReason::BadFrame);
    }
    Rig rig;
    rig.ready();
    const Bytes big(kMaxPlain, 0);
    Bytes request = big;
    request[0] = static_cast<u8>(MsgType::SendData);
    CHECK_EQ(rig.feed(rig.pc.seal(request)), 2 + kMaxFrame);
    CHECK_EQ(rig.host.requests.size(), 1u);
    CHECK_EQ(rig.host.requests[0].size(), kMaxPlain);
    rig.expect_closed(CloseReason::BadRequest);  // the fake host knows only LOG
}

void handshake_times_out() {
    Rig rig;
    rig.start();
    rig.session->tick(rig.now + Session::kHandshakeMs - 1);
    CHECK(rig.session->phase() == Phase::WaitHello);
    rig.session->tick(rig.now + Session::kHandshakeMs);
    rig.expect_closed(CloseReason::Timeout);

    Rig later;
    later.start();
    later.feed(later.pc.write());
    later.session->tick(later.now + Session::kHandshakeMs);
    later.expect_closed(CloseReason::Timeout);
}

void idle_session_closes() {
    Rig rig;
    rig.ready();
    rig.now += Session::kIdleMs - 1;
    rig.session->tick(rig.now);
    CHECK(rig.session->phase() == Phase::Ready);
    rig.feed(rig.pc.seal(ping(1)));
    rig.session->tick(rig.now + Session::kIdleMs - 1);
    CHECK(rig.session->phase() == Phase::Ready);
    rig.session->tick(rig.now + Session::kIdleMs);
    rig.expect_closed(CloseReason::Idle);
}

void unknown_and_refused_requests_close() {
    Rig rig;
    rig.ready();
    rig.feed(rig.pc.seal(Bytes{0x7f}));
    rig.expect_closed(CloseReason::BadRequest);

    Rig pairing;
    pairing.ready();
    Bytes reveal(1 + kNonceBytes, 0x11);
    reveal[0] = static_cast<u8>(MsgType::PairReveal);
    pairing.feed(pairing.pc.seal(reveal));
    pairing.expect_closed(CloseReason::BadRequest);
    CHECK(pairing.host.requests.empty());

    Rig bad_ping;
    bad_ping.ready();
    bad_ping.feed(bad_ping.pc.seal(Bytes{static_cast<u8>(MsgType::Ping), 1, 2}));
    bad_ping.expect_closed(CloseReason::BadRequest);

    Rig accepted;
    accepted.ready();
    accepted.feed(accepted.pc.seal(Bytes{static_cast<u8>(MsgType::Log), 1}));
    CHECK(accepted.session->phase() == Phase::Ready);
    CHECK(hex(accepted.host.requests.at(0)) == "4001");
}

void changed_replayed_and_reflected_frames_close() {
    Rig rig;
    rig.ready();
    Bytes frame = rig.pc.seal(ping(1));
    frame[5] ^= 0x10;
    rig.feed(frame);
    rig.expect_closed(CloseReason::BadAuth);

    Rig replay;
    replay.ready();
    const Bytes once = replay.pc.seal(ping(2));
    replay.feed(once);
    CHECK(replay.session->phase() == Phase::Ready);
    replay.feed(once);
    replay.expect_closed(CloseReason::BadAuth);

    // A frame sealed with the Hombre-to-PC key, as if reflected back.
    Rig reflect;
    reflect.ready();
    const Bytes plain = ping(3);
    Bytes sealed(plain.size() + kTagBytes);
    CipherState wrong;
    const Bytes to_pc = from_hex("c3afbe61fd5761493bc55a143def98f3c8e12991c8371b0916351bc841727f89");
    wrong.init(*reinterpret_cast<const u8(*)[kKeyBytes]>(to_pc.data()));
    CHECK(wrong.encrypt(nullptr, 0, plain.data(), plain.size(), sealed.data()));
    reflect.feed(framed(sealed));
    reflect.expect_closed(CloseReason::BadAuth);
}

void full_out_buffer_holds_back_input() {
    Rig rig;
    rig.ready();
    rig.host.flood = true;
    Bytes two = rig.pc.seal(Bytes{static_cast<u8>(MsgType::Log), 1});
    const usize one = two.size();
    const Bytes second = rig.pc.seal(Bytes{static_cast<u8>(MsgType::Log), 0});
    two.insert(two.end(), second.begin(), second.end());
    CHECK_EQ(rig.feed(two), one);
    CHECK(rig.session->room() < Session::kReplyRoom);
    CHECK_EQ(rig.host.requests.size(), 1u);
    // Taking nothing while it is full.
    CHECK_EQ(rig.feed(second), 0u);

    usize n = 0;
    rig.session->pending(n);
    CHECK(n > Session::kOutBytes - Session::kReplyRoom - 2 - kTagBytes);
    rig.take();
    rig.host.flood = false;
    CHECK_EQ(rig.feed(second), second.size());
    CHECK_EQ(rig.host.requests.size(), 2u);
    CHECK_EQ(rig.session->room(), Session::kOutBytes - 2 - kTagBytes > kMaxPlain
                                      ? kMaxPlain
                                      : Session::kOutBytes - 2 - kTagBytes);
}

void send_checks_its_limits() {
    Rig rig;
    const u8 byte = 1;
    CHECK(!rig.session->send(&byte, 1));  // not started
    rig.ready();
    CHECK(rig.session->send(&byte, 1));
    CHECK(!rig.session->send(&byte, 0));
    const Bytes big(kMaxPlain + 1, 0);
    CHECK(!rig.session->send(big.data(), big.size()));
    CHECK(rig.session->send(big.data(), kMaxPlain));
    CHECK(rig.pc.open_all(rig.take()).at(1).size() == kMaxPlain);
}

void no_random_closes() {
    Rig rig;
    rig.host.random_works = false;
    CHECK(!rig.session->start(key_pair(kHombreStatic), rig.now));
    rig.expect_closed(CloseReason::NoRandom);
    CHECK_EQ(rig.feed(rig.pc.write()), 0u);

    Rig pairing;
    pairing.host.known = false;
    pairing.host.pairing_open = true;
    pairing.pc.open_all(pairing.handshake());
    pairing.host.random_works = false;
    pairing.feed(pairing.pc.seal(from_hex("01a834a82f0fc21c0779585fbf303d1a5296a35b8a70771f7253f3"
                                          "fdbc1a2173cb07746573742d7063")));
    pairing.expect_closed(CloseReason::NoRandom);
    CHECK_EQ(pairing.host.count("pairing_over 0"), 1u);
}

void peer_close_and_owner_close() {
    Rig rig;
    rig.ready();
    rig.session->peer_closed();
    rig.expect_closed(CloseReason::PeerClosed);
    rig.session->close(CloseReason::TakenOver);
    CHECK_EQ(rig.session->reason(), CloseReason::PeerClosed);

    Rig owner;
    owner.ready();
    const u8 byte = 1;
    CHECK(owner.session->send(&byte, 1));
    owner.session->close(CloseReason::TakenOver);
    owner.expect_closed(CloseReason::TakenOver);

    // A restarted session begins afresh.
    Rig again;
    again.ready();
    again.session->close(CloseReason::None);
    again.pc = Pc{};
    again.host.randoms = {from_hex(kHombreEphemeral)};
    const std::vector<Bytes> welcome = again.pc.open_all(again.handshake());
    CHECK(hex(welcome.at(0)) == "80000100b8574f004d3c2b1a06486f6d627265");
}

void reasons_have_names() {
    CHECK(std::string(to_string(CloseReason::PeerClosed)) == "peer closed");
    CHECK(std::string(to_string(CloseReason::Timeout)) == "timeout");
    CHECK(std::string(to_string(CloseReason::Idle)) == "idle");
    CHECK(std::string(to_string(CloseReason::BadFrame)) == "bad frame");
    CHECK(std::string(to_string(CloseReason::BadHandshake)) == "bad handshake");
    CHECK(std::string(to_string(CloseReason::BadAuth)) == "bad auth");
    CHECK(std::string(to_string(CloseReason::BadRequest)) == "bad request");
    CHECK(std::string(to_string(CloseReason::TakenOver)) == "taken over");
    CHECK(std::string(to_string(CloseReason::NoRandom)) == "no random");
    CHECK(std::string(to_string(CloseReason::Pairing)) == "pairing");
}

void accepts_are_spaced_and_never_end_a_session() {
    CHECK(choose_accept(1000, false, 0, false) == Accept::Take);
    CHECK(choose_accept(100, false, 0, false) == Accept::Take);
    CHECK(choose_accept(1249, true, 1000, false) == Accept::Refuse);
    CHECK(choose_accept(1250, true, 1000, false) == Accept::Take);
    // However long the session has been quiet, a newcomer does not replace it.
    CHECK(choose_accept(1000000, true, 1000, true) == Accept::Refuse);
    CHECK(choose_accept(1000000, false, 0, true) == Accept::Refuse);
}

}

int main() {
    known_peer_gets_welcome_and_pong();
    known_peer_welcome_carries_the_commit();
    pairing_welcome_leaves_out_the_commit();
    unknown_peer_is_refused();
    refusal_still_pending_times_out();
    pairing_accepted_stores_the_pc();
    pairing_rejected_closes();
    pairing_without_a_free_slot_fails();
    wrong_reveal_fails_the_commitment();
    frame_during_confirm_closes();
    pairing_times_out();
    bad_pairing_messages_close();
    hello_lengths_other_than_32_close();
    finish_lengths_other_than_64_close();
    nothing_past_a_refused_finish_is_taken();
    frames_after_the_handshake_follow_in_one_feed();
    handshake_garbage_closes();
    ready_frame_lengths_are_bounded();
    handshake_times_out();
    idle_session_closes();
    unknown_and_refused_requests_close();
    changed_replayed_and_reflected_frames_close();
    full_out_buffer_holds_back_input();
    send_checks_its_limits();
    no_random_closes();
    peer_close_and_owner_close();
    reasons_have_names();
    accepts_are_spaced_and_never_end_a_session();
    return check::finish("test_devlink_session");
}
