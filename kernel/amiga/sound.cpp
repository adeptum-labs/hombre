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

#include "sound.hpp"

#include "chipset.hpp"
#include "machine.hpp"
#include "run.hpp"

#include "../clock.hpp"
#include "../hda.hpp"
#include "../monitor.hpp"
#include "../net.hpp"
#include "../usb_keyboard.hpp"

namespace hombre {

namespace amiga {

namespace {

// The sound counters of the span being counted, and when it began.
constinit AudioMeter audio_meter{};
constinit u64 audio_span_start_us = 0;

// Whether the hardware still gives sound: a voice plays, or a level held or
// ramping out and the output filter's decay still give sound.
bool hardware_sound_active() {
    if (amiga_hardware.custom().paula().ringing()) {
        return true;
    }
    for (u32 voice = 0; voice < PaulaMixer::kVoices; ++voice) {
        if (hardware_mixer.playing(voice)) {
            return true;
        }
    }
    return false;
}

// Adds the channels' sound to the frames, saturating.
void mix_hardware_sound(i16* out, u32 frames) {
    constexpr u32 kChunk = 256;
    static i16 chunk[kChunk * 2];
    const u64 now = clock_us();
    for (u32 done = 0; done < frames;) {
        const u32 want = frames - done < kChunk ? frames - done : kChunk;
        // The time the chunk's last frame ends at.
        const u64 behind = u64{frames - done - want} * 1000000 / PaulaMixer::kOutputRate;
        amiga_hardware.custom().paula().render(hardware_mixer, chunk, want,
                                               now > behind ? now - behind : 0);
        for (u32 i = 0; i < want * 2; ++i) {
            const i32 sum = i32{out[done * 2 + i]} + chunk[i];
            const i32 kept = sum > 32767 ? 32767 : (sum < -32768 ? -32768 : sum);
            out[done * 2 + i] = static_cast<i16>(kept);
        }
        done += want;
    }
}

// The master volume, 0 to 100, and the mute bit above it, in one word: the
// monitor sets it from the timer interrupt while a fill may be under way.
// Chosen once it is more than the default nobody picked, which a restart
// then hands on.
constexpr u32 kMasterFull = monitor_prefs::kFullVolume;
constexpr u32 kMasterMuted = 1u << 8;
constinit u32 master_volume = monitor_prefs::kDefaultVolume;
constinit bool master_chosen = false;

// Scales the frames by the square of the level, which the ear takes for an
// even slope.
void apply_master_volume(i16* out, u32 frames) {
    const u32 master = __atomic_load_n(&master_volume, __ATOMIC_RELAXED);
    if (master == kMasterFull) {
        return;
    }
    const u32 level = (master & kMasterMuted) != 0 ? 0 : master;
    const i32 gain = static_cast<i32>(level * level);
    for (u32 i = 0; i < frames * 2; ++i) {
        out[i] = static_cast<i16>(out[i] * gain / static_cast<i32>(kMasterFull * kMasterFull));
    }
}

u32 mix_sound(i16* out, u32 frames) {
    const u32 filled = audio_device.render(out, frames);
    if (!amiga_hardware.custom().paula().sounding() && !hardware_sound_active()) {
        return filled;
    }
    for (u32 i = filled * 2; i < frames * 2; ++i) {
        out[i] = 0;
    }
    mix_hardware_sound(out, frames);
    return frames;
}

u32 audio_fill(void*, i16* out, u32 frames) {
    const u32 filled = mix_sound(out, frames);
    apply_master_volume(out, filled);
    return filled;
}

void audio_resync(void*) { amiga_hardware.custom().paula().resync(); }

// Whether anything is to be heard: audio.device plays or waits for a
// cycle, or Paula's sound path is still active: a channel's DMA is on, a
// voice plays, is held or ramps out, or the output filter decays.
bool sound_to_play() {
    if (audio_device.active()) {
        return true;
    }
    return amiga_hardware.custom().paula().sounding() || hardware_sound_active();
}

}

constinit AudioFigures audio_figures{};
constinit bool audio_figures_known = false;
constinit PaulaMixer hardware_mixer{};

i8 read_chip_sample(void*, u32 address) {
    const u32 chip_bytes =
        machine.mem.ram_size < m68k::kChipBytes ? machine.mem.ram_size : m68k::kChipBytes;
    return address < chip_bytes ? static_cast<i8>(machine.mem.base[address]) : 0;
}

monitor_prefs::Volume current_volume() {
    const u32 master = __atomic_load_n(&master_volume, __ATOMIC_RELAXED);
    return {master & ~kMasterMuted, (master & kMasterMuted) != 0};
}

IdleQuiet idle_quiet(bool all_idle) {
    IdleQuiet quiet{};
    quiet.all_cores_idle = all_idle;
    quiet.display_taken = m68k_display_taken();
    quiet.sound = sound_to_play() || hda_stream_running();
    quiet.interrupts_owned = __atomic_load_n(&interrupt_owner, __ATOMIC_RELAXED) != 0;
    quiet.monitor_open = monitor_window_open();
    quiet.keys_held = usb_keys_held();
    // In this order, so that input the tick reads meanwhile is not after now.
    quiet.last_input_us = usb_input_last_us();
    quiet.last_network_us = net_last_activity_us();
    quiet.now_us = clock_us();
    quiet.next_deadline_us = exec.next_deadline_us();
    return quiet;
}

bool may_slow_first(void*, bool all_idle) {
    return boot_tick_may_slow(idle_quiet(all_idle));
}

void pump_audio() {
    static u64 last_us = 0;
    if (hda_ready()) {
        hda_pump(&audio_fill, nullptr, sound_to_play(), &audio_resync);
        audio_device.deliver();
        return;
    }
    const u64 now = clock_us();
    if (!audio_device.active()) {
        last_us = now;
        return;
    }
    constexpr u64 kRate = 48000;
    const u64 frames = (now - last_us) * kRate / 1000000;
    if (frames != 0) {
        audio_device.pump_discard(static_cast<u32>(frames < 4096 ? frames : 4096));
        last_us = now;
    }
}

void report_audio() {
    if (!hda_ready()) {
        return;
    }
    const u64 now = clock_us();
    if (audio_span_start_us != 0 && now - audio_span_start_us < 1000000) {
        return;
    }
    audio_span_start_us = now;
    audio_figures = audio_meter.take(hda_take_counters(),
                                     amiga_hardware.custom().paula().counters() +
                                         hardware_mixer.counters());
    audio_figures_known = true;
    if (audio_figures_active(audio_figures)) {
        char line[kAudioLineBytes];
        format_audio_line(audio_figures, line, sizeof line);
        monitor_log(line);
    }
}

}

using namespace amiga;

// Called on any processor's tick with interrupts off, because the boot
// processor's own tick can be held up in a handler for 100 ms and more. A
// pump more than kHdaTickPumpUs late renders the whole mix here: audio.device
// and Paula hold their locks with interrupts off and HdaPumpTurn keeps the
// tick out of a pump it interrupted, so this is safe on one processor too.
// Replies wait for the next poll in task context, and every tick watches the
// stream.
void m68k_audio_tick() {
    if (!hda_ready()) {
        return;
    }
    if (hda_pump_late(clock_us(), hda_last_pump_us())) {
        hda_pump(&audio_fill, nullptr, sound_to_play(), &audio_resync);
    }
    hda_watch(clock_us());
}

void set_master_volume(const monitor_prefs::Volume& volume) {
    const u32 level = volume.level < kMasterFull ? volume.level : kMasterFull;
    __atomic_store_n(&master_volume, level | (volume.muted ? kMasterMuted : 0),
                     __ATOMIC_RELAXED);
    __atomic_store_n(&master_chosen, true, __ATOMIC_RELAXED);
}

bool chosen_master_volume(monitor_prefs::Volume& out) {
    out = current_volume();
    return __atomic_load_n(&master_chosen, __ATOMIC_RELAXED);
}

}
