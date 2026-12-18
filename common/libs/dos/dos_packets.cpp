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

#include "dos_internal.hpp"

#include "../con_handler.hpp"

namespace hombre {

using namespace dos_detail;

void DosOps::log_unknown_pkt(Dos& d, u32 action) {
    for (u32 i = 0; i < d.unknown_pkt_count_; ++i) {
        if (d.unknown_pkt_actions_[i] == action) {
            return;
        }
    }
    if (d.unknown_pkt_count_ < Dos::kMaxLoggedActions) {
        d.unknown_pkt_actions_[d.unknown_pkt_count_++] = action;
    }
    LogLine().text("dos: DoPkt action ").dec(action).text(" not handled").send();
}

void DosOps::pkt_locate_object(Dos& d, Bus& b, u32 lock_bptr, u32 name_bstr, u32 mode,
                               VolumeId zero_vol) {
    char name[kMaxName];
    if (!read_bstr_arg(d, b, name_bstr, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME, 0,
                       false)) {
        return;
    }
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_from_lock(d, b, lock_bptr, name, vol, resolved, error, zero_vol)) {
        if (b.ok()) {
            fail(d, b, error, 0);
        }
        return;
    }
    DirEntry entry{};
    const u32 err = fs_find(d, vol, resolved, entry);
    if (err != 0) {
        fail(d, b, err, 0);
        return;
    }
    u32 out_bptr = 0;
    if (alloc_user_lock(d, b, resolved, entry, mode, out_bptr)) {
        set_io_err(d, b, 0);
        native::set_result(b.machine(), out_bptr);
    }
}

// SendPkt(packet D1, port D2, reply port D3): the packet's action is
// done at once, as DoPkt does it, its results go in dp_Res1 and
// dp_Res2, and its message comes back to the reply port for WaitPkt.
void DosOps::send_pkt(void* ctx, Machine& m) {
    run_packet(of(ctx), m, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3]);
}

// ReplyPkt(packet D1, result 1 D2, result 2 D3): the packet goes back to
// the port it came from with the results set, and the process's own
// port takes its place in dp_Port, so that replying it again sends it
// here.
void DosOps::reply_pkt(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 packet = m.cpu.d[1];
    const u32 message = b.r32(packet + dp_Link);
    const u32 to = b.r32(packet + dp_Port);
    const u32 mine = d.cur().process + pr_MsgPort;
    if (!b.ok() || message == 0) {
        return;
    }
    b.w32(packet + dp_Res1, m.cpu.d[2]);
    b.w32(packet + dp_Res2, m.cpu.d[3]);
    b.w32(packet + dp_Port, mine);
    b.w32(message + mn_ReplyPort, mine);
    if (b.ok() && to != 0) {
        d.exec_->post_message(to, message);
    }
}

// AbortPkt(port D1, packet D2): a packet is done as it is sent, so none
// is ever in flight to abort. As on the real system the caller still
// waits for the reply, which comes as it was.
void DosOps::abort_pkt(void*, Machine&) {}

// Does a packet at once and sends its message back to the reply port.
void DosOps::run_packet(Dos& d, Machine& m, u32 packet, u32 port, u32 reply) {
    Bus b(m);
    const u32 message = b.r32(packet + dp_Link);
    u32 saved[8];
    for (u32 i = 0; i < 8; ++i) {
        saved[i] = m.cpu.d[i];
    }
    m.cpu.d[0] = 0;
    m.cpu.d[1] = port;
    m.cpu.d[2] = b.r32(packet + dp_Type);
    for (u32 i = 0; i < 4; ++i) {
        m.cpu.d[3 + i] = b.r32(packet + dp_Arg1 + i * 4);
    }
    if (!b.ok()) {
        return;
    }
    do_pkt(&d, m);
    const u32 res1 = m.cpu.d[0];
    const u32 res2 = b.r32(d.cur().process + pr_Result2);
    for (u32 i = 0; i < 8; ++i) {
        m.cpu.d[i] = saved[i];
    }
    b.w32(packet + dp_Res1, res1);
    b.w32(packet + dp_Res2, res2);
    b.w32(packet + dp_Port, reply);
    b.w32(message + mn_ReplyPort, reply);
    if (b.ok() && message != 0) {
        d.exec_->reply_message(message);
    }
}

// A packet put straight to a file system port with PutMsg is done as
// SendPkt does it. Its reply goes to the packet's dp_Port, as a handler
// sends it, and to the message's reply port when dp_Port is empty.
bool DosOps::take_message(void* ctx, u32 port, u32 message) {
    Dos& d = of(ctx);
    VolumeId vol = 0;
    if (d.m_ == nullptr ||
        (!volume_of_port(d, port, vol) && (d.con_ == nullptr || !d.con_->owns(port)))) {
        return false;
    }
    Bus b(*d.m_);
    const u32 packet = b.r32(message + LN_NAME);
    if (packet == 0 || !b.ok()) {
        return false;
    }
    u32 reply = b.r32(packet + dp_Port);
    if (reply == 0) {
        reply = b.r32(message + mn_ReplyPort);
    }
    if (!b.ok()) {
        return false;
    }
    run_packet(d, *d.m_, packet, port, reply);
    return true;
}

// WaitPkt: the packet of the next message at the process's port.
void DosOps::wait_pkt(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 port = d.cur().process + pr_MsgPort;
    u32 message = d.exec_->get_message(port);
    if (message == 0) {
        const u32 bit = b.r8(port + mp_SigBit);
        d.exec_->wait_for(1u << bit, 0);
        message = d.exec_->get_message(port);
    }
    const u32 packet = message != 0 ? b.r32(message + LN_NAME) : 0;
    if (b.ok()) {
        b.w32(d.cur().process + pr_Result2, packet != 0 ? b.r32(packet + dp_Res2) : 0);
        native::set_result(m, packet);
    }
}

// The slot a Read or Write packet names, dp_Arg1, with its length in
// dp_Arg3: a file open on the packet's volume that the length does not
// make negative. Anything else fails, with Res1 -1.
bool DosOps::packet_file_slot(Dos& d, Bus& b, u32 slot, u32 length, VolumeId vol, u32& found) {
    if (slot >= d.files_.size() || d.files_[slot].stream != Dos::Stream::File ||
        d.files_[slot].entry.volume != vol) {
        fail(d, b, ERROR_INVALID_LOCK, 0xFFFFFFFF);
        return false;
    }
    if ((length & 0x80000000) != 0) {
        fail(d, b, ERROR_BAD_NUMBER, 0xFFFFFFFF);
        return false;
    }
    found = slot;
    return true;
}

void DosOps::do_pkt(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 port = m.cpu.d[1];
    const u32 action = m.cpu.d[2];
    const u32 arg1 = m.cpu.d[3];
    const u32 arg2 = m.cpu.d[4];
    const u32 arg3 = m.cpu.d[5];
    const u32 arg4 = m.cpu.d[6];
    const u32 guest_port = port == 0 ? 0 : native::guest_address(m, port);
    VolumeId port_vol = Dos::kVolDf0;
    if (d.con_ != nullptr && d.con_->owns(guest_port)) {
        u32 res2 = 0;
        const u32 res1 = d.con_->packet(guest_port, action, arg1, arg2, arg3, res2);
        set_io_err(d, b, res2);
        native::set_result(m, res1);
        return;
    }
    if (!volume_of_port(d, guest_port, port_vol)) {
        fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
        return;
    }
    switch (action) {
    case ACTION_RENAME_DISK: {
        char name[kMaxName];
        if (!read_bstr_arg(d, b, arg1, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                           DOSFALSE, false)) {
            return;
        }
        LockSet locks(*d.exec_);
        if (!take_dos_list(d, true, locks)) {
            return;
        }
        const u32 err = relabel_drive(d, b, port_vol, name);
        if (err != 0) {
            fail(d, b, err, DOSFALSE);
            return;
        }
        set_io_err(d, b, 0);
        native::set_result(m, DOSTRUE);
        return;
    }
    case ACTION_FORMAT: {
        char name[kMaxName];
        if (!read_bstr_arg(d, b, arg1, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                           DOSFALSE, false)) {
            return;
        }
        const u32 err = format_drive(d, port_vol, name, arg2);
        if (err != 0) {
            fail(d, b, err, DOSFALSE);
            return;
        }
        set_io_err(d, b, 0);
        native::set_result(m, DOSTRUE);
        return;
    }
    case ACTION_INHIBIT:
        if (!is_drive(port_vol) || !inhibit_drive(d, port_vol, arg1 != 0)) {
            fail(d, b, ERROR_OBJECT_IN_USE, DOSFALSE);
            return;
        }
        set_io_err(d, b, 0);
        native::set_result(m, DOSTRUE);
        return;
    case ACTION_DISK_INFO:
        if (fill_info_data(d, b, 0, arg1 << 2, port_vol)) {
            set_io_err(d, b, 0);
        }
        return;
    case ACTION_INFO:
        if (fill_info_data(d, b, arg1, arg2 << 2, port_vol)) {
            set_io_err(d, b, 0);
        }
        return;
    case ACTION_IS_FILESYSTEM:
        set_io_err(d, b, 0);
        native::set_result(m, DOSTRUE);
        return;
    case ACTION_CURRENT_VOLUME: {
        VolumeId vol = port_vol;
        if (port_vol == d.boot_vol_) {
            const u32 current = b.r32(d.cur().process + pr_CurrentDir);
            if (!b.ok()) {
                return;
            }
            if (current != 0) {
                const Dos::LockSlot* slot = find_lock_slot(d, current);
                if (slot != nullptr) {
                    vol = slot->entry.volume;
                }
            }
        }
        set_io_err(d, b, 0);
        native::set_result(m, volume_node(d, vol) >> 2);
        return;
    }
    case ACTION_SAME_LOCK:
        if (same_lock_impl(d, b, arg1, arg2, port_vol)) {
            set_io_err(d, b, 0);
        }
        return;
    case ACTION_LOCATE_OBJECT:
        pkt_locate_object(d, b, arg1, arg2, arg3, port_vol);
        return;
    case ACTION_FREE_LOCK:
        if (free_user_lock(d, arg1)) {
            set_io_err(d, b, 0);
            native::set_result(m, DOSTRUE);
        } else {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
        }
        return;
    case ACTION_DELETE_OBJECT: {
        char name[kMaxName];
        if (read_bstr_arg(d, b, arg2, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                          DOSFALSE, false) &&
            delete_file_impl(d, b, arg1, name, port_vol)) {
            set_io_err(d, b, 0);
        }
        return;
    }
    case ACTION_RENAME_OBJECT: {
        char old_name[kMaxName];
        char new_name[kMaxName];
        if (read_bstr_arg(d, b, arg2, old_name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                          DOSFALSE, false) &&
            read_bstr_arg(d, b, arg4, new_name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                          DOSFALSE, false) &&
            rename_impl(d, b, arg1, old_name, arg3, new_name, port_vol)) {
            set_io_err(d, b, 0);
        }
        return;
    }
    case ACTION_CREATE_DIR: {
        char name[kMaxName];
        if (read_bstr_arg(d, b, arg2, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME, 0,
                          false) &&
            create_dir_impl(d, b, arg1, name, port_vol)) {
            set_io_err(d, b, 0);
        }
        return;
    }
    case ACTION_SET_PROTECT: {
        char name[kMaxName];
        if (read_bstr_arg(d, b, arg3, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                          DOSFALSE, false) &&
            set_protection_impl(d, b, arg2, name, arg4, port_vol)) {
            set_io_err(d, b, 0);
        }
        return;
    }
    case ACTION_SET_COMMENT: {
        char name[kMaxName];
        char comment[RamFs::kMaxComment + 1];
        if (read_bstr_arg(d, b, arg3, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                          DOSFALSE, false) &&
            read_bstr_arg(d, b, arg4, comment, RamFs::kMaxComment, ERROR_COMMENT_TOO_BIG,
                          DOSFALSE, true) &&
            set_comment_impl(d, b, arg2, name, comment, port_vol)) {
            set_io_err(d, b, 0);
        }
        return;
    }
    case ACTION_SET_DATE: {
        char name[kMaxName];
        if (read_bstr_arg(d, b, arg3, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                          DOSFALSE, false) &&
            set_file_date_impl(d, b, arg2, name, arg4, port_vol)) {
            set_io_err(d, b, 0);
        }
        return;
    }
    case ACTION_COPY_DIR:
        if (dup_lock_impl(d, b, arg1)) {
            set_io_err(d, b, 0);
        }
        return;
    case ACTION_PARENT:
        if (parent_dir_impl(d, b, arg1)) {
            set_io_err(d, b, 0);
        }
        return;
    case ACTION_EXAMINE_OBJECT:
        if (examine_impl(d, b, arg1, arg2 << 2, port_vol)) {
            fib_to_bstrs(b, arg2 << 2);
            set_io_err(d, b, 0);
        }
        return;
    case ACTION_EXAMINE_NEXT:
        if (ex_next_impl(d, b, arg1, arg2 << 2, port_vol)) {
            fib_to_bstrs(b, arg2 << 2);
            set_io_err(d, b, 0);
        }
        return;
    case ACTION_READ: {
        u32 slot = 0;
        if (!packet_file_slot(d, b, arg1, arg3, port_vol, slot)) {
            return;
        }
        const u32 avail = available_bytes(d, d.files_[slot]);
        const u32 n = arg3 < avail ? arg3 : avail;
        if (n == 0) {
            set_io_err(d, b, 0);
            native::set_result(m, 0);
            return;
        }
        u8* to = b.bytes_at(arg2, n);
        if (to == nullptr) {
            return;
        }
        u32 got = 0;
        const bool ok = read_from_slot(d, b, slot, to, n, got);
        wrote_guest(m, arg2, ok ? got : n);
        if (ok) {
            set_io_err(d, b, 0);
        }
        native::set_result(m, ok ? got : 0xFFFFFFFF);
        return;
    }
    case ACTION_WRITE: {
        u32 slot = 0;
        if (!packet_file_slot(d, b, arg1, arg3, port_vol, slot)) {
            return;
        }
        const u8* from = arg3 != 0 ? b.bytes_at(arg2, arg3) : nullptr;
        if (arg3 != 0 && from == nullptr) {
            return;
        }
        const bool ok = write_slot(d, b, slot, from, arg3);
        if (ok) {
            set_io_err(d, b, 0);
        }
        native::set_result(m, ok ? arg3 : 0xFFFFFFFF);
        return;
    }
    default:
        log_unknown_pkt(d, action);
        fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
        return;
    }
}

}
