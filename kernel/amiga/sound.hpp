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

#include "../../common/audio_stats.hpp"
#include "../../common/hardware/paula_mixer.hpp"
#include "../../common/idle_pace.hpp"
#include "../../common/monitor_prefs.hpp"

// What the PC plays: audio.device's sound and what programs have Paula's
// channels play, mixed at the master volume.
namespace hombre::amiga {

// The sound counters of the last full second, for the F11 figures.
extern constinit AudioFigures audio_figures;
extern constinit bool audio_figures_known;
// Plays what programs have Paula's channels play, beside audio.device.
extern constinit PaulaMixer hardware_mixer;

// A sample byte as Paula fetches it from chip memory.
i8 read_chip_sample(void*, u32 address);

// The master volume.
monitor_prefs::Volume current_volume();

// What the machine looks like to the question whether the boot processor's
// tick may come slow.
IdleQuiet idle_quiet(bool all_idle);

// Asked by the first processor before a halt of its own, with the lock held.
bool may_slow_first(void*, bool all_idle);

// The sound card asks for frames as it plays them. Without one,
// audio.device still plays in real time, its frames dropped, so programs
// waiting for their sounds to end go on.
void pump_audio();

// A second of the sound counters goes to the serial log; only a second in
// which something was counted is logged, so a quiet run logs nothing. The
// figures are kept for the F11 figures either way.
void report_audio();

}
