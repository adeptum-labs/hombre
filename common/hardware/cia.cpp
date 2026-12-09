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

#include "cia.hpp"

namespace hombre {

namespace {

constexpr u32 kAllTodBits = 0xFFFFFF;
constexpr u32 kBitsPerByte = 8;

}

void Cia::reset(u8 input_mask, u8 input_levels) {
    busy_.free();
    Timer* timers[] = {&timer_a_, &timer_b_};
    for (Timer* timer : timers) {
        timer->latch.store(0);
        timer->count.store(0);
        timer->since.store(0);
        timer->running.store(0);
    }
    pending_.store(0);
    flag_next_.store(kNever);
    flag_period_.store(0);
    input_mask_.store(input_mask);
    input_levels_.store(input_levels);
    for (u32 reg = 0; reg < 16; ++reg) {
        shadow_[reg].store(0);
    }
    sdr_.store(0);
    serial_full_.store(0);
    serial_unread_.store(0);
    serial_used_.store(0);
    serial_head_ = 0;
    serial_count_ = 0;
    tod_offset_.store(0);
    tod_stopped_.store(0);
    tod_stopped_value_.store(0);
    tod_latched_.store(0);
    tod_latched_value_.store(0);
    for (u32 byte = 0; byte < 3; ++byte) {
        alarm_[byte].store(0);
    }
    interrupt_mask_.store(0);
    request_due_.store(kNever);
}

u32 Cia::rate_count(u64 pulses) {
    return static_cast<u32>(pulses & kAllTodBits);
}

u32 Cia::live_tod(u64 pulses) {
    if (tod_stopped_.load() != 0) {
        return tod_stopped_value_.load() & kAllTodBits;
    }
    return (rate_count(pulses) + tod_offset_.load()) & kAllTodBits;
}

u8 Cia::read_pra() {
    const u8 mask = input_mask_.load();
    return static_cast<u8>((shadow_[PRA].load() & ~mask) | (input_levels_.load() & mask));
}

bool Cia::set_input(u8 bits, bool high) {
    const bool changed = (input_levels_.load() & bits) != (high ? bits : 0);
    if (high) {
        input_levels_.fetch_or(bits);
    } else {
        input_levels_.fetch_and(static_cast<u8>(~bits));
    }
    return changed;
}

void Cia::set_inputs(u8 levels, u8 mask) {
    for (u8 bit = 1; bit != 0; bit = static_cast<u8>(bit << 1)) {
        if ((mask & bit) != 0) {
            set_input(bit, (levels & bit) != 0);
        }
    }
}

u8 Cia::peek_icr(u64 eclocks) {
    busy_.lock();
    advance_timers(eclocks);
    u8 pending = pending_.load();
    if (serial_unread_.load() != 0) {
        pending |= kIcrSerial;
    }
    const bool request = (pending & interrupt_mask_.load()) != 0;
    busy_.unlock();
    return static_cast<u8>(pending | (request ? kIcrIr : 0));
}

u64 Cia::underflow_due(u8 flag) {
    Timer& timer = flag == kIcrTimerA ? timer_a_ : timer_b_;
    return timer.running.load() == 0 ? kNever : timer.since.load() + timer.count.load() + 1;
}

void Cia::set_flag_pulses(u64 eclocks, u64 first, u64 period) {
    busy_.lock();
    advance_timers(eclocks);
    flag_next_.store(period == 0 ? kNever : first);
    flag_period_.store(period);
    publish_request_due();
    busy_.unlock();
}

void Cia::serial_input(u8 value) {
    busy_.lock();
    serial_used_.store(1);
    if (serial_count_ == kSerialCapacity) {
        serial_head_ = static_cast<u8>((serial_head_ + 1) % kSerialCapacity);
        --serial_count_;
    }
    serial_[(serial_head_ + serial_count_) % kSerialCapacity] = value;
    ++serial_count_;
    if (serial_full_.load() == 0) {
        load_serial();
    }
    publish_request_due();
    busy_.unlock();
}

// SDR full sets ICR bit 3, which stays reported until the guest reads the
// byte, whatever it reads from ICR meanwhile.
void Cia::load_serial() {
    if (serial_count_ == 0) {
        return;
    }
    sdr_.store(serial_[serial_head_]);
    serial_head_ = static_cast<u8>((serial_head_ + 1) % kSerialCapacity);
    --serial_count_;
    serial_full_.store(1);
    serial_unread_.store(1);
    pending_.fetch_or(kIcrSerial);
}

u8 Cia::read_serial() {
    if (serial_used_.load() == 0) {
        return shadow_[SDR].load();
    }
    serial_unread_.store(0);
    pending_.fetch_and(static_cast<u8>(~kIcrSerial));
    return sdr_.load();
}

u8 Cia::read(u32 reg, u64 pulses, u64 eclocks) {
    busy_.lock();
    const u8 value = read_held(reg & kRegisterMask, pulses, eclocks);
    publish_request_due();
    busy_.unlock();
    return value;
}

u8 Cia::read_held(u32 reg, u64 pulses, u64 eclocks) {
    advance_timers(eclocks);
    if (reg >= TODLO && reg <= TODHI) {
        return read_tod(reg, pulses);
    }
    if (reg >= TALO && reg <= TBHI) {
        return read_timer(reg);
    }
    if (reg == PRA) {
        return read_pra();
    }
    if (reg == SDR) {
        return read_serial();
    }
    if (reg == ICR) {
        return read_icr();
    }
    if (reg == CRA || reg == CRB) {
        return read_control(reg);
    }
    return shadow_[reg].load();
}

u8 Cia::read_timer(u32 reg) {
    const u16 count = (reg == TALO || reg == TAHI) ? timer_a_.count.load()
                                                   : timer_b_.count.load();
    return static_cast<u8>((reg & 1) != 0 ? count >> 8 : count & 0xFF);
}

u8 Cia::read_control(u32 reg) {
    Timer& timer = reg == CRA ? timer_a_ : timer_b_;
    // The load bit is a strobe and reads as zero.
    const u8 value = shadow_[reg].load() & static_cast<u8>(~(kCrStart | kCrLoad));
    return static_cast<u8>(value | (timer.running.load() != 0 ? kCrStart : 0));
}

// Every source that has happened shows, enabled or not; the top bit says
// whether an enabled one is among them. Reading clears them, but a serial
// byte the guest has not read yet shows still.
u8 Cia::read_icr() {
    u8 pending = pending_.load();
    pending_.store(0);
    if (serial_unread_.load() != 0) {
        pending |= kIcrSerial;
        pending_.store(kIcrSerial);
    }
    const bool request = (pending & interrupt_mask_.load()) != 0;
    return static_cast<u8>(pending | (request ? kIcrIr : 0));
}

// The E clock count at which a running timer whose source is enabled next
// underflows, as the last access left its count.
u64 Cia::due_of(Timer& timer, u8 flag) {
    if (timer.running.load() == 0 || (interrupt_mask_.load() & flag) == 0) {
        return kNever;
    }
    return timer.since.load() + timer.count.load() + 1;
}

void Cia::publish_request_due() {
    if ((pending_.load() & interrupt_mask_.load()) != 0) {
        request_due_.store(0);
        return;
    }
    const u64 a = due_of(timer_a_, kIcrTimerA);
    const u64 b = due_of(timer_b_, kIcrTimerB);
    const u64 flag = (interrupt_mask_.load() & kIcrFlag) != 0 ? flag_next_.load() : kNever;
    const u64 timers = a < b ? a : b;
    request_due_.store(flag < timers ? flag : timers);
}

u8 Cia::read_tod(u32 reg, u64 pulses) {
    // The high byte read takes the whole value; the three time of day
    // registers report it until a read of the low byte releases the latch.
    if (reg == TODHI && tod_latched_.load() == 0) {
        tod_latched_value_.store(live_tod(pulses));
        tod_latched_.store(1);
    }
    const bool latched = tod_latched_.load() != 0;
    const u32 value = latched ? tod_latched_value_.load() : live_tod(pulses);
    const u8 byte = static_cast<u8>((value >> ((reg - TODLO) * kBitsPerByte)) & 0xFF);
    if (latched && reg == TODLO) {
        tod_latched_.store(0);
    }
    return byte;
}

void Cia::write(u32 reg, u8 value, u64 pulses, u64 eclocks) {
    busy_.lock();
    write_held(reg & kRegisterMask, value, pulses, eclocks);
    publish_request_due();
    busy_.unlock();
}

void Cia::write_held(u32 reg, u8 value, u64 pulses, u64 eclocks) {
    advance_timers(eclocks);
    if (reg >= TODLO && reg <= TODHI) {
        write_tod(reg, value, pulses);
        return;
    }
    if (reg >= TALO && reg <= TBHI) {
        write_timer(reg, value, eclocks);
        return;
    }
    if (reg == ICR) {
        write_icr(value);
        return;
    }
    if (reg == CRA || reg == CRB) {
        write_control(reg, value, eclocks);
        return;
    }
    shadow_[reg].store(value);
}

void Cia::write_timer(u32 reg, u8 value, u64 eclocks) {
    const bool high = (reg & 1) != 0;
    Timer& timer = (reg == TALO || reg == TAHI) ? timer_a_ : timer_b_;
    const u16 latch = timer.latch.load();
    if (!high) {
        timer.latch.store(static_cast<u16>((latch & 0xFF00) | value));
        return;
    }
    timer.latch.store(static_cast<u16>((latch & 0x00FF) | (u16{value} << 8)));
    // A one-shot timer loads and starts as its high byte is written, running
    // or not; a continuous one loads only while it is stopped.
    const bool one_shot = (shadow_[reg == TAHI ? CRA : CRB].load() & kCrRunMode) != 0;
    if (timer.running.load() != 0 && !one_shot) {
        return;
    }
    timer.count.store(timer.latch.load());
    timer.since.store(eclocks);
    if (one_shot) {
        timer.running.store(1);
    }
}

void Cia::write_control(u32 reg, u8 value, u64 eclocks) {
    Timer& timer = reg == CRA ? timer_a_ : timer_b_;
    const u8 old = shadow_[reg].load();
    shadow_[reg].store(value);
    if (reg == CRA && ((old ^ value) & kCrSpMode) != 0 && serial_unread_.load() == 0) {
        serial_full_.store(0);
        load_serial();
    }
    if ((value & kCrLoad) != 0) {
        timer.count.store(timer.latch.load());
        timer.since.store(eclocks);
    }
    if ((value & kCrStart) != 0) {
        if (timer.running.load() == 0) {
            timer.running.store(1);
            timer.since.store(eclocks);
        }
    } else {
        timer.running.store(0);
    }
}

void Cia::advance_timers(u64 eclocks) {
    advance(timer_a_, eclocks, (shadow_[CRA].load() & kCrRunMode) != 0, kIcrTimerA);
    advance(timer_b_, eclocks, (shadow_[CRB].load() & kCrRunMode) != 0, kIcrTimerB);
    advance_flag(eclocks);
}

// However many pulses passed, the source is pending once and the next
// pulse is the first after eclocks.
void Cia::advance_flag(u64 eclocks) {
    const u64 next = flag_next_.load();
    const u64 period = flag_period_.load();
    if (next == kNever || eclocks < next || period == 0) {
        return;
    }
    pending_.fetch_or(kIcrFlag);
    flag_next_.store(next + ((eclocks - next) / period + 1) * period);
}

// A continuous timer reloads its latch at every underflow, so the clocks
// since it started divide into the first underflow and the periods after
// it: the value and whether one passed follow without stepping through
// them, however many there were.
void Cia::advance(Timer& timer, u64 eclocks, bool one_shot, u8 flag) {
    if (timer.running.load() == 0) {
        return;
    }
    const u64 since = timer.since.load();
    const u64 elapsed = eclocks > since ? eclocks - since : 0;
    const u32 count = timer.count.load();
    if (elapsed <= count) {
        timer.count.store(static_cast<u16>(count - elapsed));
        timer.since.store(eclocks);
        return;
    }
    pending_.fetch_or(flag);
    if (one_shot) {
        timer.count.store(timer.latch.load());
        timer.running.store(0);
        timer.since.store(eclocks);
        return;
    }
    const u32 latch = timer.latch.load();
    const u64 period = u64{latch} + 1;
    const u64 after = elapsed - (u64{count} + 1);
    timer.count.store(static_cast<u16>(latch - static_cast<u32>(after % period)));
    timer.since.store(eclocks);
}

void Cia::write_icr(u8 value) {
    const u8 bits = value & kIcrMask;
    if ((value & kSetClear) != 0) {
        interrupt_mask_.fetch_or(bits);
    } else {
        interrupt_mask_.fetch_and(static_cast<u8>(~bits));
    }
}

void Cia::write_tod(u32 reg, u8 value, u64 pulses) {
    if ((shadow_[CRB].load() & kCrbAlarm) != 0) {
        alarm_[reg - TODLO].store(value);
        return;
    }
    const u32 shift = (reg - TODLO) * kBitsPerByte;
    const u32 mask = u32{0xFF} << shift;
    const u32 insert = static_cast<u32>(value) << shift;
    const bool stopped = tod_stopped_.load() != 0;
    // A stopped counter keeps its frozen value, a running one its present value.
    const u32 base = stopped ? tod_stopped_value_.load() : live_tod(pulses);
    const u32 updated = (base & ~mask) | (insert & mask);
    if (reg == TODHI) {
        tod_stopped_value_.store(updated & kAllTodBits);
        tod_stopped_.store(1);
        return;
    }
    if (reg == TODMID && stopped) {
        tod_stopped_value_.store(updated & kAllTodBits);
        return;
    }
    // The low byte restarts a stopped counter, and a write of the low or middle
    // byte keeps a running one going from the value it now holds.
    tod_offset_.store((updated - rate_count(pulses)) & kAllTodBits);
    tod_stopped_.store(0);
}

}
