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

#include "../common/boot_info.hpp"
#include "../common/core_set.hpp"
#include "../common/types.hpp"

namespace hombre {

struct PerCpu;

// Enters the boot core, cpu 0, in the registry of online CPUs. Call once, as
// soon as its PerCpu is set up.
void smp_register_boot_cpu(PerCpu& cpu);

// Starts every enabled application processor the MADT lists and leaves each
// in an interrupt-enabled halt loop with its timer running. Also brings their
// time stamp counters in line with the boot core's, and keeps the clock from
// going back if they still differ. What the kernel keeps for each CPU gets its
// memory here, before the first of them runs: no interrupt, panic or failsafe
// allocates it. Without the memory the boot core stays alone. Call once, after
// the boot core's APIC is up and interrupts are on, and before the boot disk
// work.
void smp_start_aps(const BootInfo& info);

// How many CPUs this machine may have, online or not, numbered from 0: every
// CPU's number is below it. 1 until smp_start_aps has made room for the
// others.
u32 smp_cpu_count();

// The online CPUs. The boot core, cpu 0, is one until it halts for good.
const CoreSet& smp_online_cpus();

// The PerCpu of an online CPU, nullptr for any other number.
PerCpu* smp_cpu(u32 cpu_id);

// Takes the calling CPU out of the online ones, for good: it takes no more
// part in anything. Does nothing for one that is not among them.
void smp_take_offline();

// Interrupts another online CPU, which ends its halt if it is in one. Does
// nothing for the calling CPU or one that is not online.
void smp_wake(u32 cpu_id);

// Has an idle application processor run fn(arg), with interrupts on, and
// returns at once. False when the CPU is not online, is the caller or has not
// finished an earlier call. Only the boot core calls.
bool smp_start_call(u32 cpu_id, void (*fn)(void*), void* arg);

// Waits until every call started has returned; false when timeout_us passed
// first.
bool smp_wait_calls(u64 timeout_us);

// Waits until the timer of every online CPU has ticked and logs the outcome.
void smp_check_timers();

// Sends INIT to every application processor this kernel tried to start, for
// a warm restart: each waits for a STARTUP from then on, as at power-on, and
// runs none of this kernel's code or memory. The caller has stopped them
// first (panic_begin), so none holds anything when INIT arrives. Only the
// boot core calls; it must never send INIT to itself, which on the boot
// processor would start the firmware again.
void smp_reset_aps();

}
