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

#include "input.hpp"

#include "chipset.hpp"
#include "consoles.hpp"
#include "machine.hpp"

#include "../clock.hpp"
#include "../monitor.hpp"
#include "../percpu.hpp"
#include "../usb_keyboard.hpp"

#include "../../common/hardware/rom_image.hpp"
#include "../../common/hid_rawkey.hpp"
#include "../../common/irq_ring.hpp"
#include "../../common/key_repeat.hpp"
#include "../../common/pointer_trace.hpp"
#include "../../common/serial.hpp"

namespace hombre {

namespace amiga {

namespace {

// The keyboard's usage codes that Ctrl turns into a control character.
constexpr u8 usage_key_c = 0x06;
constexpr u8 usage_key_d = 0x07;
constexpr u8 usage_key_backslash_us = 0x31;
constexpr u8 usage_key_backslash_iso = 0x32;

// The signal Ctrl+D sends.
constexpr u32 sigbreakf_ctrl_d = 1u << 13;
// The raw key codes NewMouse gives a notch of the wheel.
constexpr u8 kWheelUpCode = 0x7A;
constexpr u8 kWheelDownCode = 0x7B;
// The reports one poll takes from the keyboard or the mouse at most.
constexpr u32 poll_budget = 64;

// The mouse buttons the last mouse report held.
constinit u8 raw_mouse_buttons = 0;
// The key slots of the last keyboard report seen.
constinit u8 prev_key_slots[KeyDecoder::kKeySlots]{};
// The one keyboard's decoder.
constinit KeyDecoder typed_decoder{};
// The same reports as Amiga raw key events, for windows that read keys.
constinit RawKeyTracker raw_tracker{};
// The same reports again, for the key that repeats while it is held.
constinit KeyRepeat key_repeat{};
// The report of the keys held at the last tick.
constinit u64 keys_down_now = 0;

// The keyboard, mouse and joystick reach the chips while a boot block has
// them, or a normal program has taken the display or the level 2 vector.
bool chip_input_wanted() {
    if (boot_input_live || cia_resource.keyboard_taken()) {
        return true;
    }
    u32 handler = 0;
    if (machine.mem.read32(kLevel2Vector, handler) && handler != 0 &&
        handler != system_level2_vector && handler != kSystemHandler) {
        return true;
    }
    return program_copper_running();
}

// Whether the system still takes the interrupts of the level whose
// autovector is at vector, system the system's own handler there: no
// program put its own handler there, took every interrupt with INTENA's
// master bit or holds them off with a lasting Disable.
bool system_keeps_level(u32 vector, u32 system) {
    u32 handler = 0;
    if (machine.mem.read32(vector, handler) && handler != 0 && handler != system &&
        handler != kSystemHandler) {
        return false;
    }
    if (interrupt_owner != 0 &&
        (amiga_hardware.custom().intena() & CustomChips::kMasterEnable) == 0) {
        return false;
    }
    return !exec.interrupts_held_off(clock_us());
}

// Whether the system's input.device reads the mouse the chips get as well:
// on an Amiga its vertical blank interrupt takes the moves from JOY0DAT's
// counters and the buttons from CIA-A and POTGO for its handlers and
// Intuition, while a program that shows its own copper list and reads
// JOY0DAT itself leaves that interrupt to the system. A program that takes
// the level 3 autovector or every interrupt has the mouse alone, as has a
// boot block, which has no system to read it.
bool system_reads_chip_mouse() {
    return !boot_input_live && system_keeps_level(kLevel3Vector, system_level3_vector);
}

// The pointer in pixels of the front screen, whatever size its mode has.
i32 pointer_screen_x() {
    return pointer.screen_x(display.mode_width);
}

i32 pointer_screen_y() {
    return pointer.screen_y(display.mode_height);
}

void log_mouse_buttons(const char* prefix, u8 mask, i32 x, i32 y) {
    for (u32 bit = 0; bit < 3; ++bit) {
        if ((mask & (1u << bit)) == 0) {
            continue;
        }
        serial::write(prefix);
        serial::write_dec(bit + 1);
        serial::write(" at ");
        serial::write_dec(static_cast<u64>(x));
        serial::write(",");
        serial::write_dec(static_cast<u64>(y));
        serial::write("\n");
    }
}

// The draw times and poll intervals of a kernel built with HOMBRE_TRACE_POINTER.
PointerTrace pointer_trace;

void draw_moved_pointer() {
    const u64 start_us = kPointerTrace ? clock_us() : 0;
    amiga_display.move_pointer_to(machine, intuition.front_screen(), &shown_pointer_at);
    if constexpr (kPointerTrace) {
        if (pointer_trace.moved(clock_us() - start_us)) {
            char line[PointerTrace::kLineBytes];
            pointer_trace.take_line(line, sizeof(line));
            serial::write(line);
        }
    }
}

void flush_mouse_move() {
    draw_moved_pointer();
    intuition.pointer_event(pointer_screen_x(), pointer_screen_y(), pointer.buttons(), 0, 0, true);
}

void flush_wheel(i32 wheel) {
    if (wheel == 0) {
        return;
    }
    const u32 win = intuition.window_under(pointer_screen_x(), pointer_screen_y());
    for (Console& c : consoles) {
        if (win != 0 && c.open && c.shell.is_open() && c.shell.window() == win) {
            c.shell.scroll_by(3 * wheel);
            return;
        }
    }
    intuition.wheel_event(wheel);
}

// The qualifier bits of the mouse buttons held.
u16 button_qualifier(u8 buttons) {
    u16 q = 0;
    q |= (buttons & kMouseLeft) != 0 ? ndk::IEQUALIFIER_LEFTBUTTON : 0;
    q |= (buttons & kMouseRight) != 0 ? ndk::IEQUALIFIER_RBUTTON : 0;
    q |= (buttons & kMouseMiddle) != 0 ? ndk::IEQUALIFIER_MIDBUTTON : 0;
    return q;
}

// What PeekQualifier reports: the keyboard and the mouse as they are.
void update_peek_qualifier() {
    input_device.set_qualifier(raw_tracker.qualifier() | button_qualifier(raw_mouse_buttons));
}

// The mouse buttons a button code leaves from those held.
u8 buttons_after(u16 code, u8 held) {
    const u16 button = code & ~ndk::IECODE_UP_PREFIX;
    const u8 bit = button == ndk::IECODE_LBUTTON   ? kMouseLeft
                   : button == ndk::IECODE_RBUTTON ? kMouseRight
                   : button == ndk::IECODE_MBUTTON ? kMouseMiddle
                                                   : 0;
    return static_cast<u8>((code & ndk::IECODE_UP_PREFIX) != 0 ? held & ~bit : held | bit);
}

// Posts a change of the pointer's buttons at its place.
void send_pointer_buttons(const PointerState::Update& update) {
    if (update.pressed == 0 && update.released == 0) {
        return;
    }
    intuition.pointer_event(pointer_screen_x(), pointer_screen_y(), pointer.buttons(),
                            update.pressed, update.released, false);
    log_mouse_buttons("mouse: down ", update.pressed, pointer_screen_x(), pointer_screen_y());
    log_mouse_buttons("mouse: up ", update.released, pointer_screen_x(), pointer_screen_y());
}

// A mouse report as input.device's events: a move, each button that
// changed, then the wheel as the raw keys NewMouse gives it, a notch each.
void submit_mouse_sample(const MouseSample& sample) {
    const u16 keys = raw_tracker.qualifier();
    u8 buttons = raw_mouse_buttons;
    if (sample.dx != 0 || sample.dy != 0) {
        InputEventData e{};
        e.ie_class = ndk::IECLASS_RAWMOUSE;
        e.code = ndk::IECODE_NOBUTTON;
        e.qualifier = keys | button_qualifier(buttons) | ndk::IEQUALIFIER_RELATIVEMOUSE;
        e.x = static_cast<i16>(sample.dx);
        e.y = static_cast<i16>(sample.dy);
        input_device.submit(e);
    }
    constexpr struct {
        u8 bit;
        u16 code;
    } kButtons[] = {{kMouseLeft, ndk::IECODE_LBUTTON},
                    {kMouseRight, ndk::IECODE_RBUTTON},
                    {kMouseMiddle, ndk::IECODE_MBUTTON}};
    for (const auto& button : kButtons) {
        if (((sample.buttons ^ buttons) & button.bit) == 0) {
            continue;
        }
        buttons ^= button.bit;
        InputEventData e{};
        e.ie_class = ndk::IECLASS_RAWMOUSE;
        e.code = static_cast<u16>(button.code |
                                  ((buttons & button.bit) == 0 ? ndk::IECODE_UP_PREFIX : 0));
        e.qualifier = keys | button_qualifier(buttons) | ndk::IEQUALIFIER_RELATIVEMOUSE;
        input_device.submit(e);
    }
    for (i32 n = sample.wheel; n != 0; n += n > 0 ? -1 : 1) {
        InputEventData e{};
        e.ie_class = ndk::IECLASS_RAWKEY;
        e.code = n > 0 ? kWheelUpCode : kWheelDownCode;
        e.qualifier = keys | button_qualifier(buttons);
        input_device.submit(e);
    }
}

// A filtered keyboard byte: bytes wait in the console's queue for its shell
// loop or its console input, while scrolling and line editing act at once.
void handle_decoded_byte(Console& c, u8 raw) {
    u8 out = 0;
    const ConsoleKey key = c.filter.feed(raw, out);
    switch (key) {
    case ConsoleKey::Byte:
        key_queue_push(c, out);
        break;
    case ConsoleKey::RowUp:
        c.shell.scroll_by(1);
        break;
    case ConsoleKey::RowDown:
        c.shell.scroll_by(-1);
        break;
    case ConsoleKey::PageUp: {
        const u32 rows = c.shell.rows();
        const i32 step = rows > 1 ? static_cast<i32>(rows - 1) : 0;
        c.shell.scroll_by(step);
        break;
    }
    case ConsoleKey::PageDown: {
        const u32 rows = c.shell.rows();
        const i32 step = rows > 1 ? static_cast<i32>(rows - 1) : 0;
        c.shell.scroll_by(-step);
        break;
    }
    case ConsoleKey::Top:
        c.shell.scroll_to_top();
        break;
    case ConsoleKey::Bottom:
        c.shell.scroll_to_bottom();
        break;
    case ConsoleKey::HistoryUp:
        if (c.line_mode) {
            c.line_editor.history_up();
        }
        break;
    case ConsoleKey::HistoryDown:
        if (c.line_mode) {
            c.line_editor.history_down();
        }
        break;
    case ConsoleKey::CursorLeft:
        if (c.line_mode) {
            c.line_editor.cursor_left();
        }
        break;
    case ConsoleKey::CursorRight:
        if (c.line_mode) {
            c.line_editor.cursor_right();
        }
        break;
    case ConsoleKey::None:
    case ConsoleKey::Swallowed:
        break;
    }
}

bool slots_have_key(const u8* slots, u8 usage) {
    for (usize i = 0; i < KeyDecoder::kKeySlots; ++i) {
        if (slots[i] == usage) {
            return true;
        }
    }
    return false;
}

// Whether the window is a shell's, whose keys go to the shell.
bool is_shell_window(u32 window) {
    for (const Console& c : consoles) {
        if (c.open && c.shell.window() == window) {
            return true;
        }
    }
    return false;
}

// True when the active window reads its keys itself, as IDCMP messages or
// from a console of its own.
bool active_window_reads_keys() {
    const u32 window = intuition.active_window();
    return !is_shell_window(window) && intuition.wants_keys(window);
}

// True when the active window's keys go to a console a program opened on
// it: its Ctrl keys are characters like any other there, not signals to the
// shell the program was started from.
bool active_window_has_console() {
    const u32 window = intuition.active_window();
    return !is_shell_window(window) && intuition.console_has_keys(window);
}

// Whether the keys are being typed into something: the active window, on
// the front screen, is a shell's, has a console, or has a gadget that
// takes keys. The polls keep it for the tick.
constinit bool typing = false;

bool window_takes_typing() {
    const u32 window = intuition.active_window();
    if (window == 0 || intuition.window_screen(window) != intuition.front_screen()) {
        return false;
    }
    return is_shell_window(window) || intuition.console_has_keys(window) ||
           intuition.string_active() || intuition.gadget_has_keys();
}

// A typed byte of a key that is no Ctrl combination: the active console,
// unless its window reads keys as IDCMP messages. A gadget being edited
// takes the raw key instead, so the byte goes nowhere.
void deliver_typed(Console& c, const u8* chars, usize count, bool window_reads_keys) {
    if (intuition.gadget_has_keys() || intuition.string_active()) {
        return;
    }
    if (!window_reads_keys) {
        for (usize k = 0; k < count; ++k) {
            handle_decoded_byte(c, chars[k]);
        }
    }
}

// A newly pressed key under Ctrl: Ctrl+C signals the console's shell
// process, Ctrl+D asks its script to stop, Ctrl+\ ends its console input.
void ctrl_key(Console& c, u8 usage, u8 modifiers) {
    if (usage == usage_key_c) {
        if (c.command_running) {
            exec.signal_task(c.process, sigbreakf_ctrl_c);
        }
    } else if (usage == usage_key_d) {
        c.break_script = true;
        if (c.command_running) {
            exec.signal_task(c.process, sigbreakf_ctrl_d);
        }
    } else if (usage == usage_key_backslash_us || usage == usage_key_backslash_iso ||
               keymap_se(usage, modifiers, false) == '\\') {
        key_queue_push(c, ctrl_backslash);
    }
}

// The keys of a report as input.device's events: the raw key events, then
// each new key the Amiga keyboard has no code for, which only types bytes.
void submit_keys(const u8* report, const RawKeyEvent* events, usize event_count) {
    for (usize k = 0; k < event_count; ++k) {
        InputEventData e{};
        e.ie_class = ndk::IECLASS_RAWKEY;
        e.code = events[k].code;
        e.qualifier = events[k].qualifier | button_qualifier(raw_mouse_buttons);
        input_device.submit(e);
    }
    const u8* slots = report + 2;
    for (usize s = 0; s < KeyDecoder::kKeySlots; ++s) {
        const u8 usage = slots[s];
        if (usage <= 1 || hid_to_amiga(usage) != kNoAmigaKey ||
            slots_have_key(prev_key_slots, usage)) {
            continue;
        }
        u8 seq[KeyDecoder::kMaxBytesPerKey];
        if (KeyDecoder::decode(usage, report[0], false, seq) != 0) {
            input_device.submit_host_key(usage, report[0]);
        }
    }
}

// How many of the reports the tick gave the chips a poll has seen.
constinit u32 chip_key_reports_seen = 0;

// Reports the tick gave the chips that the system's keyboard reads too
// (system_reads_chip_keys), for the tasks' polls to hand to input.device;
// the lock keeps the polls of several processors apart.
struct ChipKeyReport {
    u8 bytes[KeyDecoder::kReportBytes];
};

constinit IrqRing<ChipKeyReport, 16> system_key_reports{};
constinit IrqSpinLock<> system_key_takers{};

// For a task's poll: the oldest report the system's keyboard has yet to
// read; false when there is none or another processor takes one.
bool take_system_key_report(u8 (&report)[KeyDecoder::kReportBytes]) {
    u64 saved = 0;
    if (!system_key_takers.try_lock(this_cpu().cpu_id, saved)) {
        return false;
    }
    ChipKeyReport next{};
    const bool taken = system_key_reports.pop(next);
    system_key_takers.unlock(saved);
    if (taken) {
        __builtin_memcpy(report, next.bytes, sizeof next.bytes);
    }
    return taken;
}

// The keys the system's keyboard has down, as the bytes of the last report
// it took or has yet to take from system_key_reports: the boot processor's
// polls and its tick note each they hand it.
static_assert(KeyDecoder::kReportBytes == sizeof(u64));

constinit u64 system_keys = 0;

void note_system_keys(const u8 (&report)[KeyDecoder::kReportBytes]) {
    u64 bits = 0;
    __builtin_memcpy(&bits, report, sizeof bits);
    __atomic_store_n(&system_keys, bits, __ATOMIC_RELAXED);
}

// For a task's poll while no program has the keyboard's chip: the
// keyboard's next report, which the system's keyboard has from then on.
bool poll_system_keys(u8 (&report)[KeyDecoder::kReportBytes]) {
    if (!usb_keyboard_poll(report)) {
        return false;
    }
    note_system_keys(report);
    return true;
}

// Sends the held key again when its time has come, as input.device's event
// with the repeat qualifier. A repeat waits for the events before it, so
// that a slow handler gets no backlog of them. The monitor's keys do not
// repeat, nor does a key let go while it was open.
void repeat_key() {
    if (monitor_window_open() || !usb_keys_held()) {
        key_repeat.stop();
        return;
    }
    if (input_device.has_pending()) {
        return;
    }
    const u8 usage =
        key_repeat.due(clock_us(), input_device.threshold_us(), input_device.period_us());
    if (usage == 0) {
        return;
    }
    const u8 code = hid_to_amiga(usage);
    if (code != kNoAmigaKey) {
        InputEventData e{};
        e.ie_class = ndk::IECLASS_RAWKEY;
        e.code = code;
        e.qualifier = static_cast<u16>(raw_tracker.qualifier() | kQualRepeat |
                                       (hid_is_keypad(usage) ? kQualNumericPad : 0) |
                                       button_qualifier(raw_mouse_buttons));
        input_device.submit(e);
        return;
    }
    u8 seq[KeyDecoder::kMaxBytesPerKey];
    if (KeyDecoder::decode(usage, key_repeat.modifiers(), false, seq) != 0) {
        input_device.submit_host_key(usage, key_repeat.modifiers());
    }
}

}

constinit MouseFeed<> mouse_feed{};

bool system_reads_chip_keys() {
    if (boot_input_live || (cia_resource.keyboard_taken() && !cia_resource.keyboard_passed_on())) {
        return false;
    }
    return system_keeps_level(kLevel2Vector, system_level2_vector);
}

void follow_chip_input() {
    amiga_hardware.set_chip_input(chip_input_wanted());
}

void follow_pointer() {
    mouse_feed.follow(this_cpu().cpu_id, pointer, !input_device.chain_active());
}

AmigaDisplay::PointerAt shown_pointer_at() {
    const MouseFeed<>::Position shown = mouse_feed.shown();
    const PointerState at(pointer.width(), pointer.height(), shown.x, shown.y);
    return AmigaDisplay::PointerAt{at.screen_x(display.mode_width),
                                   at.screen_y(display.mode_height)};
}

// Puts the pointer at a pixel of the shown mode and sends the move with the
// event's qualifier.
void move_pointer_absolute(i32 x, i32 y, u16 qualifier) {
    pointer.set_mode_position(x, y, display.mode_width, display.mode_height);
    intuition.set_qualifier(qualifier & 0x00FF);
    follow_pointer();
    flush_mouse_move();
}

void poll_mouse() {
    if constexpr (kPointerTrace) {
        pointer_trace.poll(clock_us());
    }
    follow_chip_input();
    usb_mouse_service();
    MouseSample samples[poll_budget];
    const u32 count = mouse_feed.take(this_cpu().cpu_id, &usb_mouse_take, samples, poll_budget);
    const bool chip_input = chip_input_wanted();
    const bool system_reads = !chip_input || system_reads_chip_mouse();
    bool moved = false;
    i32 wheel = 0;
    for (u32 i = 0; i < count; ++i) {
        MouseSample sample = samples[i];
        if (chip_input) {
            amiga_hardware.move_mouse(sample.dx, sample.dy);
        }
        if (!system_reads) {
            // Only the buttons the system has down that went up reach it,
            // so that none stays down for it.
            const u8 held = raw_mouse_buttons;
            sample = MouseSample{};
            sample.buttons = static_cast<u8>(held & samples[i].buttons);
            if (sample.buttons == held) {
                continue;
            }
        }
        if (input_device.chain_active()) {
            submit_mouse_sample(sample);
            raw_mouse_buttons = sample.buttons;
            update_peek_qualifier();
            continue;
        }
        raw_mouse_buttons = sample.buttons;
        update_peek_qualifier();
        const PointerState::Update update = pointer.apply(sample);
        if (update.moved) {
            moved = true;
        }
        wheel += update.wheel;
        if (update.pressed != 0 || update.released != 0) {
            if (moved) {
                flush_mouse_move();
                moved = false;
            }
            if (wheel != 0) {
                flush_wheel(wheel);
                wheel = 0;
            }
            intuition.pointer_event(pointer_screen_x(), pointer_screen_y(), pointer.buttons(),
                                    update.pressed, update.released, false);
            log_mouse_buttons("mouse: down ", update.pressed, pointer_screen_x(),
                              pointer_screen_y());
            log_mouse_buttons("mouse: up ", update.released, pointer_screen_x(),
                              pointer_screen_y());
        }
    }
    follow_pointer();
    if (moved) {
        flush_mouse_move();
    }
    if (wheel != 0) {
        flush_wheel(wheel);
    }
}

void input_event(void*, const InputEventData& e) {
    // input.device's task never waits here for a lock: input behind this event
    // would wait with it.
    const NoWait no_wait(exec);
    if (e.ie_class == InputDevice::kClassHostKey) {
        Console& c = active_console();
        last_active_console = c.index;
        const u8 usage = static_cast<u8>(e.code);
        const u8 modifiers = static_cast<u8>(e.qualifier);
        if ((modifiers & (kModLCtrl | kModRCtrl)) != 0) {
            return;
        }
        u8 seq[KeyDecoder::kMaxBytesPerKey];
        const usize count = KeyDecoder::decode(usage, modifiers, false, seq);
        if (!intuition.gadget_has_keys() && intuition.string_active()) {
            for (usize k = 0; k < count; ++k) {
                intuition.string_key(seq[k]);
            }
        } else {
            deliver_typed(c, seq, count, active_window_reads_keys());
        }
        return;
    }
    if (e.ie_class == ndk::IECLASS_RAWKEY) {
        const u8 code = static_cast<u8>(e.code);
        if (code == kWheelUpCode || code == kWheelDownCode) {
            flush_wheel(code == kWheelUpCode ? 1 : -1);
            return;
        }
        if ((code & kAmigaKeyUp) != 0 &&
            ((code & ~kAmigaKeyUp) == kWheelUpCode || (code & ~kAmigaKeyUp) == kWheelDownCode)) {
            return;
        }
        Console& c = active_console();
        last_active_console = c.index;
        const u16 qualifier = e.qualifier;
        intuition.set_qualifier(qualifier & 0x00FF);
        const bool window_reads_keys = active_window_reads_keys();
        // A menu's command key is Intuition's alone: it types nothing.
        const bool command = intuition.is_command_key(code, qualifier);
        if ((qualifier & kQualControl) != 0 && !command) {
            if ((code & kAmigaKeyUp) == 0 && (qualifier & kQualRepeat) == 0 &&
                !active_window_has_console()) {
                ctrl_key(c, amiga_to_hid(code), hid_modifiers(qualifier));
            }
        } else if (!command) {
            u8 seq[KeyDecoder::kMaxBytesPerKey];
            const usize count = raw_key_bytes(code, qualifier, seq);
            deliver_typed(c, seq, count, window_reads_keys);
        }
        if (command || window_reads_keys || intuition.gadget_has_keys() ||
            intuition.string_active()) {
            intuition.raw_key(code, qualifier);
        }
        return;
    }
    if (e.ie_class == ndk::IECLASS_NEWPOINTERPOS) {
        if (e.subclass == ndk::IEPOINTERPOS_PIXEL) {
            const u32 at = e.address;
            u32 screen = 0;
            u32 raw_x = 0;
            u32 raw_y = 0;
            if (at == 0 || (at & 1) != 0 || !machine.mem.read32(at, screen) ||
                !machine.mem.read16(at + 4, raw_x) || !machine.mem.read16(at + 6, raw_y) ||
                screen == 0) {
                return;
            }
            i32 x = static_cast<i16>(raw_x);
            i32 y = static_cast<i16>(raw_y);
            const bool ok =
                (e.qualifier & ndk::IEQUALIFIER_RELATIVEMOUSE) != 0
                    ? intuition.pointer_move_from_screen(screen, pointer_screen_x(),
                                                         pointer_screen_y(), x, y)
                    : intuition.pointer_from_screen(screen, x, y);
            if (ok) {
                move_pointer_absolute(x, y, e.qualifier);
            }
            return;
        }
        if (e.subclass == ndk::IEPOINTERPOS_TABLET) {
            const u32 at = e.address;
            u32 range_x = 0;
            u32 range_y = 0;
            u32 value_x = 0;
            u32 value_y = 0;
            if (at == 0 || (at & 1) != 0 || !machine.mem.read16(at, range_x) ||
                !machine.mem.read16(at + 2, range_y) || !machine.mem.read16(at + 4, value_x) ||
                !machine.mem.read16(at + 6, value_y)) {
                return;
            }
            i32 x = 0;
            i32 y = 0;
            if (intuition.pointer_from_tablet(static_cast<u16>(range_x),
                                              static_cast<u16>(range_y),
                                              static_cast<u16>(value_x),
                                              static_cast<u16>(value_y), x, y)) {
                move_pointer_absolute(x, y, e.qualifier);
            }
            return;
        }
        return;
    }
    if (e.ie_class == ndk::IECLASS_POINTERPOS) {
        intuition.set_qualifier(e.qualifier & 0x00FF);
        MouseSample sample{};
        sample.buttons = buttons_after(e.code, pointer.buttons());
        send_pointer_buttons(pointer.apply(sample));
        i32 x = e.x;
        i32 y = e.y;
        if ((e.qualifier & ndk::IEQUALIFIER_RELATIVEMOUSE) != 0) {
            x += pointer_screen_x();
            y += pointer_screen_y();
        }
        move_pointer_absolute(x, y, e.qualifier);
        return;
    }
    if (e.ie_class != ndk::IECLASS_RAWMOUSE) {
        return;
    }
    MouseSample sample{};
    sample.buttons = buttons_after(e.code, pointer.buttons());
    sample.dx = e.x;
    sample.dy = e.y;
    const PointerState::Update update = pointer.apply(sample);
    follow_pointer();
    if (update.moved) {
        flush_mouse_move();
    }
    send_pointer_buttons(update);
}

constinit ChipKeyboard chip_keyboard{};
constinit u32 chip_key_reports = 0;

void give_system_keys(const u8 (&report)[KeyDecoder::kReportBytes], bool reads) {
    ChipKeyReport next{};
    if (reads) {
        __builtin_memcpy(next.bytes, report, sizeof next.bytes);
    } else {
        const u64 bits = __atomic_load_n(&system_keys, __ATOMIC_RELAXED);
        ChipKeyReport held{};
        __builtin_memcpy(held.bytes, &bits, sizeof held.bytes);
        next.bytes[0] = held.bytes[0] & report[0];
        for (usize s = 0; s < KeyDecoder::kKeySlots; ++s) {
            const u8 key = held.bytes[2 + s];
            next.bytes[2 + s] = key != 0 && slots_have_key(report + 2, key) ? key : 0;
        }
        if (__builtin_memcmp(next.bytes, held.bytes, sizeof next.bytes) == 0) {
            return;
        }
    }
    if (system_key_reports.push(next)) {
        note_system_keys(next.bytes);
    }
}

void feed_chip_keys_from_tick() {
    if (!chip_input_wanted()) {
        return;
    }
    const bool system_reads = system_reads_chip_keys();
    u8 report[KeyDecoder::kReportBytes];
    u32 taken = 0;
    for (; taken < poll_budget && usb_keyboard_take_from_interrupt(report); ++taken) {
        u8 keys[KeyDecoder::kReportBytes];
        chip_keyboard.feed(report, amiga_hardware, keys, cia_resource.keyboard_passed_on());
        give_system_keys(keys, system_reads);
    }
    if (taken != 0) {
        __atomic_fetch_add(&chip_key_reports, taken, __ATOMIC_RELEASE);
        post_program_interrupt();
    }
}

void follow_typing() {
    __atomic_store_n(&typing, window_takes_typing(), __ATOMIC_RELAXED);
}

void mirror_keyboard_stick() {
    u8 report[KeyDecoder::kReportBytes]{};
    // What the keyboards hold, not what the last queued report says: while
    // nothing takes the reports, the later ones are lost.
    usb_keys_down(report);
    u64 held = 0;
    __builtin_memcpy(&held, report, sizeof held);
    __atomic_store_n(&keys_down_now, held, __ATOMIC_RELAXED);
    if (chip_input_wanted() && !cia_resource.keyboard_passed_on()) {
        return;
    }
    const bool stick = chip_keyboard.joystick_enabled() && !monitor_window_open() &&
                       !__atomic_load_n(&typing, __ATOMIC_RELAXED);
    ChipKeyboard::move_stick(stick ? ChipKeyboard::stick_of(report) : u8{0}, amiga_hardware);
}

void wake_for_chip_keys() {
    const u32 reports = __atomic_load_n(&chip_key_reports, __ATOMIC_ACQUIRE);
    if (reports == chip_key_reports_seen) {
        return;
    }
    chip_key_reports_seen = reports;
    if (cia_resource.keyboard_taken()) {
        exec.wake_interrupts();
    }
}

// Reads the keyboard and routes each decoded byte to the active console:
// Ctrl+C signals that console's shell process, Ctrl+\ ends its console
// input, and every other byte waits for the console's reader or line editor.
// A window that reads keys as IDCMP messages gets raw key events instead of
// the bytes.
void poll_keys() {
    follow_chip_input();
    if (!boot_input_live) {
        follow_typing();
    }
    if (!usb_keyboard_possible()) {
        return;
    }
    // The boot processor's tick takes the keys to the chips meanwhile, and
    // leaves those the system's keyboard reads as well here, before the
    // keyboard's own.
    const bool chip_input = chip_input_wanted();
    u8 report[KeyDecoder::kReportBytes];
    for (u32 i = 0; i < poll_budget && (take_system_key_report(report) ||
                                         (!chip_input && poll_system_keys(report)));
         ++i) {
        Console& c = active_console();
        last_active_console = c.index;
        const bool ctrl = (report[0] & (kModLCtrl | kModRCtrl)) != 0;
        const u8* slots = report + 2;
        u8 chars[KeyDecoder::kKeySlots * KeyDecoder::kMaxBytesPerKey];
        const usize count = typed_decoder.feed(report, chars, sizeof(chars));
        RawKeyEvent events[RawKeyTracker::kMaxEvents];
        const usize event_count = raw_tracker.feed(report, events, RawKeyTracker::kMaxEvents);
        for (usize k = 0; k < event_count && !boot_input_live; ++k) {
            keyboard_device.key(events[k].code, events[k].qualifier);
        }
        key_repeat.feed(report, clock_us());
        update_peek_qualifier();
        if (input_device.chain_active()) {
            submit_keys(report, events, event_count);
            for (usize s = 0; s < KeyDecoder::kKeySlots; ++s) {
                prev_key_slots[s] = slots[s];
            }
            continue;
        }
        intuition.set_qualifier(raw_tracker.qualifier());
        const bool window_reads_keys = active_window_reads_keys();
        // A menu's command key is Intuition's alone: it types nothing.
        bool commands[RawKeyTracker::kMaxEvents]{};
        bool command = false;
        for (usize k = 0; k < event_count; ++k) {
            commands[k] = intuition.is_command_key(events[k].code, events[k].qualifier);
            command = command || (commands[k] && (events[k].code & kAmigaKeyUp) == 0);
        }
        if (ctrl && !command) {
            const bool to_console = active_window_has_console();
            for (usize s = 0; s < KeyDecoder::kKeySlots; ++s) {
                const u8 usage = slots[s];
                if (to_console || usage == 0 || slots_have_key(prev_key_slots, usage)) {
                    continue;
                }
                ctrl_key(c, usage, report[0]);
            }
        } else if (!command) {
            deliver_typed(c, chars, count, window_reads_keys);
        }
        const bool to_window =
            intuition.gadget_has_keys() || intuition.string_active() || window_reads_keys;
        for (usize k = 0; k < event_count; ++k) {
            if (to_window || commands[k]) {
                intuition.raw_key(events[k].code, events[k].qualifier);
            }
        }
        for (usize s = 0; s < KeyDecoder::kKeySlots; ++s) {
            prev_key_slots[s] = slots[s];
        }
    }
    repeat_key();
}

// The keys held at the last tick, as the 16 bytes of keyboard.device's
// matrix: key n is bit n & 7 of byte n >> 3, 1 for down.
void held_key_matrix(void*, u8 (&matrix)[16]) {
    const u64 held = __atomic_load_n(&keys_down_now, __ATOMIC_RELAXED);
    u8 report[KeyDecoder::kReportBytes];
    __builtin_memcpy(report, &held, sizeof report);
    RawKeyTracker keys;
    RawKeyEvent events[RawKeyTracker::kMaxEvents];
    const usize count = keys.feed(report, events, RawKeyTracker::kMaxEvents);
    __builtin_memset(matrix, 0, sizeof matrix);
    for (usize k = 0; k < count; ++k) {
        if ((events[k].code & kAmigaKeyUp) == 0) {
            matrix[events[k].code >> 3] |= static_cast<u8>(1u << (events[k].code & 7));
        }
    }
}

}

}
