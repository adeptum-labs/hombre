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

#include "../version.hpp"
#include "battclock_resource.hpp"

namespace hombre {

using m68k::Machine;

namespace {

constexpr char kName[] = "battclock.resource";
constexpr u64 kMicroPerSecond = 1000000;

}

struct BattClockNatives {
    static BattClockResource& of(void* ctx) { return *static_cast<BattClockResource*>(ctx); }

    // ResetBattClock(): the clock starts again at 1 January 1978.
    static void reset(void* ctx, Machine&) { of(ctx).set_time(0); }

    // ReadBattClock(): seconds since 1 January 1978 in D0.
    static void read(void* ctx, Machine& m) { native::set_result(m, of(ctx).seconds_now()); }

    // WriteBattClock(time D0)
    static void write(void* ctx, Machine& m) {
        BattClockResource& clock = of(ctx);
        const u32 seconds = m.cpu.d[0];
        clock.set_time(seconds);
        if (clock.write_ != nullptr) {
            clock.write_(clock.write_ctx_, seconds);
        }
    }

    // The two private vectors, which no program is to call, give 0.
    static void nothing(void*, Machine& m) { native::set_result(m, 0); }
};

namespace {

struct Function {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr Function kFunctions[] = {
    {battclock_lvo::ResetBattClock, BattClockNatives::reset, "ResetBattClock"},
    {battclock_lvo::ReadBattClock, BattClockNatives::read, "ReadBattClock"},
    {battclock_lvo::WriteBattClock, BattClockNatives::write, "WriteBattClock"},
    {battclock_lvo::Private1, BattClockNatives::nothing, "battclockPrivate1"},
    {battclock_lvo::Private2, BattClockNatives::nothing, "battclockPrivate2"},
};

}

bool BattClockResource::init(Machine&, Exec& exec, ClockFn now_us, void* ctx) {
    base_ = 0;
    now_us_ = now_us;
    clock_ctx_ = ctx;
    write_ = nullptr;
    write_ctx_ = nullptr;
    set_ = false;
    seconds_ = 0;
    set_at_us_ = 0;
    for (const Function& f : kFunctions) {
        vectors_[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    base_ = exec.make_native_resource(kName, kHombreLibVersion, vectors_, kVectors, this);
    return base_ != 0;
}

void BattClockResource::set_time(u32 seconds) {
    seconds_ = seconds;
    set_at_us_ = now_us_ != nullptr ? now_us_(clock_ctx_) : 0;
    set_ = true;
}

void BattClockResource::set_writer(SetFn write, void* ctx) {
    write_ = write;
    write_ctx_ = ctx;
}

u32 BattClockResource::seconds_now() const {
    if (!set_) {
        return 0;
    }
    const u64 now = now_us_ != nullptr ? now_us_(clock_ctx_) : set_at_us_;
    const u64 elapsed = now > set_at_us_ ? now - set_at_us_ : 0;
    return static_cast<u32>(seconds_ + elapsed / kMicroPerSecond);
}

}
