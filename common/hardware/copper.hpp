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

#include "../types.hpp"

#include "bitplanes.hpp"
#include "blit_shadow.hpp"
#include "chipset.hpp"
#include "collisions.hpp"
#include "custom_chips.hpp"
#include "sprites.hpp"

// The copper, run for a frame as the beam moves through it: a CopperBeam
// runs the instructions and the bitplane fetches up to a line, and goes on
// from there when asked for later lines, so that it reads its list and the
// registers as the processor has them when the beam gets there. A frame
// starts at COP1LC, as the chip restarts there at every vertical blank, and
// the copper's MOVEs write the registers the processor writes, so a colour
// the frame ends with is the one the next frame starts with. A strobe of
// COPJMP1 or COPJMP2 by the processor restarts the copper where the beam is
// (jump): the rest of the list it leaves never runs, so a COP1LC that list
// would load for the next frame keeps what the processor wrote.
//
// The beam moves on 4 colour clocks for every instruction, waiting where a
// bitplane fetch slot holds the copper off the bus, and on to the place a
// WAIT names, so a list that loops for ever ends with the frame; a cap on
// the instructions bounds it besides. A fetch outside chip memory, or from
// the hardware's addresses within it, stops the copper for the frame, as
// does a MOVE to a register it may not write.
//
// A MOVE to BLTSIZE starts a blit that runs on beside the copper, as many
// rows at a time as the blitter's words allowed for the call take, and on
// in later calls (allow_blit_words): the work a timer interrupt does stays
// bounded however many blits a list starts. The copper waits for that blit
// before a MOVE to a blitter register, and at a WAIT or SKIP whose
// blitter-finished-disable bit is clear; it waits up to the line it was
// asked to run to, and goes on from there in a later call.
//
// What the frame shows is, for each line, the background colour, 0xRRGGBB,
// as segments of the line, and over it the bitplanes the line fetches, in
// the colours set when its fetch starts (bitplanes.hpp). A colour written
// before the line's first plane pixel is output counts for the whole line:
// its palette is taken again then. The bitplane DMA moves the plane
// pointers on line by line as on the chips, so a list that does not load
// them again goes on where the last frame stopped.
// Over them the sprites show as sprites.hpp describes. Once a line is final
// its collisions go to CLXDAT, as collisions.hpp describes, under CLXCON and
// CLXCON2 as the copper has them then: a write to either counts from the
// next line.

namespace hombre {

inline constexpr u32 kCopperMaxInstructions = 16384;
inline constexpr u32 kCopperMaxSegments = 16;
inline constexpr u32 kCopperMaxLines = 313;

// Chip memory from address 0, size bytes of it, as the copper fetches it.
// Another processor may change it meanwhile: each word is one load.
struct CopperMemory {
    const u8* base;
    u32 size;

    bool read_word(u32 addr, u16& out) const;
};

// The colour from colour clock hpos of its line on.
struct CopperSegment {
    u8 hpos;
    u32 rgb;

    bool operator==(const CopperSegment&) const = default;
};

// A line's segments, in order; the first starts at colour clock 0. A line
// with more changes than it keeps has its last change in its last segment.
// With blank, BRDRBLNK as the line's fetch started, the border is black: the
// line shows only from high resolution position shown_from up to shown_to,
// the display window, and nothing when they are equal.
struct CopperLine {
    u32 count;
    CopperSegment segments[kCopperMaxSegments];
    bool blank;
    u16 shown_from;
    u16 shown_to;

    u32 colour_at(u32 hpos) const;
    bool operator==(const CopperLine& other) const;
};

struct CopperFrame {
    u32 lines;
    u32 instructions;
    // The even colour clocks the frame's bitplane fetches took, the slots
    // the processor could not use.
    u32 taken_even;
    CopperLine line[kCopperMaxLines];
    BitplaneLine bitplanes[kCopperMaxLines];
    SpriteLine sprites[kCopperMaxLines];
    // The field 1 rows of paired lines: paired marks the lines whose fetch
    // filled a second row, laced that the frame had any.
    bool paired[kCopperMaxLines]{};
    bool laced = false;
    BitplaneLine odd[kCopperMaxLines];

    // A line's picture for field 0 or 1: the odd row of a paired line for
    // field 1, the line itself otherwise.
    const BitplaneLine& field_planes(u32 line, u32 field) const {
        return field == 1 && paired[line] ? odd[line] : bitplanes[line];
    }
};

// Whether a program that owns INTENA takes the vertical blank with a handler
// of its own, as exec's servers do for the system's: its master bit and
// VERTB are enabled, the handler at the level 3 autovector is the
// program's and no Disable holds the interrupts off. The copper then waits
// at the top of its frame for that handler, as on the chips, where it comes
// within a few lines of the frame's start and writes the pointers the
// list loads from line 14 on.
constexpr bool program_serves_vertical_blank(bool owns_interrupts, u16 intena,
                                             bool own_handler, bool held_off) {
    constexpr u16 kEnabled = CustomChips::kMasterEnable | CustomChips::kVerticalBlank;
    return owns_interrupts && (intena & kEnabled) == kEnabled && own_handler && !held_off;
}

// One frame of the copper, run in steps as the beam moves. Copper DMA must
// be on when it starts.
class CopperBeam {
public:
    // Starts the frame numbered frame of timing at COP1LC, which out
    // receives.
    void start(const CopperMemory& memory, CustomChips& chips, const StandardTiming& timing,
               CopperFrame& out, u64 frame);
    // Runs the instructions and fetches up to the start of line.
    void run_to_line(u32 line);
    // Runs the rest of the frame; out then holds it whole.
    void finish();
    // Where the beam is now, as the frame number and line the copper's
    // frames count: a MOVE that sets bits in INTREQ at a place the beam
    // left more than half a frame before is dropped. Only a copper held up
    // that long runs so late, along with the processor that runs it, and
    // the request it would raise now would come right before the next
    // one, which would then find the program's handler still at work, as
    // it never does on the chips. start forgets it. A request held back
    // by a wait at an earlier one (hold) is never late.
    void beam_at(u64 frame, u32 line);
    bool started() const { return out_ != nullptr; }
    // The lines of the frame whose picture is final, the beam having left
    // them: neither the copper nor a fetch changes them again; every line
    // once finished.
    u32 lines_done() const { return done_lines_; }
    // The blitter's words the copper's blits may run from now on, until the
    // next call; unbounded until the first.
    void allow_blit_words(u32 words) { blit_words_ = words; }
    // The processor's blits the fetches see run, from the next fetch on;
    // none for memory as it is. Beam time counts this frame's colour clocks
    // from frame times the frame's length.
    void see_blits(BlitShadow* shadow) { shadow_ = shadow; }
    // Whether a MOVE to register 0x1FE is kept as the distance between a
    // line's even and odd rows, and writes to BPLxPTH or BPLxPTL give their
    // plane that distance. None until set; start keeps it.
    void honour_field_marks(bool on) { honour_marks_ = on; }
    // The INTREQ bits whose request a processor serves with a handler: a
    // MOVE that sets one while INTENA enables it, and INTEN too, has the
    // copper and the fetches wait right after it, until release. The
    // chips' processor takes the request at once, so a handler that
    // changes the registers there changes the lines after it; one that
    // runs late finds them not fetched yet. Only while the beam is in the
    // copper's frame, as beam_at last gave it: a copper that runs the rest
    // of a frame the beam has left, or finishes it, waits for nothing.
    // None until set; start keeps them.
    void hold_at_requests(u16 lines) { hold_lines_ = lines; }
    // Has the copper wait where it is for the requests of lines, as a MOVE
    // that raises them would.
    void hold(u16 lines);
    // Lets the copper run on from where it waits.
    void release();
    // Exec is about to call the handlers of lines while the beam is in
    // frame beam_frame. A copper that waits at one of their requests runs
    // on, as does one that waits elsewhere when the vertical blank's
    // servers come in a frame it has yet to start. Gives where the beam
    // the handlers read lags from, as beam_clock counts it: the place of
    // their request, or the start of the beam's frame for the vertical
    // blank's in such a frame; ~0 for none.
    u64 serve(u16 lines, u64 beam_frame);
    // Has the copper and the fetches go no further than clock, as
    // beam_clock counts the beam, until uncap or the next cap_at: a
    // handler read the beam there, and the lines after are to show what it
    // changes next, however late its processor gets to it. A clock outside
    // the copper's frame, or behind where it is, stops nothing; finish
    // runs on through it. A request a cap holds back is never late, as one
    // a wait held back (beam_at).
    void cap_at(u64 clock);
    // Lets the copper run on past where cap_at stopped it.
    void uncap();
    // The processor strobed COPJMP1 or COPJMP2 with the beam at the start of
    // line, which the copper has been run up to: it takes its next
    // instruction from list there, as the chips restart it at once, out of a
    // WAIT or the end of its list too. One that waits at a request, or at a
    // cap, takes it from list when it goes on. With copper DMA off, as a
    // program has it around the strobe, it goes on from list once it is on.
    void jump(u32 list, u32 line);
    // Whether cap_at stops the copper.
    bool capped() const { return cap_ != ~0ull; }
    // The requests the copper waits at, 0 while it runs.
    u16 held() const { return held_; }
    // Where it waits, as beam_clock counts the beam.
    u64 held_clock() const { return frame_ * end_ + held_at_; }

private:
    enum class Step { Next, Stop, Stall };

    Step step(u64 until);
    u64 first_free_cycle(u64 pos);
    bool waits_for_blitter(u16 first, u16 second);
    Step move(u32 reg, u16 value);
    bool wait(u16 first, u16 second);
    void run_until(u64 pos);
    void start_lines_to(u32 last);
    void fetch_lines_before(u64 pos);
    void fetch_line(u32 line, bool started);
    void apply_pending_modulo();
    void note_pointer_write(u32 reg);
    void collide_lines_to(u32 last);
    void change_colour(u32 colour);
    void retake_line_palette();
    CopperLine plain_line() const;

    CopperMemory memory_{};
    CustomChips* chips_ = nullptr;
    CopperFrame* out_ = nullptr;
    SpriteChannels sprites_{};
    FrameCollisions collisions_{};
    u64 frame_ = 0;
    u64 end_ = 0;
    u32 pc_ = 0;
    u32 colour_ = 0;
    u64 pos_ = 0;
    u32 line_ = 0;
    u32 fetched_ = 0;
    u32 done_lines_ = 0;
    // How far the beam has gone looking for the fetches' starts.
    u64 checked_ = 0;
    // How many planes the last line's fetch has still to add the modulos to,
    // the clock its fetch ends at and the line it fetched; and of the planes
    // whose pointer the copper wrote since, a bit each, with the bytes the
    // fetch had yet to read of each then. A plane it had read all of has its
    // modulo already, and keeps the written pointer.
    u32 pending_planes_ = 0;
    u32 pending_written_ = 0;
    u32 pending_left_[CustomChips::kBitplanes]{};
    u32 pending_line_ = 0;
    u64 pending_end_ = 0;
    // The colour clocks the last line's fetch took.
    u32 busy_ = 0;
    // The last line whose fetch started, where its fetch starts and the
    // fetch itself, planes 0 when the line fetched none; no line before the
    // first fetch.
    u32 slot_line_ = ~0u;
    u32 slot_start_ = 0;
    PlaneFetch slot_fetch_{};
    // Whether that line has output a plane pixel yet, as far as a colour
    // written on it has asked, and the high resolution position up to which
    // it has none.
    bool pixel_shown_ = false;
    u32 blank_to_ = 0;
    BlitShadow* shadow_ = nullptr;
    bool skip_ = false;
    bool stopped_ = false;
    u32 blit_words_ = ~0u;
    // The place before which a MOVE no longer sets INTREQ bits.
    u64 late_before_ = 0;
    u16 hold_lines_ = 0;
    u16 held_ = 0;
    u64 held_at_ = 0;
    // The frame the beam is in, as beam_at last gave it, and the earliest
    // place a wait was released from this frame: no request after it is
    // late.
    u64 beam_frame_ = 0;
    u64 released_at_ = ~0ull;
    // Where cap_at stops the copper in its frame, ~0 for nowhere.
    u64 cap_ = ~0ull;
    bool honour_marks_ = false;
    u16 field_mark_ = 0;
    u16 plane_distance_[CustomChips::kBitplanes]{};
};

// A handler of a chip interrupt that polls the beam for a place, to change
// the registers there as the chips' processor would (a colour split, say),
// as the processors follow it. Its processor can be taken away for a while
// between two reads, to the host or to the tick, and the read after then
// sees the beam lines on, the lines between showing none of what it was to
// change. Once a handler polls, the copper waits for its next read where
// its last read saw the beam (CopperBeam::cap_at), and a read after such a
// pause sees the beam no further on than the start of the line after the
// last read; the beam the processors read lags by the rest
// (AmigaHardware::beam_lag_us). A pause in which the handler's own code ran
// on, to start a blit or wait for one, say, is time it took, and the read
// after sees the beam as it is. A pause in which the processor halted to
// keep to its clock is not time taken from the handler, and the read after
// sees the beam where the handler would have. As the other processors wait
// while the handlers run, the short pauses of one handler, such as the work
// of the tick on its processor takes, which add up over a long wait, lag
// the beam by a little at most, all told; past that the beam moves on as it
// is. A longer pause, of the processor taken away whole, lags it in full,
// as the beam would otherwise jump past the line the handler waits for, and
// the handler would wait a frame more for it.
class BeamPoll {
public:
    // The reads in a row, each this soon after the one before, that make a
    // poll: a handler that reads the beam now and then, to time its work,
    // reads it as it is.
    static constexpr u32 kPollReads = 4;
    static constexpr u64 kPollUs = 32;
    // The most blocks of code its processor may enter between two reads
    // for the time between them to count as taken away from the handler: a
    // poll runs a block or two for each read, work far more.
    static constexpr u64 kLostBlocks = 4;

    // A handler begins, whose pauses of up to most clocks may lag the beam
    // by most clocks at most, all told, and each longer one by all of it:
    // what was read before does not count.
    void begin(u64 most) {
        *this = BeamPoll{};
        most_ = most;
        left_ = most;
    }
    // The handler's read of the beam began at now_us, with the beam at
    // clock, as beam_clock counts it, blocks the blocks its processor has
    // entered so far (m68k::Jit::blocks_entered) and paced how many times it
    // has halted to keep to its clock; a read after such a halt is not lost.
    // waiting says whether the copper waits where the last read saw the beam,
    // and back how far behind clock the read may see the beam at most. Gives
    // where the read sees the beam.
    u64 read(u64 now_us, u64 clock, u64 blocks, bool waiting, u64 back, u64 paced);
    // The read was held up on its way for clocks, by work that takes the
    // chips no time: gives how many of them the reads may lag the beam by
    // for it.
    u64 hold(u64 clocks);
    // Whether the handler polls: the copper is to wait for its next read
    // where this one saw the beam.
    bool polls() const { return reads_ >= kPollReads; }

private:
    u64 last_us_ = 0;
    u64 last_at_ = 0;
    u64 last_blocks_ = 0;
    u64 last_paced_ = 0;
    u32 reads_ = 0;
    u64 most_ = 0;
    u64 left_ = 0;
};

// The beam time of colour clock hpos of line in frame number frame of
// timing, as a CopperBeam counts it for the processor's blits.
u64 beam_clock(const StandardTiming& timing, u64 frame, u32 line, u32 hpos);

// Runs the list at COP1LC for one frame of timing, which out receives, as
// the video frame numbered frame. The registers it writes are the only other
// effect. Copper DMA must be on.
void run_copper_frame(const CopperMemory& memory, CustomChips& chips,
                      const StandardTiming& timing, CopperFrame& out, u64 frame = 0);

// Fills out with the picture the chip set shows when no copper list runs:
// every line starts in COLOR00, and the planes bitplane DMA fetches with the
// registers as they are, the pointers moving on as the DMA does.
void static_copper_frame(const CopperMemory& memory, CustomChips& chips,
                         const StandardTiming& timing, CopperFrame& out);

// The part of the beam the chip set's display shows, lines from first_line
// and width low resolution pixels from left, shown as twice as many high
// resolution columns. The normal one is a normal display of the standard,
// from line 0x2C, and 320 pixels from DIWSTRT's usual 0x81. The overscan
// one is all a monitor shows: from the first line bitplane DMA can fetch to
// the end of the frame, and 384 pixels from 0x58, which a fetch from
// DDFSTRT 0x18 on through the latest window stop fits in.
inline constexpr u32 kMaxWindowColumns = 768;

struct DisplayWindow {
    u32 first_line;
    u32 height;
    u32 left;
    u32 width;

    u32 columns() const { return width * 2; }
    bool operator==(const DisplayWindow&) const = default;
};

DisplayWindow display_window(VideoStandard standard, bool overscan = false);

// Whether a line of the frame shows planes outside the standard's normal
// window, which only the overscan one shows.
bool needs_overscan(const CopperFrame& frame, VideoStandard standard);

// The 0xRRGGBB colours of the window's columns a line shows: its
// background, its bitplanes (hold-and-modify and super high resolution
// lines included) and its sprites.
void window_row(const CopperLine& line, const BitplaneLine& planes, const DisplayWindow& window,
                u32* rgb, const SpriteLine& sprites = kNoSprites);

// The rows of a window a drawing looks at, a bounded number at a time: each
// frame looks at every row once, from the row the frame before stopped at,
// so that a window too large to draw before the next frame comes still has
// every row drawn in turn rather than its top ones alone.
class RowSweep {
public:
    // A new frame of rows rows: each is to be looked at again, from where
    // the last frame stopped.
    void restart(u32 rows);
    // A frame drawn as the beam passes starts from its top.
    void restart_at_top(u32 rows);
    // Whether every row of the frame has been looked at.
    bool done() const { return left_ == 0; }
    // The rows of the frame looked at so far.
    u32 looked() const { return rows_ - left_; }
    // The row to look at next, which then counts as looked at. Only while
    // not done.
    u32 next();
    // The row next() gives next. Only while not done.
    u32 peek() const { return at_; }

private:
    u32 rows_ = 0;
    u32 at_ = 0;
    u32 left_ = 0;
};

// How long a tick draws rows of a frame. Every tick may draw for floor_us,
// which bounds what a program on the same processor loses. One that has
// looked at fewer rows than the frame's pace asks for goes on, up to
// ceiling_us, so that a slow framebuffer still has every row of a frame
// looked at before the next frame comes, when that takes more than the
// floor of every tick. The time is checked between rows: a tick ends at
// most a row past either bound.
struct DrawPace {
    u64 floor_us;
    u64 ceiling_us;
};

// The rows of a frame of rows rows due by the end of the tick, of tick_us,
// that starts elapsed_us after the frame came: an even share of them in
// each tick, all of them period_us after it came.
constexpr u32 rows_due(u32 rows, u64 elapsed_us, u64 tick_us, u64 period_us) {
    const u64 by = elapsed_us + tick_us;
    if (period_us == 0 || by >= period_us) {
        return rows;
    }
    return static_cast<u32>(u64{rows} * by / period_us);
}

// Whether a tick that drew for spent_us goes on to the next row, with
// looked of the frame's rows looked at and due of them due.
constexpr bool keeps_drawing(u64 spent_us, u32 looked, u32 due, DrawPace pace) {
    return spent_us < pace.floor_us || (looked < due && spent_us < pace.ceiling_us);
}

// The window's rows as last drawn, to tell which a new frame changes.
class WindowTracker {
public:
    static constexpr u32 kMaxRows = 2 * kCopperMaxLines;

    // Everything is to be drawn again.
    void invalidate();

    // Whether row now shows something else than line, planes and sprites,
    // which it then shows. A row past kMaxRows always has.
    bool changed(u32 row, const CopperLine& line, const BitplaneLine& planes,
                 const SpriteLine& sprites = kNoSprites);

private:
    CopperLine rows_[kMaxRows]{};
    BitplaneLine planes_[kMaxRows]{};
    SpriteLine sprites_[kMaxRows]{};
    bool known_[kMaxRows]{};
};

// Which frame the rows to draw come from. A frame is followed as the beam
// passes once the one before it was drawn to its last row; otherwise the
// copper's last whole frame is drawn as RowSweep does, so a window too large
// to draw in a frame still has every row drawn in turn.
class FrameDraw {
public:
    // Running is the frame the copper is in, Whole the last one it finished.
    enum class Source : u8 { None, Running, Whole };
    // A new frame became the one drawn (ready); the one before it was left
    // with rows not looked at (undrawn): what ChipsetMeter::frame_ready
    // counts.
    struct Change {
        bool ready;
        bool undrawn;
    };

    // The copper finished the frame it ran, of rows window rows, in the same
    // window as before or another.
    Change finished(u32 rows, bool same_window);
    // Follows the frame the copper is in, if the one drawn is done.
    Change follow(u32 rows);
    // Every row of the frame drawn is to be looked at again.
    void redraw(u32 rows);
    void reset();
    Source source() const { return source_; }
    // Whether every row of the frame drawn has been looked at.
    bool drawn() const { return sweep_.done(); }
    // Whether the frame the beam has just left still has rows to draw, which
    // are all drawn in the tick that finishes it, unpaced.
    bool rushing() const { return rush_ && !sweep_.done(); }
    // Whether the frame drawn is complete and not presented yet: true once
    // per complete frame, which is whole and drawn to its last row.
    bool take_complete();
    // Whether take_complete would answer true.
    bool complete() const { return source_ == Source::Whole && sweep_.done() && !taken_; }
    u32 looked() const { return sweep_.looked(); }
    // The row to look at next, which then counts as looked at; false when
    // there is none yet. A followed frame has only its first final_rows rows
    // to give; a whole one has them all.
    bool next(u32 final_rows, u32& row);

private:
    RowSweep sweep_{};
    Source source_ = Source::None;
    bool rush_ = false;
    bool taken_ = true;
};

}
