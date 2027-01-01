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

#include "chipset.hpp"

#include "consoles.hpp"
#include "input.hpp"
#include "machine.hpp"
#include "run.hpp"
#include "sound.hpp"

#include "../apic.hpp"
#include "../clock.hpp"
#include "../monitor.hpp"
#include "../percpu.hpp"
#include "../task_cores.hpp"

#include "../../common/hardware/bus_share.hpp"
#include "../../common/hardware/copper.hpp"
#include "../../common/hardware/moving_registers.hpp"
#include "../../common/hardware/rom_image.hpp"
#include "../../common/libs/native.hpp"
#include "../../common/monitor/machine_choice.hpp"

#include <new>

namespace hombre {

namespace amiga {

namespace {

// With the chip set's display, further down.
void give_back_standard_soon();

// The chip set's display: the copper's last whole frame, the frame it was
// run for and its standard; which frame the drawing follows, the one the
// copper runs through or that last whole one, with the rows it has still to
// look at, and when the frame drawn came; and whether the window is the
// overscan one or the picture laced. The tick of the boot processor alone
// touches these. The frames and the tracker, too large for the kernel
// image, come from the heap with the Amiga display; without them nothing is
// shown.
constinit CopperFrame* copper_frame = nullptr;
constinit CopperFrame* copper_next = nullptr;
constinit WindowTracker* copper_window = nullptr;
constinit u64 copper_frame_number = ~0ull;
constinit VideoStandard copper_standard = VideoStandard::Pal;
constinit FrameDraw copper_draw{};
constinit u64 copper_frame_ready_us = 0;
constinit bool copper_overscan = false;
constinit u32 copper_overscan_program = 0;  // the program shown last
constinit bool copper_laced = false;

// The span the meter counts: when it began, 0 for none, whether the monitor
// covered the display during it, and the core the program's task was last
// seen on; and whether the figures stand beside the picture. The same tick
// alone touches these.
constinit u64 chipset_span_start_us = 0;
constinit bool chipset_span_covered = false;
constinit i32 chipset_core = -1;
constinit bool chipset_note_shown = false;

// The frame the copper runs through now, with its number.
constinit CopperBeam copper_beam{};
constinit u64 copper_beam_frame = ~0ull;

// The frame and line a processor last brought the copper up to, under the
// copper's lock.
constinit u64 caught_up_frame = ~0ull;
constinit u32 caught_up_line = 0;
// When the copper began to wait at a request a handler serves
// (CopperBeam::held), 0 while it runs; when the beam the handlers read
// began to lag (AmigaHardware::beam_lag_us), 0 while it does not; and the
// last frame whose vertical blank servers have begun. Under the copper's
// lock.
constinit u64 copper_held_since_us = 0;
constinit u64 beam_lag_since_us = 0;
constinit u64 vertb_served_frame = 0;
// The level of the program's handler the copper waits for, 0 while none.
// Under the copper's lock.
constinit u32 program_handler_level = 0;
// The processor that runs the handlers exec serves, ~0 while none runs;
// how the handler polls the beam; and when on the clock the copper began
// to wait for its next read, 0 while it does not (see
// follow_handler_read). Under the copper's lock.
constexpr u32 kNoHandlerCpu = ~0u;
constinit u32 handler_cpu = kNoHandlerCpu;
constinit BeamPoll handler_poll{};
constinit u64 handler_read_us = 0;
// Held around the copper's run through its frame and its passage to the
// next: the tick runs it on as the beam moves, and a processor that starts
// a blit or reads the beam position brings it up to the beam first
// (catch_up_beam).
constinit IrqSpinLock<> copper_beam_lock{};
// The lines whose collisions CLXDAT has had of the frame run_static_copper
// made, while that frame is the one drawn (static_frame_live). The beam's
// frames keep their own. Under the copper's lock.
constinit FrameCollisions static_collisions{};
constinit bool static_frame_live = false;
// The processor's blits as the copper's bitplane fetches see them run, in
// buffers from the heap: kBlitShadowWords words, as many as a processor's
// write runs at once (kWriteBlitWords), the largest blit BLTSIZE asks for,
// and room for kBlitShadowBlits blits, some frames' worth of a game's. An
// ECS Agnus's bigger blits run on in memory a tick at a time, which the
// fetches see as they go; the shadow keeps none of them
// (BlitShadow::record), which keeps the buffer at a size worth holding.
constexpr u32 kBlitShadowWords = kWriteBlitWords;
constexpr u32 kBlitShadowBlits = 512;
constinit BlitShadow blit_shadow{};

// The program the pacing policy logged last, so that each is logged once.
// Written on several processors and zeroed from the interrupt; a lost
// update only logs a line twice.
constinit u32 last_paced_program = 0;

// The task whose View LoadView shows, 0 while the screens are shown. It
// gives the display back when it ends, as copper_owner does, but it leaves
// the chips to the system and so runs at full speed.
constinit volatile u32 view_owner = 0;

// The task that last wrote Paula's registers or DMACON's audio bits, whose
// sound stops when it ends.
constinit volatile u32 audio_owner = 0;
// INTENA as it was before a program first took the interrupts, which a
// program that ends with the interrupts gives back.
constinit volatile u16 system_intena = 0;

// The level 4 and 6 autovectors as the system keeps them, given back when a
// program that took the interrupts ends.
constinit u32 system_level4_vector = 0;
constinit u32 system_level6_vector = 0;
// The processor's writes to INTENA and INTREQ, counted for exec, which
// calls a handler SetIntVector put in place again only after one when the
// handler left its request.
constinit u32 interrupt_writes = 0;

// Where the autovectors of levels 4 and 6 lie, and the first of all.
constexpr u32 kLevel4Vector = 0x70;
constexpr u32 kLevel6Vector = 0x78;
constexpr u32 kAutovectorBase = 0x60;
// GfxBase's LOFlist, the list the system's list jumps to through COP2LC.
constexpr u32 kGbLOFlist = 50;

// The INTREQ lines, the vertical blank aside, whose handlers the program
// that owns INTENA takes itself; see program_handled_lines.
u16 program_handled_lines(u64 now_us);

// Points one of the copper's location registers, high being its first word,
// at list. The caller holds the copper's lock, so that a frame that begins
// meanwhile takes no half of it.
void point_copper_locked(u32 high, u32 list) {
    CustomChips& chips = amiga_hardware.custom();
    chips.write_word(high, static_cast<u16>(list >> 16));
    chips.write_word(high + 2, static_cast<u16>(list));
}

void point_copper(u32 high, u32 list) {
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    point_copper_locked(high, list);
    copper_beam_lock.unlock(saved);
}

// COP1LC at the system's list and COP2LC at the one it jumps to: the
// screens' list, or the system's empty one without it.
void point_copper_at_system() {
    point_copper(CustomChips::COP1LCH, graphics.system_copper_list());
    point_copper(CustomChips::COP2LCH, graphics.system_cop2_list());
}

// The sprite pointers as the system's list loads them each frame.
void point_sprites_as_system() {
    for (u32 sprite = 0; sprite < CustomChips::kSprites; ++sprite) {
        const u32 data = graphics.system_sprite(sprite);
        if (data != 0) {
            amiga_hardware.custom().set_sprpt(sprite, data);
        }
    }
}

// The sprites once a program has left the display: none armed, as the
// system's sprite DMA leaves them within a frame.
void put_sprites_away() {
    for (u32 sprite = 0; sprite < CustomChips::kSprites; ++sprite) {
        amiga_hardware.custom().write_word(CustomChips::SPR0CTL + sprite * 8, 0);
    }
    point_sprites_as_system();
}

// The registers a View or a program sets for its own mode, back as they are
// from reset: a program that takes the display later may count on them.
void put_modes_away() {
    CustomChips& chips = amiga_hardware.custom();
    chips.write_word(CustomChips::FMODE, 0);
    chips.write_word(CustomChips::BPLCON2, 0x0024);
    chips.write_word(CustomChips::BPLCON3, 0x0C00);
    chips.write_word(CustomChips::BPLCON4, 0x0011);
}

// The longest a late handler's beam lags: a frame of the slower standard.
constexpr u64 kBeamLagLimitUs = 1000000 / 50;

// The moment whose beam the processors read at now: now, or as long before
// as a late handler's beam lags.
u64 processor_beam_us(u64 now) {
    const u64 lag = amiga_hardware.beam_lag_us();
    return lag < now ? now - lag : now;
}

u64 processor_beam_us() {
    return processor_beam_us(clock_us());
}

// Under the copper's lock, after it ran: when it began to wait at a
// request, if it does, telling the program that owns INTENA at once so
// that its processor takes the request.
void note_copper_hold() {
    if (copper_beam.held() == 0) {
        copper_held_since_us = 0;
    } else if (copper_held_since_us == 0) {
        copper_held_since_us = clock_us();
        post_program_interrupt();
    }
}

// Under the copper's lock: the handlers' reads of the beam no longer hold
// the copper back.
void end_handler_wait() {
    handler_read_us = 0;
    copper_beam.uncap();
}

// The longest the copper waits for a handler's next read of the beam.
constexpr u64 kHandlerReadWaitUs = 2000;
// The most the short pauses of one handler's reads add to the lag of the
// beam, all told: the other processors wait while it runs, and the whole
// machine loses what the beam stands still for. The tick's work takes a
// processor for less at a time (kChipsetDrawPace); a longer pause, of the
// processor taken away whole, lags the beam in full (BeamPoll).
constexpr u64 kHandlerLagUs = 1000;

// Under the copper's lock: a handler that has not read the beam for a
// while does not hold the copper back any longer.
void end_stale_handler_wait(u64 now_us) {
    if (handler_read_us != 0 && now_us - handler_read_us >= kHandlerReadWaitUs) {
        end_handler_wait();
    }
}

// Under the copper's lock: the beam the processors read is the beam again.
void end_beam_lag() {
    amiga_hardware.set_beam_lag_us(0);
    beam_lag_since_us = 0;
    end_handler_wait();
}

// Brings the copper and the bitplane fetches up to the beam, now, under
// the copper's lock: the lines the beam has passed then show chip memory as
// it was when the beam passed them, as on the chips, and not as a processor
// leaves it after; the tick alone fetches them up to a millisecond, some 16
// lines, late. A frame the beam has left is run to its end; the tick makes
// it the one to draw and starts the next, whose lines before now it fetches
// as they were. True when the copper runs with the beam, and now says
// where the beam is. With asked_us, the beam is where it was then.
bool catch_up_beam_locked(VideoNow& now, u64 asked_us = 0) {
    const u64 beam_us = processor_beam_us(asked_us != 0 ? asked_us : clock_us());
    if (!copper_beam.started() || !(program_copper_running() || screens_copper_running()) ||
        !g_video_timing.try_at(beam_us, now) || now.standard != copper_beam_standard ||
        now.frames < copper_beam_frame) {
        return false;
    }
    const u32 line = now.frames == copper_beam_frame ? now.line : kCopperMaxLines;
    const u64 now_us = clock_us();
    end_stale_handler_wait(now_us);
    copper_beam.hold_at_requests(static_cast<u16>(exec.served_vector_lines(now_us) |
                                                   program_handled_lines(now_us)));
    // Only a step to another line has work worth timing: a program polls the
    // beam far more often than that.
    if (line == caught_up_line && copper_beam_frame == caught_up_frame) {
        copper_beam.run_to_line(line);
        note_copper_hold();
        return true;
    }
    caught_up_line = line;
    caught_up_frame = copper_beam_frame;
    const u64 from = __builtin_ia32_rdtsc();
    copper_beam.beam_at(now.frames, now.line);
    copper_beam.run_to_line(line);
    note_copper_hold();
    chipset_meter.copper_took(__builtin_ia32_rdtsc() - from);
    return true;
}

// Before a processor acts on the beam position it reads; with asked_us,
// the beam where it was then.
void catch_up_beam(u64 asked_us = 0) {
    if (__atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED) == ~0ull) {
        return;
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    VideoNow now{};
    (void)catch_up_beam_locked(now, asked_us);
    copper_beam_lock.unlock(saved);
}

// A processor's strobe of COPJMP1 or COPJMP2: the copper, brought up to the
// beam, goes on from COP1LC or COP2LC there, as the chips restart it at once
// (CopperBeam::jump). A program turns copper DMA off around the strobe as a
// rule; the write that did so brought the copper to the beam, and it takes
// the new list once DMA is on again. A frame the copper has yet to start
// starts at COP1LC.
void jump_copper(u32 strobe) {
    if (__atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED) == ~0ull) {
        return;
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    VideoNow now{};
    const bool placed =
        catch_up_beam_locked(now) ||
        (copper_beam.started() && g_video_timing.try_at(processor_beam_us(clock_us()), now) &&
         now.standard == copper_beam_standard);
    if (placed && now.frames == copper_beam_frame) {
        CustomChips& chips = amiga_hardware.custom();
        copper_beam.jump(strobe == CustomChips::COPJMP1 ? chips.cop1lc() : chips.cop2lc(),
                         now.line);
    }
    copper_beam_lock.unlock(saved);
}

// Before a processor's BLTSIZE write of size runs its blit, whole unless it
// is bigger than kWriteBlitWords: the beam comes up to now, and the bitplane
// fetches see the blit run from now on, after the ones before it, as the
// chips would run it (BlitShadow). While the chip set's picture is not the
// copper's, they see memory as it is.
void begin_processor_blit(const BlitSize& size) {
    if (__atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED) == ~0ull) {
        return;
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    VideoNow now{};
    if (catch_up_beam_locked(now)) {
        const u32 chip_bytes =
            machine.mem.ram_size < m68k::kChipBytes ? machine.mem.ram_size : m68k::kChipBytes;
        const u64 from = __builtin_ia32_rdtsc();
        blit_shadow.record(machine.mem.base, chip_bytes, amiga_hardware.custom().blit_writes(size),
                           beam_clock(timing_of(now.standard), now.frames, now.line, now.hpos));
        // What the fetches need of the blit is part of its cost.
        chipset_meter.blit_ran(0, __builtin_ia32_rdtsc() - from);
    } else {
        blit_shadow.clear();
    }
    copper_beam_lock.unlock(saved);
}

// The collisions of the lines of a static frame the beam has passed, while
// it is the frame of now; under the copper's lock. Its lines were fetched
// as the frame began.
void collide_static_frame() {
    VideoNow now{};
    if (!static_frame_live || !g_video_timing.try_at(clock_us(), now) ||
        now.frames != copper_frame_number || now.standard != copper_standard) {
        return;
    }
    static_collisions.run_to(copper_frame->bitplanes, copper_frame->sprites, now.line,
                             amiga_hardware.custom());
}

// A static frame that stops being drawn has the collisions of its lines
// the beam has not been brought to yet; under the copper's lock.
void finish_static_collisions() {
    if (!static_frame_live) {
        return;
    }
    static_frame_live = false;
    static_collisions.run_to(copper_frame->bitplanes, copper_frame->sprites, copper_frame->lines,
                             amiga_hardware.custom());
}

// Under the copper's lock: CLXDAT gets the collisions of every line the beam
// has passed, of the copper's frame or a static one.
void collide_to_beam_locked() {
    VideoNow now{};
    if (!catch_up_beam_locked(now)) {
        collide_static_frame();
    }
}

// Before CLXCON changes, the lines the beam has passed collide as it was.
void collide_to_beam() {
    if (__atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED) == ~0ull) {
        return;
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    collide_to_beam_locked();
    copper_beam_lock.unlock(saved);
}

// A read of CLXDAT: the collisions of the lines the beam has passed, found
// now if the drawing has not looked at them, and read under the copper's
// lock, so that no line found meanwhile is lost to the read's clearing.
// The first read has them looked for from then on (CustomChips).
u32 read_collisions(AmigaHardware& hardware, u32 address, u32 bytes) {
    hardware.custom().want_collisions();
    if (__atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED) == ~0ull) {
        return hardware.read(address, bytes);
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    collide_to_beam_locked();
    const u32 value = hardware.read(address, bytes);
    copper_beam_lock.unlock(saved);
    return value;
}

// CLXDAT, the collisions.
constexpr u32 kCollisionsStart = 0xDFF00E;
constexpr u32 kCollisionsEnd = 0xDFF010;

// The processor's accesses to the CIAs, a cycle of the E clock apart at
// least (CiaAccessPace). Its wait is for a single cycle at most, should
// the processors' counters differ.
constinit CiaAccessPace cia_pace{};

void wait_for_cia(u32 address) {
    if (address < kHardwareStart || address >= kCiaEnd) {
        return;
    }
    const u64 per_ms = clock_ticks_per_ms();
    if (per_ms == 0) {
        return;
    }
    const u64 cycle = per_ms * 1000 / eclock_hz(g_video_timing.standard());
    const u64 now = __builtin_ia32_rdtsc();
    const u64 at = cia_pace.access_at(now, cycle);
    const u64 wait = at - now < cycle ? at - now : cycle;
    while (__builtin_ia32_rdtsc() - now < wait) {
        asm volatile("pause");
    }
}

// The CIA resources' way to the chips. A unit's line is the system's to
// serve while its level's autovector is the system's own: a program that
// put its own handler there takes the chip's requests itself.
u32 cia_register(u32 unit, u32 reg) {
    return (unit == 0 ? CiaResource::kCiaA : CiaResource::kCiaB) + (reg << 8);
}

u8 cia_host_read(void*, u32 unit, u32 reg) {
    return static_cast<u8>(amiga_hardware.read(cia_register(unit, reg), 1));
}

void cia_host_write(void*, u32 unit, u32 reg, u8 value) {
    amiga_hardware.write(cia_register(unit, reg), 1, value);
}

u64 cia_host_due_us(void*, u32 unit) {
    u32 handler = 0;
    const u32 vector = unit == 0 ? kLevel2Vector : kLevel6Vector;
    const u32 system = unit == 0 ? system_level2_vector : system_level6_vector;
    if (!machine.mem.read32(vector, handler) || handler != system) {
        return ~0ull;
    }
    return amiga_hardware.cia_line_due_us(g_video_timing.at(clock_us()), unit);
}

// exec's way to the chips' lines, for the handlers SetIntVector puts in
// place.
u16 chip_line_requests(void*) {
    return amiga_hardware.interrupt_requests(g_video_timing.at(clock_us()));
}

u64 chip_lines_due_us(void*, u16 lines) {
    return amiga_hardware.lines_due_us(g_video_timing.at(clock_us()), lines);
}

// As the processor taking the interrupt: a blit that has ended and an audio
// block that has started show their requests in INTREQ, and the frame's
// vertical blank counts as taken.
u16 enter_chip_lines(void*, u16 lines) {
    const VideoNow now = g_video_timing.at(clock_us());
    const u16 requests = amiga_hardware.interrupt_requests(now);
    if ((lines & CustomChips::kBlitterInterrupt) != 0) {
        amiga_hardware.custom().poll_blit(now.now_us);
    }
    if ((lines & CustomChips::kAudioInterrupts) != 0) {
        amiga_hardware.custom().poll_audio(now.now_us);
    }
    if ((lines & requests & CustomChips::kVerticalBlank) != 0) {
        amiga_hardware.custom().take_vertical_blank(now.frames);
    }
    return requests;
}

u32 chip_line_writes(void*) {
    return __atomic_load_n(&interrupt_writes, __ATOMIC_ACQUIRE);
}

// A server chain's line goes on or off, or its request was served: the
// register changes under the copper's lock and the write counts as the
// processor's. The system restores system_intena when a program that took
// INTENA ends, so the line changes there too.
void chip_lines_enable(void*, u16 lines, bool on) {
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    CustomChips& chips = amiga_hardware.custom();
    chips.write_word(CustomChips::INTENA,
                     static_cast<u16>(on ? lines | CustomChips::kSetClear : lines));
    if (interrupt_owner == 0) {
        system_intena = chips.intena();
    } else {
        system_intena = static_cast<u16>(on ? system_intena | lines : system_intena & ~lines);
    }
    __atomic_fetch_add(&interrupt_writes, 1u, __ATOMIC_RELEASE);
    copper_beam_lock.unlock(saved);
}

void chip_lines_clear(void*, u16 lines) {
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    amiga_hardware.custom().write_word(CustomChips::INTREQ, lines);
    __atomic_fetch_add(&interrupt_writes, 1u, __ATOMIC_RELEASE);
    copper_beam_lock.unlock(saved);
}

// exec is about to call the handlers of lines, or, with 0, they returned.
// A copper that waits at one of their requests runs on, and the handlers
// read the beam from there on, as if they had come as soon as the chips'
// processor would, at once: the registers they change then change the
// lines after the request, wherever the beam is meanwhile. The vertical
// blank servers read it from the start of their frame while the copper
// waits there or has yet to start the frame (CopperBeam::serve). The
// copper follows the reads of the beam their processor makes while they
// poll it (follow_handler_read).
void chip_lines_serving(void*, u16 lines) {
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    VideoNow now{};
    const u64 now_us = clock_us();
    if (lines == 0) {
        end_beam_lag();
        if (handler_cpu == this_cpu().cpu_id) {
            handler_cpu = kNoHandlerCpu;
        }
    } else {
        end_handler_wait();
        handler_cpu = this_cpu().cpu_id;
        handler_poll.begin(timing_of(copper_beam_standard).colour_clock_hz * kHandlerLagUs /
                           1000000);
    }
    if (lines != 0 && g_video_timing.try_at(now_us, now)) {
        if ((lines & CustomChips::kVerticalBlank) != 0 && now.frames > vertb_served_frame) {
            vertb_served_frame = now.frames;
        }
        if (now.standard == copper_beam_standard) {
            const StandardTiming& timing = timing_of(now.standard);
            const u64 from = copper_beam.serve(lines, now.frames);
            if (copper_beam.held() == 0) {
                copper_held_since_us = 0;
            }
            const u64 at = beam_clock(timing, now.frames, now.line, now.hpos);
            const u64 behind = from < at ? (at - from) * 1000000 / timing.colour_clock_hz : 0;
            if (behind != 0 && behind < 1000000 / timing.vblank_hz) {
                amiga_hardware.set_beam_lag_us(behind);
                beam_lag_since_us = now_us;
            }
        }
    }
    copper_beam_lock.unlock(saved);
}

// A read of the beam by the processor that runs the handlers, begun at
// asked_us: one that polls the beam has the copper wait for its next read,
// and a read after it lost its processor for a while sees the beam where
// the handler would have, as BeamPoll has it, until the handlers return.
// A read that waited long for the copper sees the beam where it was as it
// began. The short pauses of one handler add kHandlerLagUs to the lag at
// most, and the lag stays under a frame. Gives the moment on the clock to
// read the beam registers as at, so that the read sees the beam where the
// copper waits whatever holds its processor up on the way, 0 for a read
// outside the handlers.
u64 follow_handler_read(u64 asked_us) {
    const u32 cpu = this_cpu().cpu_id;
    if (__atomic_load_n(&handler_cpu, __ATOMIC_RELAXED) != cpu) {
        return 0;
    }
    const u64 saved = copper_beam_lock.lock(cpu);
    const u64 now_us = clock_us();
    const u64 lag = amiga_hardware.beam_lag_us();
    VideoNow beam{};
    if (handler_cpu != cpu || lag >= asked_us || !g_video_timing.try_at(asked_us - lag, beam) ||
        beam.standard != copper_beam_standard || beam.frames != copper_beam_frame) {
        if (handler_cpu == cpu) {
            end_handler_wait();
        }
        copper_beam_lock.unlock(saved);
        return 0;
    }
    end_stale_handler_wait(asked_us);
    const StandardTiming& timing = timing_of(beam.standard);
    const u64 frame_us = 1000000 / timing.vblank_hz;
    u64 waited = now_us - asked_us;
    if (waited <= BeamPoll::kPollUs || lag + waited + 1 >= frame_us) {
        waited = 0;
    }
    waited = handler_poll.hold(waited * timing.colour_clock_hz / 1000000) * 1000000 /
             timing.colour_clock_hz;
    const u64 read = beam_clock(timing, beam.frames, beam.line, beam.hpos);
    const u64 room = lag + waited + 1 < frame_us ? frame_us - 1 - lag - waited : 0;
    const u64 at = handler_poll.read(asked_us, read, jit.blocks_entered(), copper_beam.capped(),
                                     room * timing.colour_clock_hz / 1000000, jit.pace_halts());
    const u64 shift = waited + (read - at) * 1000000 / timing.colour_clock_hz;
    if (shift != 0) {
        amiga_hardware.set_beam_lag_us(lag + shift);
        if (beam_lag_since_us == 0) {
            beam_lag_since_us = now_us;
        }
    }
    if (handler_poll.polls()) {
        copper_beam.cap_at(at);
    } else {
        copper_beam.uncap();
    }
    handler_read_us = copper_beam.capped() ? now_us : 0;
    copper_beam_lock.unlock(saved);
    return asked_us + waited;
}

u32 hardware_read(void* ctx, u32 address, u32 bytes) {
    jit.pace_point(reads_a_counter(address, bytes));
    wait_for_cia(address);
    if (address >= kBeamRegistersStart && address < kBeamRegistersEnd) {
        chipset_meter.beam_read();
        // Where the beam was as the read began: waiting for the copper
        // takes no time on the chips.
        const u64 asked_us = clock_us();
        catch_up_beam(asked_us);
        const u64 read_us = follow_handler_read(asked_us);
        if (read_us != 0) {
            return static_cast<AmigaHardware*>(ctx)->read_at(address, bytes, read_us);
        }
    }
    if (address < kCollisionsEnd && address + bytes > kCollisionsStart) {
        return read_collisions(*static_cast<AmigaHardware*>(ctx), address, bytes);
    }
    return static_cast<AmigaHardware*>(ctx)->read(address, bytes);
}

// The task whose 68000 code runs on this processor, 0 for none, as the
// scheduler has it: exec's own idea of the running task holds only under the
// library lock.
u32 running_task() {
    u32 core = 0;
    if (!task_cores_self(core)) {
        return 0;
    }
    const i32 slot = exec.scheduler().current_of(core);
    return slot >= 0 ? exec.scheduler().slot(static_cast<u32>(slot)).task_addr : 0;
}

// Logs a newly paced program, named after the task that runs it, once.
void note_paced(u32 id, u32 task) {
    if (id == 0 || id == __atomic_load_n(&last_paced_program, __ATOMIC_RELAXED)) {
        return;
    }
    __atomic_store_n(&last_paced_program, id, __ATOMIC_RELAXED);
    for (u32 slot = 0; slot < exec.task_slots(); ++slot) {
        TaskInfo info;
        if (exec.task_info(slot, info) && info.task_addr == task) {
            LogLine().text("m68k: paced ").text(info.name).send();
            return;
        }
    }
}

// The program whose lost write was logged, so that only its first is.
constinit u64 last_losing_program = 0;

// Who last pointed the copper at a list: a program's number in the high half,
// or for a task of no program its address in the low one; 0 for nobody.
// Unlike copper_owner it leaves out who only writes DMACON, as a player of
// music does.
constinit u64 copper_list_owner = 0;

// What copper_list_owner says of the task this processor runs. Safe with no
// lock held, as translated code asks.
u64 running_list_owner() {
    u32 core = 0;
    const u32 program = task_cores_self(core) ? exec.program_on(core) : 0;
    return program != 0 ? u64{program} << 32 : running_task();
}

// The running task points the copper at a list. A task of no program, such as
// the one that calls a program's interrupt server, does not take the display
// from the program that has it.
void note_copper_list() {
    const u64 owner = running_list_owner();
    if ((owner >> 32) != 0 || (__atomic_load_n(&copper_list_owner, __ATOMIC_RELAXED) >> 32) == 0) {
        __atomic_store_n(&copper_list_owner, owner, __ATOMIC_RELAXED);
    }
}

// Whether owner, as running_list_owner names it, has taken the display over:
// its copper list is in place, or the machine is its own.
bool has_the_display(u64 owner) {
    return machine_owns_display ||
           (owner != 0 && owner == __atomic_load_n(&copper_list_owner, __ATOMIC_RELAXED) &&
            program_list_in_place());
}

// A write to an address without memory. On an Amiga nothing answers it and
// it is lost, and a demo may make one without its author having noticed. A
// program that has taken the display over goes on after it; any other is
// ended with a bus error, which shows the fault.
bool hardware_write_lost(void*, u32 address, u32) {
    const u64 owner = running_list_owner();
    if (!has_the_display(owner)) {
        return false;
    }
    if (__atomic_exchange_n(&last_losing_program, owner, __ATOMIC_RELAXED) != owner) {
        LogLine().text("m68k: write to ").hex(address).text(" lost, no memory there").send();
    }
    return true;
}

constexpr u32 kCustomBase = 0xDFF000;

// What the chips say of a wait loop's read; see AmigaHardware::steady_while.
u64 hardware_steady_while(void* ctx, u32 address, u32 bytes, const m68k::IdleKeep& keep) {
    return static_cast<AmigaHardware*>(ctx)->steady_while(address, bytes, keep, keep.bits);
}

bool hardware_is_interrupt_enables(void*, u32 address) {
    return address == kCustomBase + CustomChips::INTENA;
}

// The level the running program holds interrupts off up to.
u32 program_interrupt_mask() {
    return (machine.cpu.sr >> 8) & 7;
}

// A loop that writes INTENA has the program take an interrupt the moment it
// is due: one that comes by time is due no sooner than this.
u64 hardware_quiet_until(void*, const u16* values, u32 count) {
    const u64 now_us = clock_us();
    VideoNow now{};
    if (!g_video_timing.try_at(now_us, now)) {
        return 0;
    }
    return amiga_hardware.next_timed_request_us(now, values, count, program_interrupt_mask());
}

// The longest a vertical blank waits for the copper to start its frame: a
// little over the tick's period, in which the tick starts it. A handler
// kept longer would come too late for the first lines its frame shows.
constexpr u64 kCopperStartWaitUs = 1250;

// Whether the vertical blank of the frame now waits for the copper to
// start that frame. On the chips the copper restarts at its list as each
// frame begins and runs the moves at its top within a few colour clocks,
// long before the processor takes the vertical blank raised at the same
// moment, so a handler that rewrites the list, or the registers its top
// loads, always acts after the copper read them. Here the tick starts the
// frame, up to a millisecond after the beam did, and posts the interrupt
// as it does.
bool copper_frame_due(const VideoNow& now) {
    const u64 frame = __atomic_load_n(&copper_beam_frame, __ATOMIC_RELAXED);
    if (!program_copper_running() || frame == ~0ull || frame >= now.frames) {
        return false;
    }
    const StandardTiming& timing = timing_of(now.standard);
    return u64{now.line} * timing.line_pair_clocks * 1000000 <
           kCopperStartWaitUs * 2 * timing.colour_clock_hz;
}

// Whether the program's next interrupt is a vertical blank that waits
// for the copper to start its frame: level 3 is the highest of the
// requests above the mask, and the vertical blank is among them.
bool vertical_blank_waits(const VideoNow& now, u16 requests, u32 mask) {
    return CustomChips::highest_interrupt_level(requests, mask) == 3 &&
           (requests & CustomChips::kVerticalBlank) != 0 && copper_frame_due(now);
}

// The moment the running task's own next interrupt can come due by time
// alone: ~0 for a task that takes none, 0 when one is due now. While the
// vertical blank waits for the copper to start its frame, the next request
// a higher level could take by time is reported instead, level 3 and below
// held as the vertical blank is.
u64 hardware_interrupt_due(void*) {
    if (running_task() != interrupt_owner) {
        return ~0ull;
    }
    const u64 now_us = clock_us();
    VideoNow now{};
    if (!g_video_timing.try_at(now_us, now)) {
        return 0;
    }
    const u64 due = amiga_hardware.next_timed_request_us(now, nullptr, 0,
                                                           program_interrupt_mask());
    if (due == 0 &&
        vertical_blank_waits(now, amiga_hardware.interrupt_requests(now),
                             program_interrupt_mask())) {
        return amiga_hardware.next_timed_request_us(now, nullptr, 0, 3);
    }
    return due;
}

bool takes_the_copper(u32 address) {
    const u32 reg = address - kCustomBase;
    return (reg >= CustomChips::COP1LCH && reg <= CustomChips::COPJMP2) ||
           reg == CustomChips::DMACON;
}

// The core that runs task, -1 for none. Asked without the lock, from a
// hardware write of any processor.
i32 core_running(u32 task) {
    const u32 cores = task_cores_count();
    for (u32 core = 0; core < cores; ++core) {
        const i32 slot = exec.scheduler().current_of(core);
        if (slot >= 0 && exec.scheduler().slot(static_cast<u32>(slot)).task_addr == task) {
            return static_cast<i32>(core);
        }
    }
    return -1;
}

// Wakes exec's interrupt task for a request that a handler SetIntVector put
// in place waits for, one that the copper, a key or a write raised. Safe
// with no lock held, as post_program_interrupt.
void post_vector_interrupt() {
    const u16 lines = exec.vector_lines();
    VideoNow now{};
    if (lines == 0 || !g_video_timing.try_at(clock_us(), now) ||
        (amiga_hardware.interrupt_requests(now) & lines) == 0) {
        return;
    }
    exec.ask_interrupts();
}

// A write that has a processor's blit of size run, timed: the words of it
// the write runs, kWriteBlitWords at most; run_blit counts the rest.
void write_blit_size(void* ctx, u32 address, u32 bytes, u32 value, const BlitSize& size) {
    const u64 from = __builtin_ia32_rdtsc();
    static_cast<AmigaHardware*>(ctx)->write(address, bytes, value);
    const u64 words = u64{size.words} * size.rows;
    chipset_meter.blit_ran(words < kWriteBlitWords ? words : kWriteBlitWords,
                           __builtin_ia32_rdtsc() - from);
}

// Whether the program that owns INTENA has its own handler at the level 4
// autovector: exec serves the audio lines otherwise.
bool program_handles_audio() {
    u32 handler = 0;
    return machine.mem.read32(kLevel4Vector, handler) && handler != 0 &&
           handler != system_level4_vector &&
           (handler < kSystemHandler || handler >= kSystemHandlersEnd);
}

// Whether the program that owns INTENA takes the vertical blank with a
// handler of its own at the level 3 autovector.
bool program_takes_vertical_blank(u64 now_us) {
    u32 handler = 0;
    const bool own = machine.mem.read32(kLevel3Vector, handler) && handler != 0 &&
                     handler != system_level3_vector &&
                     (handler < kSystemHandler || handler >= kSystemHandlersEnd);
    return program_serves_vertical_blank(interrupt_owner != 0, amiga_hardware.custom().intena(),
                                         own, exec.own_interrupts_held_off(now_us));
}

// The INTREQ lines, the vertical blank aside, whose handlers the program
// that owns INTENA takes: its master bit is on, the interrupts are not
// held off, and the line's level autovector holds a handler of the
// program's own, not the system's saved vector nor one of its handlers.
u16 program_handled_lines(u64 now_us) {
    if (interrupt_owner == 0 || exec.own_interrupts_held_off(now_us)) {
        return 0;
    }
    const u16 intena = amiga_hardware.custom().intena();
    if ((intena & CustomChips::kMasterEnable) == 0) {
        return 0;
    }
    // Levels 1 and 5 have no system handler saved.
    const u32 system_vectors[] = {0, 0, system_level2_vector, system_level3_vector,
                                  system_level4_vector, 0, system_level6_vector};
    u16 lines = 0;
    for (u32 level = 1; level <= 6; ++level) {
        u32 handler = 0;
        if (!machine.mem.read32(kAutovectorBase + 4 * level, handler) || handler == 0 ||
            (handler & 1) != 0 || handler == system_vectors[level] ||
            (handler >= kSystemHandler && handler < kSystemHandlersEnd)) {
            continue;
        }
        lines = static_cast<u16>(lines | (CustomChips::level_requests(level) & intena));
    }
    return static_cast<u16>(lines & ~CustomChips::kVerticalBlank);
}

// Has this processor's timer come when the next audio request of the program
// that owns INTENA is due, so that its level 4 handler is entered as the
// block starts rather than at the next tick. With interrupts off, on the
// processor that runs the owner.
void wake_for_audio(const VideoNow& now) {
    if (!program_handles_audio()) {
        return;
    }
    const u64 due = amiga_hardware.lines_due_us(now, CustomChips::kAudioInterrupts);
    if (due != ~0ull && due > now.now_us) {
        (void)apic_wake_within_us(due - now.now_us);
    }
}

// After a write of the owner's that can move its next audio request.
void wake_owner_for_audio() {
    if (interrupt_owner == 0 || running_task() != interrupt_owner) {
        return;
    }
    const u64 flags = irq_save();
    VideoNow now{};
    if (g_video_timing.try_at(clock_us(), now)) {
        wake_for_audio(now);
    }
    irq_restore(flags);
}

// Whether a write can move an audio request: a channel's DMA going on or
// off, a period, or a word to play.
bool moves_audio_requests(u32 reg, u32 bytes, u32 value) {
    const u32 dmacon = bytes == 4 ? value >> 16 : value;
    return (reg == CustomChips::DMACON &&
            (dmacon & (Paula::kAudioDma | Paula::kDmaEnable)) != 0) ||
           Paula::moves_requests(reg) || (bytes == 4 && Paula::moves_requests(reg + 2));
}

// The register a write starts a blit at, BLTSIZE or BLTSIZH, and the word it
// writes there. A byte reaches its word with the byte in both halves, as on
// the 68000's bus; a long write reaches two words, second after the first.
struct BlitStart {
    bool starts;
    bool second;
    u32 reg;
    u16 value;
};

BlitStart blit_start_of(CustomChips& chips, u32 reg, u32 bytes, u32 value) {
    if (bytes == 1) {
        const u32 word = reg & ~1u;
        if (chips.starts_blit(word)) {
            return BlitStart{true, false, word, static_cast<u16>((value & 0xFF) * 0x0101)};
        }
        return BlitStart{false, false, 0, 0};
    }
    if (chips.starts_blit(reg)) {
        return BlitStart{true, false, reg, static_cast<u16>(bytes == 4 ? value >> 16 : value)};
    }
    if (bytes == 4 && chips.starts_blit(reg + 2)) {
        return BlitStart{true, true, reg + 2, static_cast<u16>(value)};
    }
    return BlitStart{false, false, 0, 0};
}

void hardware_write(void* ctx, u32 address, u32 bytes, u32 value) {
    jit.pace_point();
    wait_for_cia(address);
    const u32 reg = address - kCustomBase;
    CustomChips& chips = amiga_hardware.custom();
    const BlitStart blit = blit_start_of(chips, reg, bytes, value);
    if (blit.starts && blit.second) {
        // BLTDPTL and BLTSIZE, or BLTSIZV and BLTSIZH, in one write: the
        // first word goes in before the blit starts and takes its size.
        static_cast<AmigaHardware*>(ctx)->write(address, 2, value >> 16);
        const BlitSize size = chips.blit_size_of(blit.reg, blit.value);
        begin_processor_blit(size);
        write_blit_size(ctx, address + 2, 2, value & 0xFFFF, size);
        if (exec.vector_lines() != 0) {
            exec.ask_interrupts();
        }
        post_program_interrupt();
        return;
    }
    BlitSize size{0, 0};
    if (blit.starts) {
        size = chips.blit_size_of(blit.reg, blit.value);
        begin_processor_blit(size);
    }
    if (reg == CustomChips::INTENA && interrupt_owner == 0) {
        system_intena = amiga_hardware.custom().intena();
    }
    if (reg <= CustomChips::INTREQ && reg + bytes > CustomChips::INTENA) {
        __atomic_fetch_add(&interrupt_writes, 1u, __ATOMIC_RELEASE);
    }
    if (CustomChips::changes_collisions(reg, bytes) &&
        amiga_hardware.custom().collisions_wanted()) {
        collide_to_beam();
    }
    // The lines the beam has passed fetch from the pointers as they were:
    // a frame the beam has left is done before a handler at the vertical
    // blank loads the next frame's. They show the colours and the display
    // as they were too: a handler that waits for a line and changes the
    // colours changes that line and the ones after, not one it found
    // passed, whether or not a read of the beam brought the copper to it.
    if (CustomChips::moves_with_the_beam(reg, bytes) ||
        CustomChips::shows_from_the_beam(reg, bytes) ||
        CustomChips::steers_the_copper(reg, bytes) ||
        CustomChips::stops_the_copper(reg, bytes, value)) {
        catch_up_beam();
    }
    if (blit.starts) {
        write_blit_size(ctx, address, bytes, value, size);
    } else {
        static_cast<AmigaHardware*>(ctx)->write(address, bytes, value);
    }
    if (const u32 strobe = CustomChips::copper_strobe(reg, bytes); strobe != 0) {
        jump_copper(strobe);
    }
    if (takes_the_copper(address)) {
        copper_owner = running_task();
        if (reg >= CustomChips::COP1LCH && reg <= CustomChips::COP2LCL) {
            note_copper_list();
        }
        give_back_standard_soon();
        follow_chip_input();
    }
    if (reg == CustomChips::INTENA) {
        interrupt_owner = running_task();
        if (CustomChips::sets_master_enable(reg, bytes, value)) {
            exec.note_master_set();
        }
    }
    if ((reg >= Paula::AUD0LCH && reg <= Paula::kLastRegister) ||
        (reg == CustomChips::DMACON && (value & Paula::kAudioDma) != 0)) {
        audio_owner = running_task();
    }
    const bool audio = moves_audio_requests(reg, bytes, value);
    if (audio && (exec.vector_lines() & CustomChips::kAudioInterrupts) != 0) {
        exec.ask_interrupts();
    }
    // A handler's acknowledge, a new enable or a block: the next request may
    // come sooner than the next tick.
    if (audio || reg == CustomChips::INTENA || reg == CustomChips::INTREQ) {
        wake_owner_for_audio();
    }
    // A write that enables, sets or completes a request: INTREQ's own, a
    // blit's, or a channel's, which is due at once when a word or a block
    // starts.
    if (reg == CustomChips::INTENA || reg == CustomChips::INTREQ ||
        blit.starts || audio) {
        post_program_interrupt();
    }
    // A timer started, a mask or INTENA changed: a handler the CIA
    // resources run may be due sooner than exec's interrupt task waits for.
    // Translated code may write without the lock, so exec is only asked.
    if ((reg == CustomChips::INTENA || (address >= kHardwareStart && address < kCiaEnd)) &&
        cia_resource.has_handlers()) {
        exec.ask_interrupts();
    }
    // The same for the handlers SetIntVector put in place: a request, an
    // enable, a blit or a disk read that starts, whose request comes later.
    if ((reg <= CustomChips::INTREQ && reg + bytes > CustomChips::INTENA) ||
        blit.starts || reg == CustomChips::DSKLEN) {
        if (exec.vector_lines() != 0) {
            exec.ask_interrupts();
        }
    }
}

// The program's handler takes the vertical blank of the frame now: the
// copper that waited at the top of the frame runs on, but no further than
// that line until the handler has had its time, as it is for the handlers
// exec calls. The cap ends at the tick that finds the handler's wait
// stale (end_stale_handler_wait), or at the handler's next read of the
// beam.
void serve_program_vertical_blank(const VideoNow& now) {
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    if (now.frames > vertb_served_frame) {
        vertb_served_frame = now.frames;
    }
    if (now.standard == copper_beam_standard) {
        const u64 from = copper_beam.serve(CustomChips::kVerticalBlank, now.frames);
        if (copper_beam.held() == 0) {
            copper_held_since_us = 0;
        }
        if (from != ~0ull) {
            copper_beam.cap_at(from);
            handler_read_us = copper_beam.capped() ? clock_us() : 0;
        }
    }
    copper_beam_lock.unlock(saved);
}

// The words of a blit the tick runs at most, one the copper started or the
// rows of a processor's past what its write ran (kWriteBlitWords), about
// half a millisecond's work; a blit of 64 by 1024 words takes 16 ticks, and
// a row of the widest big blit fits one. At 1000 ticks a second that is
// more than twice the words the chips' fastest blit, 2 colour clocks a
// word, gets through, so a processor's rows are done before its BBUSY
// time ends unless ticks are lost. The copper waits for the rest, as for a
// blitter that is still busy.
constexpr u32 kBlitWordsPerTick = 4096;

static_assert(kBlitWordsPerTick >= kLargestBigBlit.words,
              "a tick runs at least a row of the widest blit");

// Whether the chip set's picture is shown. A program that owns the machine
// keeps it, with the registers as they are, whether the copper runs or not.
// So does one that stops the copper's DMA for a while with its own list
// still in place, as a demo does between two parts: an Amiga shows what the
// registers say then, not the screens.
bool chipset_wanted() {
    if (copper_frame == nullptr || copper_next == nullptr || copper_window == nullptr) {
        return false;
    }
    return machine_owns_display || program_copper_running() || screens_copper_running() ||
           (chipset_shown && (copper_owner != 0 || view_owner != 0) && program_list_in_place());
}

// Counts a frame that became the one drawn, and when it did.
void note_frame_change(FrameDraw::Change change) {
    if (change.ready) {
        chipset_meter.frame_ready(change.undrawn);
        copper_frame_ready_us = clock_us();
    }
}

void publish_bus_free(const CopperFrame& frame) {
    jit.set_bus_free(bus_free(frame.taken_even + 2u * frame.instructions, frame.lines));
}

// Makes the frame the copper ran the one to draw. A frame drawn as the beam
// passed goes on as a whole one from the row the beam stopped at, or from
// its top in the overscan window it turned out to need.
void finish_copper_frame() {
    finish_static_collisions();
    if (!copper_beam.started()) {
        return;
    }
    copper_beam.finish();
    CopperFrame* const done = copper_next;
    publish_bus_free(*done);
    copper_next = copper_frame;
    copper_frame = done;
    copper_frame_number = copper_beam_frame;
    const DisplayWindow before = display_window(copper_standard, copper_overscan);
    const bool laced_before = copper_laced;
    copper_standard = copper_beam_standard;
    copper_overscan = copper_overscan || needs_overscan(*copper_frame, copper_standard);
    copper_laced = copper_laced || copper_frame->laced;
    const DisplayWindow window = display_window(copper_standard, copper_overscan);
    const u32 rows = window.height * (copper_laced ? 2u : 1u);
    note_frame_change(
        copper_draw.finished(rows, window == before && copper_laced == laced_before));
}

// The copper goes on through its frame up to the beam, a tick's lines at a
// time, so that it reads the list and the registers about when the chip
// would: a program that changes its list at some line of a frame shows the
// change from the next frame on, or later in the same one, as on an Amiga.
// A frame the beam has left is finished and becomes the one to draw.
//
// A copper that waits at a request a handler serves (CopperBeam::held)
// stays there, its frame too, until the handler comes, whether exec calls
// it or the program that owns INTENA takes the line with a handler of its
// own; at a request a handler of the program takes it stays until that
// handler returns. A frame whose vertical blank servers have yet to run
// waits at its start for them. On the chips the processor takes the
// interrupt at once, so the registers its handler changes change the lines
// after the request; here the handler may come a millisecond or more
// later, at times several. One whose handler has not come, or has not
// returned, in three quarters of a frame is not waited for any longer: the
// copper then runs on to the beam, and a handler that comes later still
// finds the lines before it fetched.
// Nor is one that exec cannot call meanwhile, under a task's lasting
// Disable or for a line whose handler left its request. The copper's blits
// have blit_words, what the tick left of the blitter's words.
void run_copper(const VideoNow& now, u32 blit_words) {
    copper_beam.allow_blit_words(blit_words);
    const u64 now_us = clock_us();
    const u16 served = exec.served_vector_lines(now_us);
    const u16 program = program_handled_lines(now_us);
    copper_beam.hold_at_requests(static_cast<u16>(served | program));
    if (copper_beam.held() != 0) {
        const bool vertb_called =
            exec.calls_vertb_servers(now_us) || program_takes_vertical_blank(now_us);
        const u16 callable = static_cast<u16>(
            served | program | (vertb_called ? CustomChips::kVerticalBlank : 0));
        const u64 limit = 3 * 1000000 / (4 * timing_of(copper_beam_standard).vblank_hz);
        if ((copper_beam.held() & callable) != 0 && now_us - copper_held_since_us < limit) {
            return;
        }
        copper_beam.release();
        copper_held_since_us = 0;
        program_handler_level = 0;
    }
    if (now.frames != copper_beam_frame) {
        copper_beam.beam_at(now.frames, now.line);
        finish_copper_frame();
        const u32 chip_bytes =
            machine.mem.ram_size < m68k::kChipBytes ? machine.mem.ram_size : m68k::kChipBytes;
        CustomChips& chips = amiga_hardware.custom();
        copper_beam.honour_field_marks(chips.cop1lc() == graphics.system_copper_list() &&
                                       graphics.made_list(chips.cop2lc()));
        copper_beam.see_blits(&blit_shadow);
        copper_beam.start(CopperMemory{machine.mem.base, chip_bytes}, chips,
                          timing_of(now.standard), *copper_next, now.frames);
        copper_beam_frame = now.frames;
        copper_beam_standard = now.standard;
        jit.set_cpu_clock(cpu_clock_for(now.standard));
        if (now.frames > vertb_served_frame &&
            (exec.calls_vertb_servers(now_us) || program_takes_vertical_blank(now_us))) {
            copper_beam.hold(CustomChips::kVerticalBlank);
        }
    }
    copper_beam.beam_at(now.frames, now.line);
    copper_beam.run_to_line(now.line);
    note_copper_hold();
}

// Shows the registers as they are when no copper list runs, a frame at a
// time: COLOR00 and the planes bitplane DMA fetches.
void run_static_copper(const VideoNow& now) {
    if (now.frames == copper_beam_frame) {
        return;
    }
    finish_copper_frame();
    const u32 chip_bytes =
        machine.mem.ram_size < m68k::kChipBytes ? machine.mem.ram_size : m68k::kChipBytes;
    // A copper that runs here runs the system's list, which loads the
    // sprite pointers every frame.
    if (amiga_hardware.custom().copper_dma_on() && amiga_hardware.custom().cop1lc() != 0) {
        point_sprites_as_system();
    }
    static_copper_frame(CopperMemory{machine.mem.base, chip_bytes}, amiga_hardware.custom(),
                        timing_of(now.standard), *copper_next);
    publish_bus_free(*copper_next);
    CopperFrame* const done = copper_next;
    copper_next = copper_frame;
    copper_frame = done;
    copper_frame_number = now.frames;
    copper_standard = now.standard;
    static_collisions.restart();
    static_frame_live = true;
    copper_overscan = copper_overscan || needs_overscan(*copper_frame, copper_standard);
    copper_laced = copper_laced || copper_frame->laced;
    const DisplayWindow window = display_window(copper_standard, copper_overscan);
    const u32 rows = window.height * (copper_laced ? 2u : 1u);
    note_frame_change(copper_draw.finished(rows, false));
    copper_beam_frame = now.frames;
    copper_beam_standard = now.standard;
    jit.set_cpu_clock(cpu_clock_for(now.standard));
}

// How long a tick draws the chip set's display. The tick takes the
// processor from the program on it, which may wait for one line of the
// beam, 64 us: the less the tick draws, the fewer of those it misses. The
// floor keeps a tick short. A framebuffer in write-combined memory may take
// 400 MB/s alone, 10 ms for a window of a million host pixels: half of a
// PAL frame of 20 ticks, more than they draw at the floor. A tick behind
// the frame's pace therefore goes on to the ceiling, which still leaves the
// program a quarter of each tick and draws 15 ms of a frame.
constexpr DrawPace kChipsetDrawPace{300, 750};

// Draws the window's lines the frame changed, all of them when whole, as
// long as kChipsetDrawPace lets the tick; the rest of a frame the beam has
// just left is drawn unpaced. While the drawing follows the frame the
// copper runs through, those are the rows of its first beam_lines lines,
// which the beam has left, from its top; otherwise the last whole frame's,
// the sweep going on from the row the last tick, or the last frame, stopped
// at.
template <typename Put>
void draw_copper_lines(Put put, bool whole, u32 beam_lines) {
    const DisplayWindow window = display_window(copper_standard, copper_overscan);
    const bool laced = copper_laced;
    const u32 rows_per_line = laced ? 2u : 1u;
    const u32 rows = window.height * rows_per_line;
    if (whole) {
        copper_window->invalidate();
        copper_draw.redraw(rows);
    }
    const bool running = copper_draw.source() == FrameDraw::Source::Running;
    // Lines below beam_lines no processor changes any more, though the
    // copper may be run on over the rest meanwhile.
    const CopperFrame& frame = running ? *copper_next : *copper_frame;
    u32 final_rows = rows;
    u32 due = rows;
    DrawPace pace = kChipsetDrawPace;
    if (running) {
        // A row is due as soon as the beam has left it.
        const u32 past = beam_lines > window.first_line ? beam_lines - window.first_line : 0;
        const u32 lines_left = past < window.height ? past : window.height;
        final_rows = lines_left * rows_per_line;
        due = final_rows;
    } else if (copper_draw.rushing()) {
        pace = DrawPace{0, ~0ull};
    } else {
        // The pace has every row looked at by three quarters of the frame:
        // the rows that changed may all come last in the sweep, after rows
        // that cost little, and the ticks left then catch up at the ceiling.
        const u64 now_us = clock_us();
        const u64 elapsed_us =
            now_us > copper_frame_ready_us ? now_us - copper_frame_ready_us : 0;
        due = rows_due(rows, elapsed_us, 1000000 / kApicTimerHz,
                       750000 / timing_of(copper_standard).vblank_hz);
    }
    // The boot processor's tick alone draws: the row stays off its stack.
    static u32 pixels[kMaxWindowColumns];
    const u64 from = __builtin_ia32_rdtsc();
    u32 row = 0;
    while (keeps_drawing(clock_ticks_to_us(__builtin_ia32_rdtsc() - from), copper_draw.looked(),
                         due, pace) &&
           copper_draw.next(final_rows, row)) {
        const u32 line_at = window.first_line + (laced ? row / 2 : row);
        const u32 field = laced ? row % 2 : 0;
        const CopperLine& line = frame.line[line_at];
        const BitplaneLine& planes = frame.field_planes(line_at, field);
        const SpriteLine& sprites = frame.sprites[line_at];
        if (copper_window->changed(row, line, planes, sprites)) {
            window_row(line, planes, window, pixels, sprites);
            chipset_meter.row_drawn(put(row, pixels));
        }
    }
}

// The video standard BEAMCON0's PAL bit picks while a program has the
// copper, as on an ECS Agnus. The system's display keeps the bit at the
// standard it runs at, as graphics.library does, so that a program that
// leaves BEAMCON0 alone keeps that standard; it changes the bit only when
// its standard changes, so a program's own value stands until then. The
// system's standard comes back with its display. Exec and graphics keep
// theirs throughout: the program changed the chips, not the system.
//
// The tick alone changes these; a program that gives the copper back reads
// them, to give the system's standard back at once (give_back_standard_soon).
// beamcon_standard is the standard whose bit the system last wrote, PAL's as
// the chips of this PAL machine reset. window_took_pal says the program's
// display window, not BEAMCON0's bit, picked PAL. Under the OCS chips there is no BEAMCON0,
// and only a display window can pick PAL.
constinit bool standard_taken = false;
constinit bool window_took_pal = false;
constinit VideoStandard system_standard = VideoStandard::Pal;
constinit VideoStandard beamcon_standard = VideoStandard::Pal;

void write_beamcon_standard(VideoStandard standard) {
    beamcon_standard = standard;
    CustomChips& chips = amiga_hardware.custom();
    const u16 others = chips.beamcon0() & static_cast<u16>(~CustomChips::kBeamconPal);
    chips.write_word(CustomChips::BEAMCON0,
                     standard == VideoStandard::Pal ? others | CustomChips::kBeamconPal : others);
}

// Changes the standard, telling the wait loops that the beam reads it that
// it did.
bool select_standard(VideoStandard standard) {
    const VideoStandard before = g_video_timing.standard();
    if (!g_video_timing.try_select(standard)) {
        return false;
    }
    if (g_video_timing.standard() != before) {
        jit.hardware_changed();
    }
    return true;
}

// The program pointed the copper back at the system's list, or turned it
// off: the system's standard comes back at once, so that a screen it opens
// next is of that standard. The tick finishes the change, and makes it when
// this cannot.
void give_back_standard_soon() {
    if (__atomic_load_n(&standard_taken, __ATOMIC_ACQUIRE) && !chipset_wanted()) {
        (void)select_standard(system_standard);
    }
}

void follow_system_standard() {
    if (standard_taken) {
        if (!select_standard(system_standard)) {
            return;
        }
        __atomic_store_n(&standard_taken, false, __ATOMIC_RELEASE);
        window_took_pal = false;
        monitor_log("display: system video standard back");
    }
    // An original Agnus has no BEAMCON0 to keep in step.
    if (!amiga_hardware.custom().has_beamcon0()) {
        return;
    }
    const VideoStandard standard = g_video_timing.standard();
    const bool pal = (amiga_hardware.custom().beamcon0() & CustomChips::kBeamconPal) != 0;
    if (beamcon_standard != standard || pal != (standard == VideoStandard::Pal)) {
        write_beamcon_standard(standard);
    }
}

// The system's standard may have changed in the tick before the program
// took the copper, or since: a bit the program left as the system wrote it
// follows the system's standard, and only one it changed picks its own.
// A display window that stops below the NTSC frame picks PAL too, on a
// machine an NTSC screen made NTSC.
void follow_program_standard() {
    CustomChips& chips = amiga_hardware.custom();
    const bool beamcon = chips.has_beamcon0();
    const bool pal = beamcon && (chips.beamcon0() & CustomChips::kBeamconPal) != 0;
    const VideoStandard standard = g_video_timing.standard();
    // The program changed the bit from what the system wrote, or picked a
    // standard with it before.
    const bool bit_changed = beamcon &&
        (pal != (beamcon_standard == VideoStandard::Pal) ||
         (standard_taken && !window_took_pal));
    const WindowStep window = program_window_step(chips.window_edges().stop_line, bit_changed,
                                                  window_took_pal, standard);
    if (window == WindowStep::Keep) {
        return;
    }
    if (window == WindowStep::PickPal) {
        if (!standard_taken) {
            system_standard = standard;
        }
        if (select_standard(VideoStandard::Pal)) {
            __atomic_store_n(&standard_taken, true, __ATOMIC_RELEASE);
            window_took_pal = true;
            monitor_log("display: program's window picked PAL");
        }
        return;
    }
    window_took_pal = false;
    // Without BEAMCON0 a program cannot pick a standard.
    if (!beamcon) {
        return;
    }
    const VideoStandard wanted = pal ? VideoStandard::Pal : VideoStandard::Ntsc;
    const StandardStep step = program_standard_step(pal, beamcon_standard, standard_taken,
                                                    standard);
    if (step == StandardStep::FollowSystem) {
        write_beamcon_standard(standard);
        return;
    }
    if (step == StandardStep::Keep) {
        return;
    }
    if (!standard_taken) {
        system_standard = standard;
    }
    if (select_standard(wanted)) {
        __atomic_store_n(&standard_taken, true, __ATOMIC_RELEASE);
        monitor_log(wanted == VideoStandard::Pal ? "display: program picked PAL"
                                                 : "display: program picked NTSC");
    }
}

// The task of the program the chip set's picture is shown for: the one that
// took the copper or shows its View, else a boot block's, which owns the
// machine.
u32 display_task() {
    const u32 copper = copper_owner != 0 ? copper_owner : view_owner;
    return copper != 0 ? copper : machine_owns_display ? exec.machine_owner() : 0;
}

// The boot processor's tick draws the chip set's picture, for up to most of
// a millisecond (kChipsetDrawPace), and a program that runs on that
// processor and waits for a line of the beam may miss the line and wait a
// whole frame. While other processors run tasks too, the program that
// holds the display, task, runs on one of those: exec moves it at its next
// block, even one that never waits. One that holds Forbid or Disable, as
// most demos do for good, moves once another processor is idle, and keeps
// every other task out on the way. Other tasks still run on the boot
// processor. With task 0 it is placed as any other again. While its
// own copper list runs, as servers says, exec's interrupt and vertical
// blank tasks keep off the boot processor too: a handler there that polls
// the beam for a line would lose its processor to the tick for most of
// each millisecond.
void place_display_task(u32 task, bool servers) {
    if (!exec.multiprocessor() || task_cores_count() < 2 || exec.one_core()) {
        return;
    }
    exec.keep_off_first_core(task);
    exec.keep_servers_off_first_core(servers);
    if (task != 0 && core_running(task) == 0) {
        jit.request_resched(0);
    }
}

constexpr u64 kChipsetSpanUs = 1000000;
constexpr u64 kNoteMargin = 4;
constexpr u32 kNoteFontSize = 8;
constexpr u32 kNotePitch = 10;
constexpr u32 kNoteColour = 0xC0C0C0;

// A line of text on its own black ground, width pixels from left.
void put_note_line(Framebuffer& fb, u64 left, u64 top, u64 width, const char* text, u32 scale) {
    fb.fill_rect(left, top, width, u64{kNotePitch} * scale, 0x000000);
    fb.draw_text(static_cast<u32>(left + kNoteMargin), static_cast<u32>(top), text, kNoteColour,
                 scale);
}

// The columns of chip set and sound figures in the black border right of the
// picture, the sound figures a blank line below the chip set's.
void put_note_beside(Framebuffer& fb, u64 left, u64 width, const ChipsetFigures& figures) {
    if (width <= 2 * kNoteMargin) {
        return;
    }
    const u64 room = width - 2 * kNoteMargin;
    const u32 scale = room >= u64{kChipsetNoteWide} * kNoteFontSize * 2 ? 2 : 1;
    const u32 columns = static_cast<u32>(room / (kNoteFontSize * scale));
    const auto put = [&](u32 index, const char* text) {
        const u64 top = (1 + index * kNotePitch) * scale;
        if (top + kNotePitch * scale > fb.height()) {
            return;
        }
        char shown[kChipsetNoteWide + 1];
        u32 length = 0;
        for (; length < columns && length < kChipsetNoteWide && text[length] != '\0'; ++length) {
            shown[length] = text[length];
        }
        shown[length] = '\0';
        put_note_line(fb, left, top, width, shown, scale);
    };
    const u32 chipset_lines = chipset_note_lines(figures, columns, put);
    if (audio_figures_known) {
        audio_note_lines(audio_figures, columns, [&](u32 index, const char* text) {
            put(chipset_lines + 1 + index, text);
        });
    }
}

// The two lines of chip set figures, and the sound figures' line where there
// is room for a third, in the black border under the picture.
void put_note_below(Framebuffer& fb, u64 top, const ChipsetFigures& figures) {
    constexpr u64 kHeight = 2 * kNotePitch;
    if (top + kHeight > fb.height() ||
        fb.width() < u64{kChipsetDetailColumns} * kNoteFontSize + 2 * kNoteMargin) {
        return;
    }
    char first[kChipsetDetailColumns + 1];
    char second[kChipsetDetailColumns + 1];
    format_chipset_detail(figures, first, second);
    put_note_line(fb, 0, top, fb.width(), first, 1);
    put_note_line(fb, 0, top + kNotePitch, fb.width(), second, 1);
    if (audio_figures_known && top + 3 * kNotePitch <= fb.height()) {
        char line[kAudioDetailColumns + 1];
        format_audio_detail(audio_figures, line);
        put_note_line(fb, 0, top + 2 * kNotePitch, fb.width(), line, 1);
    }
}

// The chip set and sound figures in the black border right of the chip set's
// picture, or under it where that is too narrow, or with none the border blank
// again. A picture that fills the framebuffer leaves them to the system
// monitor. False when the display could not be drawn on, to be tried again.
bool draw_chipset_note(const ChipsetFigures* figures) {
    return amiga_display.chipset_border_if_idle([figures](Framebuffer& fb, const Fit& picture) {
        const u64 right = u64{picture.x} + picture.width;
        const u64 below = u64{picture.y} + picture.height;
        const u64 beside = right < fb.width() ? fb.width() - right : 0;
        if (figures == nullptr) {
            fb.fill_rect(right, 0, beside, fb.height(), 0x000000);
            fb.fill_rect(0, below, fb.width(), fb.height(), 0x000000);
        } else if (beside >= kChipsetNoteNarrow * kNoteFontSize + 2 * kNoteMargin) {
            put_note_beside(fb, right, beside, *figures);
        } else {
            put_note_below(fb, below, *figures);
        }
    });
}

}

constinit bool chipset_shown = false;
constinit ChipsetMeter chipset_meter{};
constinit ChipsetFigures chipset_figures{};
constinit bool chipset_figures_known = false;
constinit VideoStandard copper_beam_standard = VideoStandard::Pal;
constinit bool machine_owns_display = false;
constinit bool pacing_on = false;
constinit volatile u32 copper_owner = 0;
constinit volatile u32 interrupt_owner = 0;
constinit u32 system_level2_vector = 0;
constinit u32 system_level3_vector = 0;
// The value of GfxBase's LOFlist the display last followed, shared by the
// tick and the processors that load Views, and the video frame the tick
// last looked in.
constinit u32 loflist_seen = 0;
constinit u64 loflist_frame = ~0ull;

void keep_system_vectors() {
    native::Bus bus(machine);
    system_level2_vector = bus.r32(kLevel2Vector);
    system_level3_vector = bus.r32(kLevel3Vector);
    system_level4_vector = bus.r32(kLevel4Vector);
    system_level6_vector = bus.r32(kLevel6Vector);
}

// LOFlist now names list, or the system's end for 0. What a program on
// another processor wrote there since is for follow_loflist to find, so
// LOFlist is not read here.
void view_loaded(void*, u32 list) {
    if (list == 0 && graphics.system_view_list() == 0) {
        return;
    }
    view_owner = list != 0 ? running_task() : 0;
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    loflist_seen = list != 0 ? list : graphics.system_view_list();
    const u32 view = list != 0 ? list : graphics.system_cop2_list();
    if (amiga_hardware.custom().cop2lc() != view) {
        point_copper_locked(CustomChips::COP2LCH, view);
    }
    copper_beam_lock.unlock(saved);
    // The tick may have moved COP2LC there already.
    give_back_standard_soon();
    follow_chip_input();
}

// Reads GfxBase's LOFlist once a frame while the system's list is at
// COP1LC and follows a program's list into COP2LC, and the system's end
// back to the screens' list. A program may also give the display back by
// writing the end it read in LOFlist to COP2LC itself. The copper's lock
// keeps COP2LC from going back to a list view_loaded has just replaced.
void follow_loflist() {
    const u32 system = graphics.system_copper_list();
    if (system == 0 || machine_owns_display) {
        return;
    }
    CustomChips& chips = amiga_hardware.custom();
    if (chips.cop1lc() != system) {
        return;
    }
    VideoNow now{};
    if (!g_video_timing.try_at(clock_us(), now) || now.frames == loflist_frame) {
        return;
    }
    loflist_frame = now.frames;
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    u32 lof = 0;
    (void)machine.mem.read32(graphics.graphics_base() + kGbLOFlist, lof);
    const u32 list = graphics.list_named_by(lof);
    if (list != 0 && (lof != loflist_seen || chips.cop2lc() == graphics.system_view_list())) {
        loflist_seen = lof;
        if (chips.cop2lc() != list) {
            point_copper_locked(CustomChips::COP2LCH, list);
        }
    }
    copper_beam_lock.unlock(saved);
}

bool blit_rows_left(void*) {
    return amiga_hardware.custom().processor_blit_running();
}

void start_system_copper() {
    constexpr u16 kBitplaneDma = 0x0100;
    constexpr u16 kBlitterDma = 0x0040;
    constexpr u16 kSystemDma = CustomChips::kSetClear | CustomChips::kDmaEnable |
                               CustomChips::kCopperDma | kBitplaneDma | kBlitterDma |
                               CustomChips::kSpriteDma;
    point_copper_at_system();
    point_sprites_as_system();
    amiga_hardware.custom().write_word(CustomChips::DMACON, kSystemDma);
}

void make_chipset_frames() {
    copper_frame = new (std::nothrow) CopperFrame{};
    copper_next = new (std::nothrow) CopperFrame{};
    copper_window = new (std::nothrow) WindowTracker{};
    blit_shadow.set_buffer(new (std::nothrow) u16[kBlitShadowWords], kBlitShadowWords,
                           new (std::nothrow) BlitShadow::Blit[kBlitShadowBlits],
                           kBlitShadowBlits);
}

void apply_max_speed(bool max_speed) {
    const bool paced = !max_speed;
    if (__atomic_exchange_n(&pacing_on, paced, __ATOMIC_SEQ_CST) == paced) {
        return;
    }
    __atomic_store_n(&last_paced_program, 0u, __ATOMIC_RELAXED);
    g_machine_choice.set_running_max_speed(max_speed);
    jit.pacing_changed();
}

CiaResource::Host cia_host() {
    return CiaResource::Host{&cia_host_read, &cia_host_write, &cia_host_due_us, nullptr};
}

Exec::ChipLines chip_lines() {
    return Exec::ChipLines{&chip_line_requests, &chip_lines_due_us, &enter_chip_lines,
                           &chip_line_writes,   nullptr,            &chip_lines_serving,
                           &chip_lines_enable,  &chip_lines_clear};
}

bool pace_running_task(void*) {
    if (!__atomic_load_n(&pacing_on, __ATOMIC_RELAXED)) {
        return false;
    }
    if (machine_owns_display) {
        const u32 owner = exec.machine_owner();
        note_paced(owner, owner);
        return true;
    }
    const u32 task = running_task();
    if (task == 0) {
        return false;
    }
    const u32 copper = copper_owner;
    const u32 interrupts = interrupt_owner;
    const u32 program = exec.program_of(task);
    const bool paced =
        program == 0 ? task == copper || task == interrupts
                     : (copper != 0 && exec.program_of(copper) == program) ||
                           (interrupts != 0 && exec.program_of(interrupts) == program);
    if (paced) {
        note_paced(program != 0 ? program : task, task);
    }
    return paced;
}

// At maximum speed: whether the running task's code in fast memory waits for
// the chip bus where it reaches chip memory. A demo may measure how long its
// drawing takes and divide the work between the processor and the blitter by
// it, and counts on chip memory being slow on every Amiga. Only for programs
// that have taken the display over: any other gets the speed of the PC.
bool chip_data_of_running_task(void*) {
    return has_the_display(running_list_owner());
}

// Tells the program that owns INTENA that the hardware asks for an
// interrupt, so that it takes it between two blocks instead of at the next
// tick. Safe with no lock held, as translated code and the tick call it: it
// reads the chips, the video timing and the scheduler without taking a lock
// and only posts the translator's event.
void post_program_interrupt() {
    post_vector_interrupt();
    const u32 owner = interrupt_owner;
    if (owner == 0) {
        return;
    }
    u32 core = 0;
    if (!task_cores_self(core) || running_task() != owner) {
        const i32 at = core_running(owner);
        if (at < 0) {
            return;
        }
        core = static_cast<u32>(at);
    }
    VideoNow now{};
    if (!g_video_timing.try_at(clock_us(), now) ||
        amiga_hardware.interrupt_requests(now) == 0) {
        return;
    }
    jit.raise_interrupt(core);
}

m68k::HardwareHooks hardware_hooks() {
    m68k::HardwareHooks hooks{&hardware_read, &hardware_write, &amiga_hardware, kHardwareStart,
                              kHardwareEnd};
    hooks.steady_while = &hardware_steady_while;
    hooks.is_interrupt_enables = &hardware_is_interrupt_enables;
    hooks.quiet_until = &hardware_quiet_until;
    hooks.interrupt_due = &hardware_interrupt_due;
    hooks.write_lost = &hardware_write_lost;
    return hooks;
}

void raise_program_interrupt() {
    const u32 owner = interrupt_owner;
    u32 core = 0;
    VideoNow now{};
    if (owner == 0 || !task_cores_self(core) || running_task() != owner ||
        !g_video_timing.try_at(clock_us(), now)) {
        return;
    }
    if (amiga_hardware.interrupt_requests(now) != 0) {
        jit.raise_interrupt(core);
    }
    wake_for_audio(now);
}

void take_program_interrupt(void*) {
    const u32 owner = interrupt_owner;
    if (owner == 0 || running_task() != owner || exec.this_task() != owner) {
        return;
    }
    if (const u32 handler_level = program_handler_level; handler_level != 0) {
        // The handler's mask is back below its level once its RTE has run.
        if (program_interrupt_mask() < handler_level) {
            const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
            if (program_handler_level == handler_level) {
                copper_beam.release();
                copper_held_since_us = 0;
                program_handler_level = 0;
            }
            copper_beam_lock.unlock(saved);
        } else {
            // Still in the handler: the hook runs again to see it return.
            u32 core = 0;
            if (task_cores_self(core)) {
                jit.raise_interrupt(core);
            }
        }
    }
    const VideoNow now = g_video_timing.at(clock_us());
    const u16 requests = amiga_hardware.interrupt_requests(now);
    if (requests == 0) {
        return;
    }
    const u32 mask = program_interrupt_mask();
    if (vertical_blank_waits(now, requests, mask)) {
        return;
    }
    for (u32 level = CustomChips::highest_interrupt_level(requests, mask); level >= 1;
         --level) {
        if (level <= mask || (requests & CustomChips::level_requests(level)) == 0) {
            continue;
        }
        if (exec.enter_interrupt(level)) {
            jit.set_lead_aside(mask);
            if (level == 3 && (requests & CustomChips::kVerticalBlank) != 0) {
                amiga_hardware.custom().take_vertical_blank(now.frames);
                serve_program_vertical_blank(now);
            }
            if (level == 3) {
                // The handler sees the blit's request it was entered for.
                amiga_hardware.custom().poll_blit(now.now_us);
            }
            if (level == 4) {
                // The handler sees the requests of the blocks that started.
                amiga_hardware.custom().poll_audio(now.now_us);
            }
            bool waiting = false;
            const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
            if ((CustomChips::level_requests(level) & copper_beam.held()) != 0) {
                program_handler_level = level;
                waiting = true;
            }
            copper_beam_lock.unlock(saved);
            if (waiting) {
                // The hook runs again at the handler's end, to let the
                // copper go on.
                u32 core = 0;
                if (task_cores_self(core)) {
                    jit.raise_interrupt(core);
                }
            }
            return;
        }
    }
}

void give_back_interrupts_of(u32 task) {
    if (task == 0) {
        return;
    }
    cia_resource.give_back_of(task);
    exec.give_back_vectors_of(task);
    if (task == interrupt_owner) {
        interrupt_owner = 0;
        const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
        program_handler_level = 0;
        copper_beam_lock.unlock(saved);
        amiga_hardware.give_back_interrupts(system_intena);
        native::Bus bus(machine);
        bus.w32(kLevel2Vector, system_level2_vector);
        bus.w32(kLevel3Vector, system_level3_vector);
        bus.w32(kLevel4Vector, system_level4_vector);
        bus.w32(kLevel6Vector, system_level6_vector);
        log_line("interrupts: given back for an ended program");
    }
    // Not while another program holds the interrupts: the autovectors in
    // the table are its own.
    if (interrupt_owner == 0 && exec.task_ends_program(task)) {
        (void)install_system_vectors(machine.mem, jit.cpu_model());
    }
    follow_chip_input();
}

void give_back_audio_of(u32 task) {
    if (task == 0 || task != audio_owner) {
        return;
    }
    audio_owner = 0;
    CustomChips& chips = amiga_hardware.custom();
    if ((chips.dmacon() & Paula::kAudioDma) != 0) {
        chips.write_word(CustomChips::DMACON, Paula::kAudioDma);
        log_line("audio: channels stopped for an ended program");
    }
}

void give_back_copper_of(u32 task) {
    if (task == 0 || (task != copper_owner && task != view_owner)) {
        return;
    }
    if (task == copper_owner) {
        copper_owner = 0;
        __atomic_store_n(&copper_list_owner, 0ull, __ATOMIC_RELAXED);
        __atomic_store_n(&last_losing_program, 0ull, __ATOMIC_RELAXED);
    }
    if (task == view_owner) {
        view_owner = 0;
    }
    CustomChips& chips = amiga_hardware.custom();
    if (graphics.system_copper_list() == 0) {
        return;
    }
    const bool held = chips.cop1lc() != graphics.system_copper_list() ||
                      chips.cop2lc() != graphics.system_cop2_list();
    // A list left in LOFlist would take the copper again.
    if (graphics.program_view_shown() || (held && graphics.program_list_shown())) {
        graphics.show_system_view();
    }
    if (held) {
        point_copper_at_system();
        log_line("display: copper given back for an ended program");
    }
    follow_chip_input();
    intuition.redraw_workbench_screen();
}

u32 cpu_clock_for(VideoStandard standard) {
    if (const u32 own = m68k::own_clock(jit.cpu_model()); own != 0) {
        return own;
    }
    return timing_of(standard).colour_clock_hz *
           (jit.cpu_model() == m68k::CpuModel::M68000 ? 2u : 4u);
}

// Whether the copper has a program's list to run: in COP1LC, or in COP2LC,
// which the system's list jumps to.
bool program_list_in_place() {
    CustomChips& chips = amiga_hardware.custom();
    const u32 list = chips.cop1lc();
    if (list == 0) {
        return false;
    }
    return list != graphics.system_copper_list() ||
           (chips.cop2lc() != 0 && chips.cop2lc() != graphics.system_cop2_list());
}

bool program_copper_running() {
    return amiga_hardware.custom().copper_dma_on() && program_list_in_place();
}

bool screens_copper_running() {
    CustomChips& chips = amiga_hardware.custom();
    const u32 list = graphics.system_cop2_list();
    // An adapter still in the larger mode of a deep screen has no back
    // buffer for the pointer: the screens show without the chip set until
    // it is back in its own.
    return amiga_display.backs_framebuffer() && list != 0 && list != graphics.system_view_list() && chips.cop2lc() == list &&
           !program_list_in_place() && view_owner == 0 && !machine_owns_display;
}

void chipset_tick() {
    follow_loflist();
    // The pointer shows over the screens' picture alone.
    amiga_display.set_chipset_pointer(screens_copper_running());
    // A processor holds the copper's lock only to bring the copper up to
    // the beam, with its interrupts off.
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    // The blitter runs on a tick's words at a time, whatever the copper
    // does: a blit the copper started, or the rows of a processor's left
    // after its write, still ends, as on the chips. The copper has what is
    // left of the words for the blits it starts.
    u32 blit_words = kBlitWordsPerTick;
    (void)amiga_hardware.custom().run_blit(blit_words);
    if (!chipset_wanted()) {
        if (chipset_shown && amiga_display.end_chipset_if_idle()) {
            chipset_shown = false;
            put_sprites_away();
            put_modes_away();
            display.palette_dirty = true;
            monitor_log("display: front screen back");
        }
        if (!chipset_shown) {
            copper_frame_number = ~0ull;
            // Hombre's own screens take no DMA in the model, so the bus is whole.
            jit.set_bus_free(m68k::kBusFreeOne);
            copper_draw.reset();
            static_frame_live = false;
            // A program that reads CLXDAT has the collisions looked for until
            // its chip set display ends.
            amiga_hardware.custom().stop_collisions();
            copper_beam = CopperBeam{};
            copper_held_since_us = 0;
            end_beam_lag();
            blit_shadow.clear();
            copper_beam_frame = ~0ull;
            // A program that goes back and forth between its View and a
            // screen has them in the same place each time.
            copper_overscan = copper_overscan && display.mode_as_view;
            copper_laced = copper_laced && display.mode_as_view;
        }
        copper_beam_lock.unlock(saved);
        place_display_task(0, false);
        follow_system_standard();
        // A blit that ends asks for level 3.
        post_program_interrupt();
        return;
    }
    const bool program_beam = program_copper_running();
    const bool screens_beam = screens_copper_running();
    if (screens_beam) {
        follow_system_standard();
    } else {
        follow_program_standard();
    }
    if (copper_frame_number == ~0ull) {
        // The picture begins: a window kept from another program's View is
        // not this one's.
        const u32 program = exec.program_of(display_task());
        copper_overscan = copper_overscan && program == copper_overscan_program;
        copper_laced = copper_laced && program == copper_overscan_program;
        copper_overscan_program = program;
    }
    // A lag whose handlers never told of their return, ended or removed on
    // the way, lasts a frame at most.
    if (beam_lag_since_us != 0 && clock_us() - beam_lag_since_us >= kBeamLagLimitUs) {
        end_beam_lag();
    }
    end_stale_handler_wait(clock_us());
    VideoNow now{};
    if (!g_video_timing.try_at(processor_beam_us(), now)) {
        copper_beam_lock.unlock(saved);
        return;
    }
    const u64 copper_from = __builtin_ia32_rdtsc();
    const bool beam = program_beam || screens_beam;
    if (beam) {
        run_copper(now, blit_words);
    } else {
        run_static_copper(now);
    }
    // Read under the lock: another processor may run the copper on, but only
    // over later lines. A copper stopped in the middle of its frame leaves
    // the lines it ran final until the frame ends.
    const bool beam_frame = copper_beam.started() && copper_beam_standard == copper_standard;
    const u32 beam_lines = beam_frame ? copper_beam.lines_done() : 0;
    chipset_meter.copper_took(__builtin_ia32_rdtsc() - copper_from);
    copper_beam_lock.unlock(saved);
    // A list that wrote INTREQ reaches the program now, not a tick later.
    post_program_interrupt();
    if (screens_beam) {
        place_display_task(0, false);
    } else {
        place_display_task(display_task(), beam);
    }
    if (copper_frame_number == ~0ull) {
        return;
    }
    const DisplayWindow window = display_window(copper_standard, copper_overscan);
    const u32 rows_per_line = copper_laced ? 2u : 1u;
    const u32 rows = window.height * rows_per_line;
    // A normal display lies in the middle of the picture, as on a monitor,
    // whichever window shows it.
    const DisplayWindow normal = display_window(copper_standard);
    const WindowFrame frame =
        centred_frame(window.left, window.width, window.first_line, window.height, normal.left,
                      normal.width, normal.first_line, normal.height);
    const auto draw_step = [&window, &frame, screens_beam, rows_per_line](u32 beam_lines) {
        if (screens_beam && amiga_display.planes_held()) {
            copper_draw.reset();
            return;
        }
        const bool drawn_before = copper_draw.drawn();
        const u64 draw_from = __builtin_ia32_rdtsc();
        const bool drew = amiga_display.draw_chipset_if_idle(
            window.columns(), window.height, window.width, frame,
            [beam_lines](auto put, bool whole) { draw_copper_lines(put, whole, beam_lines); },
            rows_per_line);
        if (screens_beam && amiga_display.planes_held()) {
            copper_draw.reset();
            return;
        }
        if (copper_draw.take_complete()) {
            const u64 present_from = __builtin_ia32_rdtsc();
            const u64 presented = amiga_display.present_chipset_if_idle();
            chipset_meter.present_took(__builtin_ia32_rdtsc() - present_from);
            chipset_meter.pixels_presented(presented);
        }
        chipset_meter.draw_took(__builtin_ia32_rdtsc() - draw_from);
        if (amiga_display.take_unbuffered_note()) {
            monitor_log("display: no back buffer, rows drawn as they come");
        }
        if (!drawn_before && copper_draw.drawn()) {
            chipset_meter.frame_drawn();
        }
        if (drew && !chipset_shown) {
            chipset_shown = true;
            monitor_log("display: chip set shown");
        }
    };
    if (copper_draw.rushing() || copper_draw.complete()) {
        draw_step(beam_lines);
    }
    if (beam && beam_frame) {
        note_frame_change(copper_draw.follow(rows));
    }
    if (copper_draw.drawn()) {
        return;
    }
    draw_step(beam_lines);
}

void report_chipset() {
    static i32 halt_core = -1;
    static u64 halt_us_seen = 0;
    if (!chipset_shown) {
        chipset_span_start_us = 0;
        chipset_figures_known = false;
        chipset_note_shown = false;
        chipset_core = -1;
        halt_core = -1;
        halt_us_seen = 0;
        return;
    }
    const u32 owner = copper_owner != 0 ? copper_owner
                      : view_owner != 0 ? view_owner
                                        : interrupt_owner;
    const i32 core = owner != 0 ? core_running(owner) : -1;
    if (core >= 0) {
        chipset_core = core;
    }
    chipset_span_covered = chipset_span_covered || amiga_display.covered();
    const u64 now = clock_us();
    const bool first = chipset_span_start_us == 0;
    bool ended = false;
    if (first || now - chipset_span_start_us >= kChipsetSpanUs) {
        const u64 span_us = now - chipset_span_start_us;
        CustomChips& chips = amiga_hardware.custom();
        chipset_meter.cache_totals(jit.flush_count(), jit.cache_clear_count(),
                                   jit.dropped_block_count());
        ChipsetFigures figures =
            chipset_meter.take(span_us, chips.run_blit_words(),
                               chips.run_blit_ticks(), &clock_ticks_to_us);
        chipset_span_start_us = now;
        const u64 halted_us =
            chipset_core >= 0 ? task_cores_halted_us(static_cast<u32>(chipset_core)) : 0;
        u32 halt_percent = 0;
        if (!first && chipset_core >= 0 && chipset_core == halt_core) {
            const u64 halted_delta = halted_us - halt_us_seen;
            halt_percent = span_us == 0 ? 0 : static_cast<u32>(halted_delta * 100 / span_us);
            if (halt_percent > 100) {
                halt_percent = 100;
            }
        }
        halt_core = chipset_core;
        halt_us_seen = halted_us;
        // What was counted before the display was shown is no whole span.
        if (!first && !chipset_span_covered) {
            const DisplayWindow window = display_window(copper_standard, copper_overscan);
            figures.core = chipset_core;
            figures.halt_percent = halt_percent;
            figures.width = window.width;
            figures.height = window.height;
            for (u32 row = 0; row < window.height && !figures.hires; ++row) {
                const BitplaneLine& planes = copper_frame->bitplanes[window.first_line + row];
                figures.hires = planes.planes != 0 && (planes.hires || planes.shres);
            }
            chipset_figures = figures;
            chipset_figures_known = true;
            ended = true;
            char line[kChipsetLineBytes];
            format_chipset_line(figures, line, sizeof line);
            monitor_log(line);
        }
        chipset_span_covered = false;
    }
    const bool wanted = monitor_chipset_figures_wanted();
    if (wanted && chipset_figures_known && (ended || !chipset_note_shown)) {
        chipset_note_shown = draw_chipset_note(&chipset_figures) || chipset_note_shown;
    } else if (!wanted && chipset_note_shown) {
        chipset_note_shown = !draw_chipset_note(nullptr);
    }
}

void run_blitter_without_display() {
    if (!amiga_hardware.custom().blitter_busy()) {
        return;
    }
    const u64 saved = copper_beam_lock.lock(this_cpu().cpu_id);
    u32 blit_words = kBlitWordsPerTick;
    (void)amiga_hardware.custom().run_blit(blit_words);
    copper_beam_lock.unlock(saved);
    post_program_interrupt();
}

}

using namespace amiga;

void m68k_interrupt_took(u64 ticks) {
    chipset_meter.interrupt_took(ticks);
}

void m68k_beam_wake_late(u64 us) {
    chipset_meter.wake_late(us);
}

bool m68k_display_taken() {
    return __atomic_load_n(&chipset_shown, __ATOMIC_RELAXED) ||
           program_copper_running();
}

}
