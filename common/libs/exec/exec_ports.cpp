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

#include "exec_internal.hpp"

namespace hombre {

using namespace exec_detail;

// --- message ports -------------------------------------------------------

u32 ExecOps::peek_head(Bus& b, u32 port) {
    const u32 list = port + mp_MsgList;
    const u32 head = b.r32(list + LH_HEAD);
    if (!b.ok()) {
        return 0;
    }
    if (head == 0) {
        fault_null(b);
        return 0;
    }
    const u32 succ = b.r32(head + LN_SUCC);
    if (!b.ok() || succ == 0) {
        return 0;
    }
    return head;
}

u32 ExecOps::get_msg(Bus& b, u32 port) {
    const u32 head = peek_head(b, port);
    if (head == 0 || !b.ok()) {
        return 0;
    }
    const u32 list = port + mp_MsgList;
    const u32 succ = b.r32(head + LN_SUCC);
    b.w32(list + LH_HEAD, succ);
    b.w32(succ + LN_PRED, list + LH_HEAD);
    return b.ok() ? head : 0;
}

bool ExecOps::queue_message(Exec& e, Bus& b, u32 port, u32 message, u8 type) {
    const u32 list = port + mp_MsgList;
    u32 n = b.r32(list + LH_HEAD);
    if (!b.ok()) {
        return false;
    }
    if (n == 0) {
        fault_null(b);
        return false;
    }
    for (u32 count = 0;; ++count) {
        const u32 succ = b.r32(n + LN_SUCC);
        if (!b.ok()) {
            return false;
        }
        if (succ == 0) {
            break;
        }
        if (count + 1 >= kMaxQueued) {
            LogLine().text("exec: message port at ").hex(port).text(" is full").send();
            return false;
        }
        n = succ;
    }
    const u32 flags = b.r8(port + mp_Flags);
    const u32 sig_bit = b.r8(port + mp_SigBit);
    const u32 sig_task = b.r32(port + mp_SigTask);
    b.w8(message + LN_TYPE, type);
    add_tail(b, list, message);
    if (!b.ok()) {
        return false;
    }
    const u32 pa = flags & 3;
    if (pa == PA_SIGNAL) {
        if (sig_bit < 32 && sig_task != 0) {
            e.signal_task(sig_task, 1u << sig_bit);
        }
    } else if (pa == PA_SOFTINT) {
        // mp_SoftInt shares its place with mp_SigTask. The dispatch waits
        // for the next safe place: the code queueing may be C++ that
        // holds what a handler's calls would come into.
        const u32 softint = native::guest_address(b.machine(), sig_task);
        if (softint != 0 && e.queue_softint(b, softint)) {
            e.wake_softint_host();
        } else if (b.ok() && softint == 0 && !e.softint_logged_) {
            e.softint_logged_ = true;
            LogLine().text("exec: PA_SOFTINT port without an Interrupt").send();
        }
    }
    return b.ok();
}

void ExecOps::create_msg_port_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 port = e.create_port_body();
    e.claim_for_program(port, MP_SIZE);
    native::set_result(m, port);
}

void ExecOps::delete_msg_port_lvo(void* ctx, Machine& m) {
    of(ctx).delete_port_body(m.cpu.a[0]);
}

void ExecOps::add_port_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 port = m.cpu.a[1];
    if (native::guest_address(m, port) == 0) {
        fault_null(b);
        return;
    }
    // The caller sets the name and priority; the message list is made here.
    new_list(b, port + mp_MsgList, NT_MESSAGE);
    add_tail(b, e.base_ + PortList, port);
}

void ExecOps::rem_port_lvo(void*, Machine& m) {
    Bus b(m);
    const u32 port = m.cpu.a[1];
    if (native::guest_address(m, port) == 0) {
        fault_null(b);
        return;
    }
    remove(b, port);
}

void ExecOps::find_port_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 name = m.cpu.a[1];
    if (native::guest_address(m, name) == 0) {
        fault_null(b);
        return;
    }
    b.r8(name);
    if (!b.ok()) {
        return;
    }
    const u32 found =
        find_node(b, e.base_ + PortList, [&](u32 n) { return b.equals(n, name); });
    native::set_result(m, found);
}

void ExecOps::put_msg_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 port = m.cpu.a[0];
    const u32 message = m.cpu.a[1];
    if (native::guest_address(m, port) == 0 || native::guest_address(m, message) == 0) {
        fault_null(b);
        return;
    }
    if (e.message_hook_.take != nullptr && e.message_hook_.take(e.message_hook_.ctx, port, message)) {
        return;
    }
    queue_message(e, b, port, message, NT_MESSAGE);
}

void ExecOps::get_msg_lvo(void*, Machine& m) {
    Bus b(m);
    const u32 port = m.cpu.a[0];
    if (native::guest_address(m, port) == 0) {
        fault_null(b);
        return;
    }
    const u32 msg = get_msg(b, port);
    if (b.ok()) {
        native::set_result(m, msg);
    }
}

bool ExecOps::reply_msg(Exec& e, Bus& b, u32 message) {
    Machine& m = b.machine();
    if (native::guest_address(m, message) == 0) {
        fault_null(b);
        return false;
    }
    const u32 reply_port = b.r32(message + mn_ReplyPort);
    if (!b.ok()) {
        return false;
    }
    if (native::guest_address(m, reply_port) == 0) {
        b.w8(message + LN_TYPE, NT_FREEMSG);
        return b.ok();
    }
    for (const auto& h : e.reply_handlers_) {
        if (h.handler != nullptr && h.port != 0 &&
            native::guest_address(m, reply_port) == native::guest_address(m, h.port)) {
            h.handler(h.ctx, message);
            return true;
        }
    }
    return queue_message(e, b, reply_port, message, NT_REPLYMSG);
}

void ExecOps::reply_msg_lvo(void* ctx, Machine& m) {
    Bus b(m);
    (void)reply_msg(of(ctx), b, m.cpu.a[1]);
}

void ExecOps::wait_port_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 port = m.cpu.a[0];
    if (native::guest_address(m, port) == 0) {
        fault_null(b);
        return;
    }
    for (;;) {
        const u32 msg = peek_head(b, port);
        if (!b.ok()) {
            return;
        }
        if (msg != 0) {
            native::set_result(m, msg);
            return;
        }
        const u32 sig_bit = b.r8(port + mp_SigBit);
        if (!b.ok()) {
            return;
        }
        const u32 mask = sig_bit < 32 ? (1u << sig_bit) : 0;
        if (wait_signals(e, b, mask) == 0 || !b.ok()) {
            return;
        }
    }
}

// body of: CreateMsgPort create_msg_port_lvo create_port
u32 Exec::create_port_body() {
    if (m_ == nullptr) {
        return 0;
    }
    const u32 port = alloc_mem(MP_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    if (port == 0) {
        return 0;
    }
    Bus b(*m_);
    const u32 sig = alloc_signal(0xFFFFFFFF);
    if (sig >= 32 || !b.ok()) {
        free_mem(port, MP_SIZE);
        return 0;
    }
    b.w8(port + LN_TYPE, NT_MSGPORT);
    b.w8(port + mp_Flags, PA_SIGNAL);
    b.w8(port + mp_SigBit, sig);
    b.w32(port + mp_SigTask, task_);
    new_list(b, port + mp_MsgList, NT_MESSAGE);
    if (!b.ok()) {
        free_signal(sig);
        free_mem(port, MP_SIZE);
        return 0;
    }
    port_signals_ |= 1u << sig;
    return port;
}

// body of: DeleteMsgPort delete_msg_port_lvo delete_port
void Exec::delete_port_body(u32 port) {
    if (m_ == nullptr || native::guest_address(*m_, port) == 0) {
        return;
    }
    Bus b(*m_);
    const u32 sig = b.r8(port + mp_SigBit);
    if (!b.ok()) {
        return;
    }
    if (sig < 32) {
        port_signals_ &= ~(1u << sig);
    }
    // The bit belongs to the task the port signals, which need not be the
    // one deleting it: IPrefs closes the windows the Workbench opened. A
    // task that has ended keeps nothing to free.
    const u32 owner = b.r32(port + mp_SigTask);
    if (owner == task_) {
        free_signal(sig);
    } else if (sig < 32 && ExecOps::known_task(*this, owner)) {
        ExecOps::store_sig_alloc_of(*this, b, owner,
                                    ExecOps::sig_alloc_of(*this, b, owner) & ~(1u << sig));
    }
    free_mem(port, MP_SIZE);
}

// body of: PutMsg post_message
bool Exec::post_message_body(u32 port, u32 message) {
    if (m_ == nullptr || native::guest_address(*m_, port) == 0 ||
        native::guest_address(*m_, message) == 0) {
        return false;
    }
    Bus b(*m_);
    return ExecOps::queue_message(*this, b, port, message, NT_MESSAGE);
}

// body of: GetMsg get_message
u32 Exec::get_message_body(u32 port) {
    if (m_ == nullptr || native::guest_address(*m_, port) == 0) {
        return 0;
    }
    Bus b(*m_);
    return ExecOps::get_msg(b, port);
}

// body of: ReplyMsg reply_message
bool Exec::reply_message_body(u32 message) {
    if (m_ == nullptr) {
        return false;
    }
    Bus b(*m_);
    return ExecOps::reply_msg(*this, b, message);
}

// body of: ReplyMsg reply_timer_message
bool Exec::reply_timer_message_body(u32 message) {
    if (m_ == nullptr) {
        return false;
    }
    const ExitReason saved_exit = m_->cpu.exit;
    const u32 saved_fault = m_->cpu.fault_addr;
    const u32 saved_trap = m_->cpu.trap_number;
    m_->cpu.exit = ExitReason::None;
    Bus b(*m_);
    const u32 port = b.r32(message + mn_ReplyPort);
    bool replyable = port == 0;
    if (b.ok() && port != 0) {
        replyable = ExecOps::known_task(*this, b.r32(port + mp_SigTask));
    }
    const bool replied = b.ok() && replyable && ExecOps::reply_msg(*this, b, message);
    if (!b.ok()) {
        LogLine().text("exec: timer reply faulted at ").hex(m_->cpu.fault_addr).send();
    }
    m_->cpu.exit = saved_exit;
    m_->cpu.fault_addr = saved_fault;
    m_->cpu.trap_number = saved_trap;
    return replied;
}

// The program that had the message may have written over its node, so both
// neighbours have to point back at it before they are changed.
void Exec::unlink_message(u32 message) {
    if (m_ == nullptr || native::guest_address(*m_, message) == 0) {
        return;
    }
    const GuestMemory& mem = m_->mem;
    // The port may have been given with flags in its top byte, and the links
    // then have them too.
    const auto at = [&](u32 addr) { return native::guest_address(*m_, addr); };
    u32 succ = 0;
    u32 pred = 0;
    u32 back = 0;
    u32 forth = 0;
    if (!mem.read32(at(message + LN_SUCC), succ) || !mem.read32(at(message + LN_PRED), pred) ||
        at(succ) == 0 || at(pred) == 0 || !mem.read32(at(succ + LN_PRED), back) ||
        !mem.read32(at(pred + LN_SUCC), forth) || at(back) != at(message) ||
        at(forth) != at(message)) {
        return;
    }
    Bus b(*m_);
    remove(b, message);
}

// --- exec's port functions and their gates -------------------------------

u32 Exec::create_port() {
    if (leave_if_removed()) {
        return 0;
    }
    const FunctionSlot& s = slots_[kGateCreateMsgPort];
    if (patched(s)) {
        const CallResult c = call_patched(s, kCreateMsgPort, base_, args_of<kCreateMsgPort>());
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return create_port_body();
}

void Exec::delete_port(u32 port) {
    if (leave_if_removed()) {
        return;
    }
    const FunctionSlot& s = slots_[kGateDeleteMsgPort];
    if (patched(s) &&
        call_patched(s, kDeleteMsgPort, base_, args_of<kDeleteMsgPort>(port)).state !=
            CallState::Refused) {
        return;
    }
    delete_port_body(port);
}

bool Exec::post_message(u32 port, u32 message) {
    if (leave_if_removed()) {
        return false;
    }
    const FunctionSlot& s = slots_[kGatePutMsg];
    if (patched(s)) {
        const CallResult c = call_patched(s, kPutMsg, base_, args_of<kPutMsg>(port, message));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran;
        }
    }
    return post_message_body(port, message);
}

u32 Exec::get_message(u32 port) {
    if (leave_if_removed()) {
        return 0;
    }
    const FunctionSlot& s = slots_[kGateGetMsg];
    if (patched(s)) {
        const CallResult c = call_patched(s, kGetMsg, base_, args_of<kGetMsg>(port));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return get_message_body(port);
}

bool Exec::reply_message(u32 message) {
    if (leave_if_removed()) {
        return false;
    }
    const FunctionSlot& s = slots_[kGateReplyMsg];
    if (patched(s)) {
        const CallResult c = call_patched(s, kReplyMsg, base_, args_of<kReplyMsg>(message));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran;
        }
    }
    return reply_message_body(message);
}

bool Exec::reply_timer_message(u32 message) {
    if (leave_if_removed()) {
        return false;
    }
    const FunctionSlot& s = slots_[kGateReplyMsg];
    if (patched(s)) {
        const CallResult c = call_patched(s, kReplyMsg, base_, args_of<kReplyMsg>(message));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran;
        }
    }
    return reply_timer_message_body(message);
}

}
