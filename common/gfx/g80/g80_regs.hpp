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

#include "../../types.hpp"

// Register offsets and values of the G84 2D engine, the FIFO that feeds it
// and the bus it sits on. Every BAR0 offset is 32-bit aligned.

namespace hombre::gfx::g80 {

// The chip's boot register and the master enable that resets the FIFO and
// the graphics engine when bits fall and rise again.
constexpr u32 kPmcBoot0 = 0x000000;
constexpr u32 kPmcEnable = 0x000200;
constexpr u32 kPmcEnableReset = 0xffff00ff;
constexpr u32 kPmcEnableAll = 0xffffffff;

// The one MiB window into instance memory at the top of BAR0, and the
// register that points it at a 64 KiB-aligned address in video memory.
constexpr u32 kPraminWindow = 0x001700;
constexpr u32 kPraminBase = 0x700000;
constexpr u32 kPraminBytes = 0x100000;

// FIFO interrupts, interrupt enables and the value that acknowledges all
// pending bits.
constexpr u32 kPfifoIntr = 0x002100;
constexpr u32 kPfifoIntrEn = 0x002140;
constexpr u32 kPfifoIntrAckAll = 0xffffffff;
constexpr u32 kPfifoIntrCacheError = 1u << 0;
constexpr u32 kPfifoIntrDmaPusher = 1u << 12;

// The FIFO's channel switch debug register, which takes one fixed value.
constexpr u32 kPfifoChswDebug1 = 0x00250c;
constexpr u32 kPfifoChswDebug1Value = 0x6f3cfc34;

// Where the handle table is, how many entries it has and whether a lookup
// searches all of them.
constexpr u32 kPfifoRamht = 0x002210;
constexpr u32 kPfifoRamhtValue = 0x1c000800;

// Channel table entry 1: enable and the address of its FIFO context.
constexpr u32 kPfifoChanTable1 = 0x002604;
constexpr u32 kPfifoChanTableEnable = 0x80000000;

// The FIFO cache that feeds the one channel: fetch sizes, the push buffer
// object, its limit and the engines at each end of it.
constexpr u32 kPfifoCacheDmaFetch = 0x003224;
constexpr u32 kPfifoCacheDmaFetchValue = 0x000f0078;
constexpr u32 kPfifoCacheDmaInstance = 0x00322c;
constexpr u32 kPfifoCacheDmaLimit = 0x003234;
constexpr u32 kPfifoCachePull1 = 0x003254;
constexpr u32 kPfifoCachePullEnginePgraph = 1;
constexpr u32 kPfifoCacheCacheInst = 0x00340c;
constexpr u32 kPfifoCacheChanInst = 0x003410;
constexpr u32 kPfifoCacheDmaPut = 0x003240;
constexpr u32 kPfifoCacheDmaGet = 0x003244;
constexpr u32 kPfifoCacheDmaState = 0x003228;
constexpr u32 kPfifoCacheDmaStateError = 0xe0000000;
constexpr u32 kPfifoCachePush0 = 0x003200;
constexpr u32 kPfifoCachePush0Access = 1;
constexpr u32 kPfifoCachePush1 = 0x003204;
constexpr u32 kPfifoCachePush1Value = 0x00010001;
constexpr u32 kPfifoCachePull0 = 0x003250;
constexpr u32 kPfifoCachePull0Access = 1;
constexpr u32 kPfifoCacheDmaPush = 0x003220;
constexpr u32 kPfifoCacheDmaPushValue = 0x00001001;

// The write flush that makes earlier BAR writes visible to the FIFO.
constexpr u32 kPfifoFlush = 0x070000;
constexpr u32 kPfifoFlushTrigger = 1;
constexpr u32 kPfifoFlushBusy = 1u << 1;

// User control area of channel 1, where the driver raises the push buffer
// put pointer and reads the get and reference counters.
constexpr u32 kPfifoUserChannel = 0xc02000;
constexpr u32 kPfifoUserDmaPut = kPfifoUserChannel + 0x40;
constexpr u32 kPfifoUserDmaGet = kPfifoUserChannel + 0x44;
constexpr u32 kPfifoUserRef = kPfifoUserChannel + 0x48;

// Graphics engine trap registers, one per sub-engine.
constexpr u32 kPgraphTrapDispatch = 0x400804;
constexpr u32 kPgraphTrapM2mf = 0x406800;
constexpr u32 kPgraphTrapVfetch = 0x400c04;
constexpr u32 kPgraphTrapStrmout = 0x401800;
constexpr u32 kPgraphTrapCcache = 0x405018;
constexpr u32 kPgraphTrapClipid = 0x402000;
constexpr u32 kPgraphTrapValue = 0xc0000000;

// The graphics engine's trap and interrupt registers, its enable, and the
// bits of an interrupt that mean the engine stopped on an error.
constexpr u32 kPgraphIntr = 0x400100;
constexpr u32 kPgraphTrap = 0x400108;
constexpr u32 kPgraphIntrAckAll = 0xffffffff;
constexpr u32 kPgraphIntrEn = 0x40013c;
constexpr u32 kPgraphIntrIllegalMethod = 1u << 4;
constexpr u32 kPgraphIntrIllegalClass = 1u << 5;
constexpr u32 kPgraphIntrContextSwitch = 1u << 12;
constexpr u32 kPgraphIntrDataError = 1u << 20;
constexpr u32 kPgraphIntrTrap = 1u << 21;

// The context control registers that make the channel's context current
// without a context switch, and the FIFO control that pulls commands.
constexpr u32 kPgraphDispatchCtxctlFlags0 = 0x400824;
constexpr u32 kPgraphDispatchXferEnable = 0x00004000;
constexpr u32 kPgraphCtxctlSwap = 0x400784;
constexpr u32 kPgraphCtxctlCmd = 0x400320;
constexpr u32 kPgraphCtxctlNewCtxDma = 4;
constexpr u32 kPgraphCtxctlCur = 0x40032c;
constexpr u32 kPgraphCtxctlValid = 0x80000000;
constexpr u32 kPgraphFifoControl = 0x400500;
constexpr u32 kPgraphFifoPull = 0x00010001;

// Methods of the 2D class and of the channel object it is bound to.
constexpr u32 kMethodRefCount = 0x0050;
constexpr u32 kMethodBind = 0x0000;
constexpr u32 kMethodNop = 0x0100;
constexpr u32 kMethodSerialize = 0x0110;
constexpr u32 kMethodDmaNotify = 0x0180;
constexpr u32 kMethodDmaDst = 0x0184;
constexpr u32 kMethodDmaSrc = 0x0188;
constexpr u32 kMethodDstFormat = 0x0200;
constexpr u32 kMethodDstLinear = 0x0204;
constexpr u32 kMethodDstPitch = 0x0214;
constexpr u32 kMethodDstWidth = 0x0218;
constexpr u32 kMethodDstHeight = 0x021c;
constexpr u32 kMethodDstAddressHigh = 0x0220;
constexpr u32 kMethodDstAddressLow = 0x0224;
constexpr u32 kMethodSrcFormat = 0x0230;
constexpr u32 kMethodSrcLinear = 0x0234;
constexpr u32 kMethodSrcPitch = 0x0244;
constexpr u32 kMethodSrcWidth = 0x0248;
constexpr u32 kMethodSrcHeight = 0x024c;
constexpr u32 kMethodSrcAddressHigh = 0x0250;
constexpr u32 kMethodSrcAddressLow = 0x0254;
constexpr u32 kMethodClipX = 0x0280;
constexpr u32 kMethodClipY = 0x0284;
constexpr u32 kMethodClipW = 0x0288;
constexpr u32 kMethodClipH = 0x028c;
constexpr u32 kMethodClipEnable = 0x0290;
constexpr u32 kMethodColorKeyEnable = 0x029c;
constexpr u32 kMethodSetup260 = 0x0260;
constexpr u32 kMethodSetup58c = 0x058c;
constexpr u32 kMethodOperation = 0x02ac;
constexpr u32 kMethodOperationSrcCopy = 3;
constexpr u32 kMethodDrawShape = 0x0580;
constexpr u32 kMethodDrawShapeRectangles = 4;
constexpr u32 kMethodDrawColorFormat = 0x0584;
constexpr u32 kMethodDrawColor = 0x0588;
constexpr u32 kMethodDrawPointX0 = 0x0600;
constexpr u32 kMethodDrawPointY0 = 0x0604;
constexpr u32 kMethodDrawPointX1 = 0x0608;
constexpr u32 kMethodDrawPointY1 = 0x060c;
constexpr u32 kMethodSifcBitmapEnable = 0x0800;
constexpr u32 kMethodSifcFormat = 0x0804;
constexpr u32 kMethodSifcWidth = 0x0838;
constexpr u32 kMethodSifcHeight = 0x083c;
constexpr u32 kMethodSifcDxDuFract = 0x0840;
constexpr u32 kMethodSifcDxDuInt = 0x0844;
constexpr u32 kMethodSifcDyDvFract = 0x0848;
constexpr u32 kMethodSifcDyDvInt = 0x084c;
constexpr u32 kMethodSifcDstXFract = 0x0850;
constexpr u32 kMethodSifcDstXInt = 0x0854;
constexpr u32 kMethodSifcDstYFract = 0x0858;
constexpr u32 kMethodSifcDstYInt = 0x085c;
constexpr u32 kMethodSifcData = 0x0860;
constexpr u32 kMethodSafeOverlap = 0x0888;
constexpr u32 kMethodBlitControl = 0x088c;
constexpr u32 kMethodBlitDstX = 0x08b0;
constexpr u32 kMethodBlitDstY = 0x08b4;
constexpr u32 kMethodBlitDstW = 0x08b8;
constexpr u32 kMethodBlitDstH = 0x08bc;
constexpr u32 kMethodBlitDuDxFract = 0x08c0;
constexpr u32 kMethodBlitDuDxInt = 0x08c4;
constexpr u32 kMethodBlitDvDyFract = 0x08c8;
constexpr u32 kMethodBlitDvDyInt = 0x08cc;
constexpr u32 kMethodBlitSrcXFract = 0x08d0;
constexpr u32 kMethodBlitSrcXInt = 0x08d4;
constexpr u32 kMethodBlitSrcYFract = 0x08d8;
constexpr u32 kMethodBlitSrcYInt = 0x08dc;

// Surface format codes, one per byte layout the engine keeps unchanged.
constexpr u32 kFormatR8Unorm = 0xf3;
constexpr u32 kFormatB5g6r5Unorm = 0xe8;
constexpr u32 kFormatBgra8Unorm = 0xcf;

// BLIT_CONTROL selects the sampling origin and the filter.
constexpr u32 kBlitControlOriginCorner = 1u << 0;
constexpr u32 kBlitControlFilterPoint = 1u << 4;

// The handles the driver binds, and the object offsets they name.
constexpr u32 kHandleNull = 0x00000000;
constexpr u32 kHandlePushBuffer = 0x80000011;
constexpr u32 kHandle2D = 0x80000012;
constexpr u32 kHandleVram = 0x80000013;
constexpr u32 kHandleNotifier = 0x80000014;

// The class of the 2D object.
constexpr u32 kClass2D = 0x502d;

// Size limits the engine checks.
constexpr u32 kMaxSurfaceDimension = 8192;
constexpr u32 kMaxPitch = 0x40000;

}
