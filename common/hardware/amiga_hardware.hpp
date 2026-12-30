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

#include "../stick_bits.hpp"
#include "../types.hpp"

#include "../address_map.hpp"
#include "cia.hpp"
#include "custom_chips.hpp"
#include "video_timing.hpp"

// The hardware in the guest address range. After init() read() and write()
// may be called from any processor: each samples the clock and the video
// timing once, and the chips below keep their state in atomics.

namespace hombre {

class AmigaHardware {
public:
    using ClockFn = u64 (*)(void* ctx);
    using ChangeFn = void (*)(void* ctx);

    void init(const VideoTiming& timing, ClockFn clock, void* ctx);
    // Called after a change to what steady_while answers from, that does not
    // come by time: see below. Any processor may cause one.
    void set_change_hook(ChangeFn fn, void* ctx);
    // The chip memory the blitter works on and the disk DMA writes to, from
    // address 0.
    void set_chip_memory(u8* base, u32 size);
    // Told of what the disk DMA writes into chip memory.
    void set_written_hook(CustomChips::WrittenFn written, void* ctx) {
        custom_.set_written_hook(written, ctx);
    }
    // The ADF image in a floppy drive, read-only, for the drive model.
    void set_floppy_image(u32 drive, const u8* image, u32 bytes);
    // Turns the disks of the drives at turbo speed, or at the speed of a real
    // drive: the words pass the head, the index comes and DSKBLK follows in
    // a revolution of the one length.
    void set_floppy_turbo(bool turbo);
    // Lets disk DMA write the image in a drive; null protects it again.
    void set_floppy_writable(u32 drive, u8* image);
    void set_floppy_written_hook(FloppyWritten hook, void* ctx);
    void floppy_written(u32 drive) { custom_.floppies().image_written(drive); }
    // The bytes the ROM range, from kRomStart to the end of the hardware's,
    // shows. Called once, after init(), before any other processor reads.
    void set_rom(const u8* image);
    u32 read(u32 addr, u32 size);
    // read as at the moment now_us on the clock: a processor whose read
    // was held up reads the beam registers as they were when it read.
    u32 read_at(u32 addr, u32 size, u64 now_us);
    void write(u32 addr, u32 size, u32 value);

    // The registers as the copper and the display see them.
    CustomChips& custom() { return custom_; }
    Cia& cia_a() { return cia_a_; }
    Cia& cia_b() { return cia_b_; }

    // The left button of the mouse in port 1, which CIA-A port A shows.
    void set_left_button(bool pressed);
    // The right button of the mouse in port 1, which POTGOR shows.
    void set_right_button(bool pressed);
    // The keyboard, the mouse and a stick in port 1 reach the chips while a
    // program has them: until then JOY0DAT reads zero and keyboard_key and
    // move_mouse do nothing. The joystick in port 2 always reaches them. A
    // link's switches for port 1 are kept until the next call once a program
    // has the chips' input.
    void set_chip_input(bool enabled);
    // Whether the program that has the chips has read JOY1DAT, the joystick
    // in port 2, since it got them.
    bool joystick_read() { return joystick_read_.load() != 0; }
    // A raw Amiga key code, the key-up bit included, as the keyboard sends it.
    void keyboard_key(u8 code);
    // The mouse in port 1 moves.
    void move_mouse(i32 dx, i32 dy);
    // The switches of the joystick in port 2.
    void set_joystick(bool up, bool down, bool left, bool right);
    // The fire button of the joystick in port 2, which CIA-A port A bit 7
    // shows low while held.
    void set_joystick_fire(bool pressed);
    // The switches of the stick a link plugs into port 1 or port 2, as
    // stick_bits's kStick bits; a stick in port 1 adds kStickPlugged. They
    // are held apart from the mouse's and the keyboard's and OR-ed with
    // them. Port 2's always reach the chips, port 1's only while a program
    // has their input.
    void set_link_stick(u32 port, u8 bits);
    // The switches held in port 1 or 2, as stick_bits's kStick bits; 0 for
    // port 1 while no stick is plugged in there.
    u8 stick(u32 port);
    // The INTREQ bits whose interrupt is enabled in INTENA and pending at
    // video's moment, the master bit required: INTREQ's own bits, the
    // vertical blank the chip set synthesises, and the CIAs' lines.
    u16 interrupt_requests(const VideoNow& video);
    // The moment, on the clock of video, at which the first request
    // interrupt_requests would show could come due by time alone: the
    // vertical blank at the next frame, a CIA's timer or alarm, the end of
    // the disk's DMA, the start of an audio block. Every other request comes
    // from a write, by the program, the copper or the blitter. 0 when one is
    // due now, ~0 when none can come.
    // For a program that each turn of a loop writes writes, count values in
    // their order, to INTENA, and would stay halted instead: also 0 unless a
    // turn leaves INTENA as it is now and on the way enables nothing that it
    // does not now. A request now pending at mask's level or below, which
    // the processor does not take, does not count as due.
    u64 next_timed_request_us(const VideoNow& video, const u16* writes = nullptr,
                              u32 count = 0, u32 mask = 0);
    // For the CIA resources: when the line of CIA-A (which 0, PORTS) or
    // CIA-B (which 1, EXTER) asks for its interrupt, as INTENA lets it
    // through: 0 when it asks at video's moment, ~0 when it cannot by time
    // alone, else the moment on video's clock.
    u64 cia_line_due_us(const VideoNow& video, u32 which);
    // For the handlers the system calls for lines, INTREQ bits: when one of
    // them asks for its interrupt, as INTENA lets it through: 0 when one
    // asks at video's moment, ~0 when none can by time alone, else the
    // moment on video's clock.
    u64 lines_due_us(const VideoNow& video, u16 lines);
    // For a program that ended with interrupts of its own: INTENA goes back
    // to intena, as it was before the program wrote it, and CIA-B's timers
    // stop, its interrupt sources are all disabled and its pending ones
    // taken, so that it requests nothing until another program sets it up.
    void give_back_interrupts(u16 intena);

    // How far behind the clock the beam is that VPOSR and VHPOSR show, and
    // that steady_while counts for them: while a handler serves a request
    // it took late, it reads the beam as from the request on, as the chips'
    // processor, which takes it at once, would. 0 for the beam as it is.
    // Any processor may set and read it.
    void set_beam_lag_us(u64 us) { __atomic_store_n(&beam_lag_us_, us, __ATOMIC_RELEASE); }
    u64 beam_lag_us() const { return __atomic_load_n(&beam_lag_us_, __ATOMIC_ACQUIRE); }

    // The interrupts a Kickstart machine runs with, which the kernel sets at
    // power-on: master, EXTER, VERTB, PORTS and SOFTINT.
    static constexpr u16 kKickstartIntena = 0x602C;

    // For a wait loop that reads bytes at addr and goes round again while
    // keep(value) holds: the moment, on the clock, until which every read
    // keeps it going by time alone; 0 when not so now, unknown, or the read
    // has side effects; ~0 for no end by time.
    // keep looks only at bits of the value, all of them unless told.
    template <typename Keep>
    u64 steady_while(u32 addr, u32 bytes, Keep keep, u32 bits = ~0u) {
        return steady_while_keep(
            addr, bytes,
            [](const void* ctx, u32 value) {
                return (*static_cast<const Keep*>(ctx))(value);
            },
            &keep, bits);
    }

private:
    // The requests interrupt_requests shows with intena as the enables.
    u16 requests_with(const VideoNow& video, u16 intena);
    u32 read_byte(u32 addr, const VideoNow& video);
    u32 read_word(u32 addr, const VideoNow& video);
    u16 read_custom(u32 reg, const VideoNow& video);
    void write_byte(u32 addr, u8 value, const VideoNow& video);
    void write_word(u32 addr, u16 value, const VideoNow& video);
    VideoNow sample();
    // The moment video's, as the beam registers show it.
    VideoNow beam_sample(const VideoNow& video) const;
    u64 steady_while_keep(u32 addr, u32 bytes, bool (*keep)(const void*, u32),
                          const void* ctx, u32 bits);
    u64 steady_icr(Cia& cia, const VideoNow& video, bool (*keep)(const void*, u32),
                   const void* ctx);
    // steady_while_keep for the beam registers, as they show video, at the
    // clock's now_us.
    u64 steady_beam(u32 addr, u32 bytes, const VideoNow& video, u64 now_us,
                    bool (*keep)(const void*, u32), const void* ctx, u32 bits);
    void follow_index(const VideoNow& video);
    // Writes the chip lines from the switches each source holds, telling the
    // hook when any line changed.
    void apply_ports();
    void changed() {
        if (change_ != nullptr) {
            change_(change_ctx_);
        }
    }

    CustomChips custom_;
    Cia cia_a_;
    Cia cia_b_;
    const VideoTiming* timing_;
    const u8* rom_;
    ClockFn clock_;
    void* clock_ctx_;
    ChangeFn change_;
    void* change_ctx_;
    Relaxed<u8> chip_input_;
    // The switches each source holds: the keyboard's joystick in port 2, the
    // mouse's buttons in port 1, and the link's sticks, port 1 then port 2.
    Relaxed<u8> keyboard_stick_;
    Relaxed<u8> mouse_buttons_;
    Relaxed<u8> link_stick_[2];
    Relaxed<u8> joystick_read_;
    u64 beam_lag_us_;
};

}
