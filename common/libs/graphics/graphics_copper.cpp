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

// A user copper list is the program's UCopList and the CopList blocks
// graphics.library allocates for it. CMove and CWait write the current
// instruction and CBump goes on to the next, which makes one longer than
// its first block a chain of blocks. The last instruction of a full block
// names the block the list goes on in.

namespace {

// The instructions of each block UCopperListInit did not size.
constexpr u32 kNextBlockRoom = 16;
constexpr u32 kMostInstructions = 32767;
// The parts of an opcode besides its flags.
constexpr u32 kOpcodeMask = 3;

// A block's instructions follow it in one allocation.
constexpr u32 instruction_at(u32 block, u32 i) {
    return block + ndk::CopList_SIZEOF + i * ndk::CopIns_SIZEOF;
}

constexpr u32 block_bytes(u32 capacity) { return instruction_at(0, capacity); }

// graphics' gated functions.
constexpr FunctionDef kUCopperListInit{graphics_lvo::UCopperListInit, "UCopperListInit",
                                       GraphicsNatives::u_copper_list_init, 2,
                                       {Reg::A0, Reg::D0}, false, 0, false};
constexpr FunctionDef kCWait{graphics_lvo::CWait, "CWait", GraphicsNatives::c_wait, 3,
                             {Reg::A1, Reg::D0, Reg::D1}, false, 0, true};
constexpr FunctionDef kCMove{graphics_lvo::CMove, "CMove", GraphicsNatives::c_move, 3,
                             {Reg::A1, Reg::D0, Reg::D1}, false, 0, true};
constexpr FunctionDef kCBump{graphics_lvo::CBump, "CBump", GraphicsNatives::c_bump, 1,
                             {Reg::A1}, false, 0, false};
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

// CWait(ucl A1, v D0, h D1)
void GraphicsNatives::c_wait(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).c_wait(m.cpu.a[1], m.cpu.d[0], m.cpu.d[1]) ? 1u : 0u);
}

// CMove(ucl A1, reg D0, val D1)
void GraphicsNatives::c_move(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).c_move(m.cpu.a[1], m.cpu.d[0], m.cpu.d[1]) ? 1u : 0u);
}

// CBump(ucl A1)
void GraphicsNatives::c_bump(void* ctx, Machine& m) {
    of(ctx).c_bump(m.cpu.a[1]);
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

const Graphics::UserCopBlock* Graphics::user_cop_block(u32 address) const {
    for (const UserCopBlock& block : user_cop_blocks_) {
        if (block.address == address) {
            return &block;
        }
    }
    return nullptr;
}

// The first block of the ViewPort's user copper list, 0 for none. A pointer
// to no memory is none too: it must not end another program that rethinks
// the display.
u32 Graphics::first_user_cop_block(u32 vp) {
    const u32 ucl = Bus(*machine_).r32(vp + ndk::vp_UCopIns);
    u32 block = 0;
    const bool readable =
        ucl != 0 && machine_->mem.read32(
                        native::guest_address(*machine_, ucl + ndk::ucl_FirstCopList), block);
    return readable && user_cop_block(block) != nullptr ? block : 0;
}

bool Graphics::read_user_copper(u32 vp, NothrowArray<UserCopIns>& out) {
    Bus b(*machine_);
    u32 block = first_user_cop_block(vp);
    ListLoop loop;
    for (const UserCopBlock* record = user_cop_block(block);
         record != nullptr && !loop.met(block); record = user_cop_block(block)) {
        const u32 count = std::min<u32>(b.r16(block + ndk::cl_Count), record->capacity);
        u32 next = 0;
        for (u32 i = 0; i < count && next == 0; ++i) {
            const u32 at = instruction_at(block, i);
            const u32 opcode = b.r16(at + ndk::ci_OpCode);
            const u32 kind = opcode & kOpcodeMask;
            if (kind == ndk::CPRNXTBUF) {
                next = b.r32(at + ndk::ci_NxtList);
            } else if ((opcode & ndk::CPR_NT_LOF) == 0 &&
                       !out.push_back(UserCopIns{kind == ndk::COPPER_WAIT,
                                                 static_cast<u16>(b.r16(at + ndk::ci_DestAddr)),
                                                 static_cast<u16>(b.r16(at + ndk::ci_DestData))})) {
                return false;
            }
        }
        block = next;
    }
    return true;
}

// An empty recorded block with room for capacity instructions, 0 when there
// is no memory.
u32 Graphics::new_user_cop_block(u32 capacity) {
    const u32 block =
        exec_->alloc_mem(block_bytes(capacity), ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return 0;
    }
    // A record at the address is of a block the program freed itself.
    user_cop_blocks_.remove_if(
        [block](const UserCopBlock& record) { return record.address == block; });
    if (!user_cop_blocks_.push_back(UserCopBlock{block, capacity})) {
        exec_->free_mem(block, block_bytes(capacity));
        return 0;
    }
    exec_->claim_for_program(block, block_bytes(capacity));
    Bus b(*machine_);
    b.w32(block + ndk::cl_CopIns, instruction_at(block, 0));
    b.w32(block + ndk::cl_CopPtr, instruction_at(block, 0));
    b.w16(block + ndk::cl_MaxCount, capacity);
    return block;
}

// Frees the recorded blocks of the chain from block on. Each leaves the
// records first: freeing may run patched guest code, and a chain that loops
// ends there.
void Graphics::free_user_cop_blocks(u32 block) {
    while (const UserCopBlock* record = user_cop_block(block)) {
        const u32 bytes = block_bytes(record->capacity);
        const u32 next = Bus(*machine_).r32(block + ndk::cl_Next);
        user_cop_blocks_.remove_if(
            [block](const UserCopBlock& other) { return other.address == block; });
        exec_->free_mem(block, bytes);
        block = next;
    }
}

// A cleared UCopList gets its first block here: programs leave out
// UCopperListInit, which AmigaOS 3.1 allows.
bool Graphics::write_user_cop_ins(u32 ucl, u32 opcode, u32 first, u32 second) {
    if (machine_ == nullptr || ucl == 0) {
        return false;
    }
    Bus b(*machine_);
    if (b.r32(ucl + ndk::ucl_FirstCopList) == 0 && b.r32(ucl + ndk::ucl_CopList) == 0) {
        const u32 first = new_user_cop_block(kNextBlockRoom);
        if (first == 0) {
            return false;
        }
        b.w32(ucl + ndk::ucl_FirstCopList, first);
        b.w32(ucl + ndk::ucl_CopList, first);
    }
    const u32 block = b.r32(ucl + ndk::ucl_CopList);
    const UserCopBlock* record = user_cop_block(block);
    const u32 count = record != nullptr ? b.r16(block + ndk::cl_Count) : 0;
    if (record == nullptr || count >= record->capacity) {
        return false;
    }
    const u32 at = instruction_at(block, count);
    b.w16(at + ndk::ci_OpCode, opcode);
    b.w16(at + ndk::ci_DestAddr, first & 0xFFFF);
    b.w16(at + ndk::ci_DestData, second & 0xFFFF);
    return b.ok();
}

// A list that has blocks already begins again in its first one, or in a
// larger one when n asks for more room.
// body of: UCopperListInit u_copper_list_init
u32 Graphics::u_copper_list_init_body(u32 ucl, u32 n) {
    n &= 0xFFFF;
    if (exec_ == nullptr || ucl == 0 || n > kMostInstructions) {
        return 0;
    }
    Bus b(*machine_);
    const u32 old = b.r32(ucl + ndk::ucl_FirstCopList);
    const UserCopBlock* record = user_cop_block(old);
    u32 first = old;
    u32 unused = 0;
    if (record != nullptr && record->capacity >= n) {
        unused = b.r32(old + ndk::cl_Next);
        b.w32(old + ndk::cl_Next, 0);
        b.w32(old + ndk::cl_CopPtr, instruction_at(old, 0));
        b.w16(old + ndk::cl_Count, 0);
    } else {
        first = n != 0 ? new_user_cop_block(n) : 0;
        if (first == 0) {
            return 0;
        }
        unused = old;
    }
    b.w32(ucl + ndk::ucl_FirstCopList, first);
    b.w32(ucl + ndk::ucl_CopList, first);
    free_user_cop_blocks(unused);
    return b.ok() ? first : 0;
}

// body of: CWait c_wait
bool Graphics::c_wait_body(u32 ucl, u32 v, u32 h) {
    return write_user_cop_ins(ucl, ndk::COPPER_WAIT, v, h);
}

// body of: CMove c_move
bool Graphics::c_move_body(u32 ucl, u32 reg, u32 value) {
    return write_user_cop_ins(ucl, ndk::COPPER_MOVE, reg, value);
}

// body of: CBump c_bump
void Graphics::c_bump_body(u32 ucl) {
    if (exec_ == nullptr || ucl == 0) {
        return;
    }
    Bus b(*machine_);
    const u32 block = b.r32(ucl + ndk::ucl_CopList);
    const UserCopBlock* record = user_cop_block(block);
    const u32 count = record != nullptr ? b.r16(block + ndk::cl_Count) + 1 : 0;
    if (record == nullptr || count > record->capacity) {
        return;
    }
    const bool full = count == record->capacity;
    b.w16(block + ndk::cl_Count, count);
    b.w32(block + ndk::cl_CopPtr, instruction_at(block, count));
    // Without memory the block stays full, which CMove and CWait refuse.
    const u32 next = full ? new_user_cop_block(kNextBlockRoom) : 0;
    if (next == 0) {
        return;
    }
    // Allocating may have run patched guest code that changed the list.
    if (user_cop_block(block) == nullptr || b.r32(ucl + ndk::ucl_CopList) != block ||
        b.r16(block + ndk::cl_Count) != count) {
        free_user_cop_blocks(next);
        return;
    }
    // The link takes the place of the last instruction, which moves on.
    const u32 last = instruction_at(block, count - 1);
    for (u32 i = 0; i < ndk::CopIns_SIZEOF; i += 2) {
        b.w16(instruction_at(next, 0) + i, b.r16(last + i));
    }
    b.w16(next + ndk::cl_Count, 1);
    b.w32(next + ndk::cl_CopPtr, instruction_at(next, 1));
    b.w16(last + ndk::ci_OpCode, ndk::CPRNXTBUF);
    b.w32(last + ndk::ci_NxtList, next);
    b.w32(block + ndk::cl_Next, next);
    b.w32(ucl + ndk::ucl_CopList, next);
}

// body of: FreeCopList free_cop_list_lvo
void Graphics::free_cop_list_body(u32 block) {
    if (exec_ == nullptr) {
        return;
    }
    if (user_cop_block(block) != nullptr) {
        free_user_cop_blocks(block);
    } else {
        free_cop_list(block);
    }
}

// The UCopList goes too, though the program allocated it. One whose blocks
// graphics.library does not know, as after the end of the program that made
// it, is left alone.
// body of: FreeVPortCopLists free_vport_cop_lists
void Graphics::free_vport_cop_lists_body(u32 vp) {
    if (vp == 0 || exec_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    // TODO: free the sprite lists, once there are functions that make them.
    const u32 list = b.r32(vp + ndk::vp_DspIns);
    const u32 ucl = b.r32(vp + ndk::vp_UCopIns);
    const u32 user = first_user_cop_block(vp);
    b.w32(vp + ndk::vp_DspIns, 0);
    b.w32(vp + ndk::vp_SprIns, 0);
    b.w32(vp + ndk::vp_ClrIns, 0);
    b.w32(vp + ndk::vp_UCopIns, 0);
    if (list != 0) {
        free_cop_list_lvo(list);
    }
    if (user != 0) {
        free_cop_list_lvo(user);
        exec_->free_mem(ucl, ndk::UCopList_SIZEOF);
    }
}

}
