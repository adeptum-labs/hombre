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

#include "graphics_internal.hpp"

namespace hombre {

using namespace graphics_detail;

// A user copper list is a UCopList the program owns, whose CopList blocks
// and their instructions graphics.library allocates. The host records every
// UCopList and block it made: the guest pointers may be poked or dangle, so
// only recorded addresses are written, walked or freed, and an instruction
// is indexed by cl_Count within the capacity it was given.

namespace {

// graphics' gated functions.
constexpr FunctionDef kUCopperListInit{graphics_lvo::UCopperListInit, "UCopperListInit",
                                       GraphicsNatives::u_copper_list_init, 2,
                                       {Reg::A0, Reg::D0}, false, 0, false};
constexpr FunctionDef kCWait{graphics_lvo::CWait, "CWait", GraphicsNatives::c_wait, 3,
                             {Reg::A0, Reg::D0, Reg::D1}, false, 0, true};
constexpr FunctionDef kCMove{graphics_lvo::CMove, "CMove", GraphicsNatives::c_move, 3,
                             {Reg::A0, Reg::D0, Reg::D1}, false, 0, true};
constexpr FunctionDef kCBump{graphics_lvo::CBump, "CBump", GraphicsNatives::c_bump, 1,
                             {Reg::A0}, false, 0, false};
constexpr FunctionDef kFreeCopList{graphics_lvo::FreeCopList, "FreeCopList",
                                   GraphicsNatives::free_cop_list, 1, {Reg::A0}, false, 0,
                                   true};
constexpr FunctionDef kFreeVPortCopLists{graphics_lvo::FreeVPortCopLists, "FreeVPortCopLists",
                                         GraphicsNatives::free_vport_cop_lists, 1, {Reg::A0},
                                         false, 0, true};

}

// UCopperListInit(ucl A0, n D0)
void GraphicsNatives::u_copper_list_init(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).u_copper_list_init(m.cpu.a[0], m.cpu.d[0]));
}

// CWait(ucl A0, v D0, h D1)
void GraphicsNatives::c_wait(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).c_wait(m.cpu.a[0], m.cpu.d[0], m.cpu.d[1]) ? 1u : 0u);
}

// CMove(ucl A0, reg D0, val D1)
void GraphicsNatives::c_move(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).c_move(m.cpu.a[0], m.cpu.d[0], m.cpu.d[1]) ? 1u : 0u);
}

// CBump(ucl A0)
void GraphicsNatives::c_bump(void* ctx, Machine& m) {
    of(ctx).c_bump(m.cpu.a[0]);
}

// FreeCopList(block A0)
void GraphicsNatives::free_cop_list(void* ctx, Machine& m) {
    of(ctx).free_cop_list_lvo(m.cpu.a[0]);
}

u32 Graphics::u_copper_list_init(u32 ucl, u32 n) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::UCopperListInit)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kUCopperListInit, base_, args_of<kUCopperListInit>(ucl, n));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return u_copper_list_init_body(ucl, n);
}

bool Graphics::c_wait(u32 ucl, u32 v, u32 h) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::CWait)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kCWait, base_, args_of<kCWait>(ucl, v, h));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return c_wait_body(ucl, v, h);
}

bool Graphics::c_move(u32 ucl, u32 reg, u32 value) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::CMove)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kCMove, base_, args_of<kCMove>(ucl, reg, value));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return c_move_body(ucl, reg, value);
}

void Graphics::c_bump(u32 ucl) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::CBump)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kCBump, base_, args_of<kCBump>(ucl)).state !=
            CallState::Refused) {
        return;
    }
    c_bump_body(ucl);
}

void Graphics::free_cop_list_lvo(u32 block) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::FreeCopList)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kFreeCopList, base_, args_of<kFreeCopList>(block)).state !=
            CallState::Refused) {
        return;
    }
    free_cop_list_body(block);
}

void Graphics::free_vport_cop_lists(u32 vp) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::FreeVPortCopLists)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kFreeVPortCopLists, base_, args_of<kFreeVPortCopLists>(vp)).state !=
            CallState::Refused) {
        return;
    }
    free_vport_cop_lists_body(vp);
}

void Graphics::walk_user_copper(u32 vp, UserCopperVisitor visit, void* ctx) {
    if (machine_ == nullptr || vp == 0 || visit == nullptr) {
        return;
    }
    Bus b(*machine_);
    u32 block = b.r32(vp + ndk::vp_UCopIns);
    ListLoop blocks;
    while (block != 0 && b.ok() && !blocks.met(block)) {
        const UserCopBlock* record = user_cop_block(block);
        if (record == nullptr) {
            return;
        }
        const u32 code = record->code;
        const u32 capacity = record->capacity;
        const u32 count = std::min<u32>(b.r16(block + ndk::cl_Count), capacity);
        for (u32 i = 0; i < count; ++i) {
            const u32 at = code + i * ndk::CopIns_SIZEOF;
            const u32 opcode = b.r16(at + ndk::ci_OpCode);
            const u32 first = b.r16(at + ndk::ci_DestAddr);
            const u32 second = b.r16(at + ndk::ci_DestData);
            if (!b.ok() || (opcode != ndk::COPPER_MOVE && opcode != ndk::COPPER_WAIT)) {
                return;
            }
            visit(ctx, opcode, first, second);
        }
        block = b.r32(block + ndk::cl_Next);
    }
}

Graphics::UserCopList* Graphics::user_cop_list(u32 address) {
    for (UserCopList& list : user_cop_lists_) {
        if (list.address == address) {
            return &list;
        }
    }
    return nullptr;
}

Graphics::UserCopBlock* Graphics::user_cop_block(u32 address) {
    for (UserCopBlock& block : user_cop_blocks_) {
        if (block.address == address) {
            return &block;
        }
    }
    return nullptr;
}

void Graphics::drop_user_cop_list_if_empty(u32 ucl) {
    for (const UserCopBlock& block : user_cop_blocks_) {
        if (block.owner == ucl) {
            return;
        }
    }
    user_cop_lists_.remove_if([ucl](const UserCopList& list) { return list.address == ucl; });
}

// Frees the recorded blocks from start on, following the recorded links
// rather than the guest's.
void Graphics::free_user_cop_chain(u32 start) {
    if (exec_ == nullptr) {
        return;
    }
    u32 address = start;
    while (address != 0) {
        u32 next = 0;
        u32 owner = 0;
        u32 bytes = 0;
        {
            const UserCopBlock* record = user_cop_block(address);
            if (record == nullptr) {
                return;
            }
            next = record->next;
            owner = record->owner;
            bytes = ndk::CopList_SIZEOF + record->capacity * ndk::CopIns_SIZEOF;
        }
        user_cop_blocks_.remove_if(
            [address](const UserCopBlock& block) { return block.address == address; });
        drop_user_cop_list_if_empty(owner);
        exec_->free_mem(address, bytes);
        address = next;
    }
}

// Frees every block of ucl, including any a reentrant call added while the
// old ones were being freed.
void Graphics::free_user_cop_blocks_of(u32 ucl) {
    if (exec_ == nullptr) {
        return;
    }
    for (;;) {
        u32 address = 0;
        u32 bytes = 0;
        for (const UserCopBlock& record : user_cop_blocks_) {
            if (record.owner == ucl) {
                address = record.address;
                bytes = ndk::CopList_SIZEOF + record.capacity * ndk::CopIns_SIZEOF;
                break;
            }
        }
        if (address == 0) {
            break;
        }
        user_cop_blocks_.remove_if(
            [address](const UserCopBlock& block) { return block.address == address; });
        drop_user_cop_list_if_empty(ucl);
        exec_->free_mem(address, bytes);
    }
    user_cop_lists_.remove_if([ucl](const UserCopList& list) { return list.address == ucl; });
}

bool Graphics::add_user_cop_ins(u32 ucl, u32 opcode, u32 first, u32 second) {
    if (machine_ == nullptr || ucl == 0 || user_cop_list(ucl) == nullptr) {
        return false;
    }
    Bus b(*machine_);
    const u32 guest = b.r32(ucl + ndk::ucl_CopList);
    const UserCopBlock* record = guest != 0 ? user_cop_block(guest) : nullptr;
    if (!b.ok() || record == nullptr || record->owner != ucl) {
        return false;
    }
    const u32 count = b.r16(guest + ndk::cl_Count);
    if (count >= record->capacity) {
        return false;
    }
    const u32 at = record->code + count * ndk::CopIns_SIZEOF;
    b.w16(at + ndk::ci_OpCode, static_cast<u16>(opcode));
    b.w16(at + ndk::ci_DestAddr, static_cast<u16>(first));
    b.w16(at + ndk::ci_DestData, static_cast<u16>(second));
    b.w16(guest + ndk::cl_Count, static_cast<u16>(count + 1));
    b.w32(guest + ndk::cl_CopPtr, at + ndk::CopIns_SIZEOF);
    return b.ok();
}

// body of: UCopperListInit u_copper_list_init
u32 Graphics::u_copper_list_init_body(u32 ucl, u32 n) {
    if (machine_ == nullptr || exec_ == nullptr || ucl == 0) {
        return 0;
    }
    n &= 0xFFFF;
    if (n == 0 || n > 32767) {
        return 0;
    }
    const u32 bytes = ndk::CopList_SIZEOF + n * ndk::CopIns_SIZEOF;
    const u32 block = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return 0;
    }
    const u32 code = block + ndk::CopList_SIZEOF;
    {
        Bus b(*machine_);
        b.w32(block + ndk::cl_Next, 0);
        b.w32(block + ndk::cl__CopList, 0);
        b.w32(block + ndk::cl_ViewPort, 0);
        b.w32(block + ndk::cl_CopIns, code);
        b.w32(block + ndk::cl_CopPtr, code);
        b.w32(block + ndk::cl_CopLStart, 0);
        b.w32(block + ndk::cl_CopSStart, 0);
        b.w16(block + ndk::cl_Count, 0);
        b.w16(block + ndk::cl_MaxCount, static_cast<u16>(n));
        b.w16(block + ndk::cl_DyOffset, 0);
        b.w16(block + ndk::cl_SLRepeat, 0);
        b.w16(block + ndk::cl_CopListFlags, 0);
        b.w32(ucl + ndk::ucl_Next, 0);
        b.w32(ucl + ndk::ucl_FirstCopList, block);
        b.w32(ucl + ndk::ucl_CopList, block);
        if (!b.ok()) {
            exec_->free_mem(block, bytes);
            return 0;
        }
    }
    // Re-init frees the old chain; the new block is not recorded until
    // freeing has run any patched code it does.
    free_user_cop_blocks_of(ucl);
    {
        Bus b(*machine_);
        b.w32(ucl + ndk::ucl_Next, 0);
        b.w32(ucl + ndk::ucl_FirstCopList, block);
        b.w32(ucl + ndk::ucl_CopList, block);
    }
    user_cop_blocks_.remove_if(
        [block](const UserCopBlock& record) { return record.address == block; });
    if (!user_cop_blocks_.push_back(UserCopBlock{block, ucl, code, n, 0})) {
        Bus b(*machine_);
        b.w32(ucl + ndk::ucl_FirstCopList, 0);
        b.w32(ucl + ndk::ucl_CopList, 0);
        exec_->free_mem(block, bytes);
        return 0;
    }
    if (!user_cop_lists_.push_back(UserCopList{ucl})) {
        user_cop_blocks_.remove_if(
            [block](const UserCopBlock& record) { return record.address == block; });
        Bus b(*machine_);
        b.w32(ucl + ndk::ucl_FirstCopList, 0);
        b.w32(ucl + ndk::ucl_CopList, 0);
        exec_->free_mem(block, bytes);
        return 0;
    }
    exec_->claim_for_program(block, bytes);
    return ucl;
}

// body of: CWait c_wait
bool Graphics::c_wait_body(u32 ucl, u32 v, u32 h) {
    return add_user_cop_ins(ucl, ndk::COPPER_WAIT, v & 0xFFFF, h & 0xFFFF);
}

// body of: CMove c_move
bool Graphics::c_move_body(u32 ucl, u32 reg, u32 value) {
    return add_user_cop_ins(ucl, ndk::COPPER_MOVE, reg & 0xFFFF, value & 0xFFFF);
}

// body of: CBump c_bump
void Graphics::c_bump_body(u32 ucl) {
    if (machine_ == nullptr || exec_ == nullptr || ucl == 0 || user_cop_list(ucl) == nullptr) {
        return;
    }
    u32 current = 0;
    u32 capacity = 0;
    {
        Bus b(*machine_);
        current = b.r32(ucl + ndk::ucl_CopList);
        const UserCopBlock* record = current != 0 ? user_cop_block(current) : nullptr;
        if (!b.ok() || record == nullptr || record->owner != ucl) {
            return;
        }
        capacity = record->capacity;
    }
    const u32 bytes = ndk::CopList_SIZEOF + capacity * ndk::CopIns_SIZEOF;
    const u32 block = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const auto fail = [this, ucl, current]() {
        if (user_cop_list(ucl) == nullptr) {
            return;
        }
        const UserCopBlock* record = user_cop_block(current);
        Bus b(*machine_);
        if (record != nullptr && record->owner == ucl &&
            b.r32(ucl + ndk::ucl_CopList) == current) {
            b.w32(ucl + ndk::ucl_CopList, 0);
        }
    };
    if (block == 0) {
        fail();
        return;
    }
    const u32 code = block + ndk::CopList_SIZEOF;
    bool linked = false;
    {
        // Allocating may have run patched code that freed or replaced the list.
        Bus b(*machine_);
        const UserCopBlock* record = current != 0 ? user_cop_block(current) : nullptr;
        linked = user_cop_list(ucl) != nullptr && record != nullptr && record->owner == ucl &&
                 b.r32(ucl + ndk::ucl_CopList) == current;
        if (linked) {
            b.w32(block + ndk::cl_Next, 0);
            b.w32(block + ndk::cl__CopList, 0);
            b.w32(block + ndk::cl_ViewPort, 0);
            b.w32(block + ndk::cl_CopIns, code);
            b.w32(block + ndk::cl_CopPtr, code);
            b.w32(block + ndk::cl_CopLStart, 0);
            b.w32(block + ndk::cl_CopSStart, 0);
            b.w16(block + ndk::cl_Count, 0);
            b.w16(block + ndk::cl_MaxCount, static_cast<u16>(capacity));
            b.w16(block + ndk::cl_DyOffset, 0);
            b.w16(block + ndk::cl_SLRepeat, 0);
            b.w16(block + ndk::cl_CopListFlags, 0);
            linked = b.ok();
        }
    }
    if (!linked) {
        exec_->free_mem(block, bytes);
        return;
    }
    user_cop_blocks_.remove_if(
        [block](const UserCopBlock& record) { return record.address == block; });
    if (!user_cop_blocks_.push_back(UserCopBlock{block, ucl, code, capacity, 0})) {
        fail();
        exec_->free_mem(block, bytes);
        return;
    }
    for (UserCopBlock& record : user_cop_blocks_) {
        if (record.address == current) {
            record.next = block;
            break;
        }
    }
    {
        Bus b(*machine_);
        b.w32(current + ndk::cl_Next, block);
        b.w32(ucl + ndk::ucl_CopList, block);
    }
    exec_->claim_for_program(block, bytes);
}

// body of: FreeCopList free_cop_list_lvo
void Graphics::free_cop_list_body(u32 block) {
    if (block == 0 || machine_ == nullptr || exec_ == nullptr) {
        return;
    }
    if (user_cop_block(block) != nullptr) {
        free_user_cop_chain(block);
        return;
    }
    free_cop_list(block);
}

// body of: FreeVPortCopLists free_vport_cop_lists
void Graphics::free_vport_cop_lists_body(u32 vp) {
    if (vp == 0 || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    // TODO: free the sprite lists, once there are functions that make them.
    const u32 list = b.r32(vp + ndk::vp_DspIns);
    const u32 user = b.r32(vp + ndk::vp_UCopIns);
    b.w32(vp + ndk::vp_DspIns, 0);
    b.w32(vp + ndk::vp_SprIns, 0);
    b.w32(vp + ndk::vp_ClrIns, 0);
    b.w32(vp + ndk::vp_UCopIns, 0);
    if (list != 0) {
        free_cop_list_lvo(list);
    }
    if (user != 0) {
        free_cop_list_lvo(user);
    }
}

}
