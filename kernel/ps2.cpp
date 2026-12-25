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

#include "ps2.hpp"

#include "boot_log.hpp"
#include "clock.hpp"
#include "amiga/run.hpp"

#include "../common/port_io.hpp"
#include "../common/ps2_keyboard.hpp"
#include "../common/ps2_mouse.hpp"
#include "../common/serial.hpp"

namespace hombre {

namespace {

constexpr u16 kDataPort = 0x60;
// Read: the status. Write: a command to the controller.
constexpr u16 kStatusPort = 0x64;

constexpr u8 kOutputFull = 0x01;
constexpr u8 kInputFull = 0x02;
constexpr u8 kFromMouse = 0x20;
// A parity error or a timeout on the line from the device.
constexpr u8 kLineError = 0xC0;

constexpr u8 kReadConfig = 0x20;
constexpr u8 kWriteConfig = 0x60;
constexpr u8 kDisableMouse = 0xA7;
constexpr u8 kEnableMouse = 0xA8;
constexpr u8 kTestMouse = 0xA9;
constexpr u8 kSelfTest = 0xAA;
constexpr u8 kTestKeyboard = 0xAB;
constexpr u8 kDisableKeyboard = 0xAD;
constexpr u8 kEnableKeyboard = 0xAE;
constexpr u8 kToMouse = 0xD4;

// The configuration byte: the interrupt enables of the two ports, the
// clock-disable bits of the two ports, and the translation of the keyboard's
// scancode set 2 into set 1.
constexpr u8 kConfigInterrupts = 0x03;
constexpr u8 kConfigKeyboardClockOff = 0x10;
constexpr u8 kConfigMouseClockOff = 0x20;
constexpr u8 kConfigTranslate = 0x40;

constexpr u8 kSelfTestPassed = 0x55;
constexpr u8 kPortTestPassed = 0x00;

// Device commands and replies.
constexpr u8 kAck = 0xFA;
constexpr u8 kResend = 0xFE;
constexpr u8 kReset = 0xFF;
constexpr u8 kEnableScanning = 0xF4;
constexpr u8 kSetDefaults = 0xF6;
constexpr u8 kGetId = 0xF2;
constexpr u8 kSetRate = 0xF3;
constexpr u8 kResetPassed = 0xAA;

constexpr u8 kWheelMouseId = 3;

// How long each kind of wait lasts at most, in microseconds.
constexpr u32 kCommandUs = 100'000;
constexpr u32 kAckUs = 100'000;
constexpr u32 kSelfTestUs = 500'000;
constexpr u32 kDeviceResetUs = 1'000'000;
constexpr u32 kFlushLimit = 64;
constexpr u32 kResendLimit = 3;
constexpr u32 kBytesPerPump = 16;

// A wait that ends by the clock and, with no clock yet or a slow port, by
// the count of its looks: each look is a port read, which takes about a
// microsecond.
class Wait {
public:
    explicit Wait(u32 us)
        : deadline_(deadline_in_us(us)), timed_(clock_us() != 0), limit_(us + 100) {}

    // Whether to look once more, after a short pause.
    bool more() {
        if (++looks_ > limit_) {
            return false;
        }
        if (timed_) {
            if (expired(deadline_)) {
                return false;
            }
            delay_us(2);
        }
        return true;
    }

private:
    Deadline deadline_;
    bool timed_;
    u32 limit_;
    u32 looks_ = 0;
};

enum class Source { Keyboard, Mouse };

u8 status() {
    return inb(kStatusPort);
}

void write_hex2(u8 value) {
    constexpr char digits[] = "0123456789abcdef";
    serial::write_char(digits[value >> 4]);
    serial::write_char(digits[value & 0xF]);
}

void log_hex(const char* before, u8 value, const char* after) {
    serial::write("ps2: ");
    serial::write(before);
    serial::write("0x");
    write_hex2(value);
    serial::write(after);
    serial::write_char('\n');
}

void log(const char* text) {
    serial::write("ps2: ");
    serial::write(text);
    serial::write_char('\n');
}

bool wait_input_empty() {
    Wait wait(kCommandUs);
    do {
        if ((status() & kInputFull) == 0) {
            return true;
        }
    } while (wait.more());
    return false;
}

bool write_command(u8 command) {
    if (!wait_input_empty()) {
        return false;
    }
    outb(kStatusPort, command);
    return true;
}

bool write_data(u8 value) {
    if (!wait_input_empty()) {
        return false;
    }
    outb(kDataPort, value);
    return true;
}

// Reads one byte the controller or a device has. A byte of the wrong
// source or with a line error is thrown away: while the devices start up,
// a key pressed or a mouse nudged is not worth a protocol of its own.
bool read_byte(u8& out, u32 timeout_us, bool any, Source source) {
    Wait wait(timeout_us);
    do {
        const u8 state = status();
        if (state == 0xFF || (state & kOutputFull) == 0) {
            continue;
        }
        const u8 value = inb(kDataPort);
        const Source from = (state & kFromMouse) != 0 ? Source::Mouse : Source::Keyboard;
        if ((state & kLineError) == 0 && (any || from == source)) {
            out = value;
            return true;
        }
    } while (wait.more());
    return false;
}

void flush() {
    for (u32 i = 0; i < kFlushLimit; ++i) {
        const u8 state = status();
        if (state == 0xFF || (state & kOutputFull) == 0) {
            return;
        }
        (void)inb(kDataPort);
    }
}

bool controller_reply(u8 command, u8& reply, u32 timeout_us) {
    return write_command(command) && read_byte(reply, timeout_us, true, Source::Keyboard);
}

bool read_config(u8& config) {
    return controller_reply(kReadConfig, config, kCommandUs);
}

bool write_config(u8 config) {
    return write_command(kWriteConfig) && write_data(config);
}

// Sends a byte to a device and waits for its acknowledge, asking again when
// the device wants it resent.
bool device_write(Source device, u8 value) {
    for (u32 attempt = 0; attempt < kResendLimit; ++attempt) {
        if (device == Source::Mouse && !write_command(kToMouse)) {
            return false;
        }
        if (!write_data(value)) {
            return false;
        }
        Wait wait(kAckUs);
        while (true) {
            u8 reply = 0;
            if (!read_byte(reply, kAckUs, false, device)) {
                return false;
            }
            if (reply == kAck) {
                return true;
            }
            if (reply == kResend) {
                break;
            }
            // Anything else is a key or a movement from before: look on.
            if (!wait.more()) {
                return false;
            }
        }
    }
    return false;
}

bool device_write2(Source device, u8 command, u8 argument) {
    return device_write(device, command) && device_write(device, argument);
}

// Decoders and the reports they hold for a queue that is full.
constinit Ps2KeyDecoder key_decoder{};
constinit Ps2MouseDecoder mouse_decoder{};
constinit bool keyboard_up = false;
constinit bool mouse_up = false;
constinit bool key_pending = false;
constinit u8 key_report[8] = {};
constinit bool mouse_pending = false;
constinit u8 mouse_report[4] = {};
// Set once the devices are up; the pump does nothing before.
constinit bool active = false;
constinit bool pumping = false;

// The controller itself: the ports off, the configuration with the
// interrupts off and the translation on, the self-test and the port tests.
// False when there is no controller; the ports found are set.
struct Ports {
    bool keyboard;
    bool mouse;
};

bool start_controller(Ports& ports) {
    const u8 first = status();
    if (first == 0xFF) {
        // A bus with nothing on it reads all ones.
        return false;
    }
    if (!write_command(kDisableKeyboard) || !write_command(kDisableMouse)) {
        return false;
    }
    flush();
    u8 config = 0;
    if (!read_config(config)) {
        return false;
    }
    const u8 quiet = static_cast<u8>((config & ~kConfigInterrupts) | kConfigTranslate);
    write_config(quiet);

    bool passed = false;
    for (u32 attempt = 0; attempt < 3 && !passed; ++attempt) {
        u8 result = 0;
        if (!controller_reply(kSelfTest, result, kSelfTestUs)) {
            log("self-test timed out");
            continue;
        }
        passed = result == kSelfTestPassed;
        if (!passed) {
            log_hex("self-test failed (", result, ")");
        }
    }
    if (!passed) {
        log("carrying on without a passed self-test");
    }
    // The self-test resets the configuration on some controllers.
    write_config(quiet);

    ports.keyboard = false;
    ports.mouse = false;
    u8 result = 0;
    if (controller_reply(kTestKeyboard, result, kCommandUs)) {
        ports.keyboard = result == kPortTestPassed;
        if (!ports.keyboard) {
            log_hex("keyboard port test failed (", result, ")");
        }
    } else {
        log("keyboard port test timed out");
    }
    if (controller_reply(kTestMouse, result, kCommandUs)) {
        ports.mouse = result == kPortTestPassed;
        if (!ports.mouse) {
            log_hex("mouse port test failed (", result, ")");
        }
    }
    if (ports.keyboard) {
        write_command(kEnableKeyboard);
    }
    if (ports.mouse) {
        write_command(kEnableMouse);
    }
    u8 enabled = quiet;
    if (ports.keyboard) {
        enabled = static_cast<u8>(enabled & ~kConfigKeyboardClockOff);
    }
    if (ports.mouse) {
        enabled = static_cast<u8>(enabled & ~kConfigMouseClockOff);
    }
    write_config(enabled);
    flush();
    return true;
}

bool start_keyboard() {
    flush();
    bool reset = device_write(Source::Keyboard, kReset);
    if (reset) {
        u8 result = 0;
        if (!read_byte(result, kDeviceResetUs, false, Source::Keyboard)) {
            log("keyboard self-test timed out");
        } else if (result != kResetPassed) {
            log_hex("keyboard self-test failed (", result, ")");
        }
    } else {
        log("keyboard did not answer a reset");
    }
    flush();
    if (!device_write(Source::Keyboard, kEnableScanning)) {
        log("no keyboard");
        return false;
    }
    log("keyboard ok");
    return true;
}

bool start_mouse() {
    flush();
    if (!device_write(Source::Mouse, kReset)) {
        log("no mouse");
        return false;
    }
    u8 byte = 0;
    if (!read_byte(byte, kDeviceResetUs, false, Source::Mouse)) {
        log("mouse self-test timed out");
    } else if (byte != kResetPassed) {
        log_hex("mouse self-test failed (", byte, ")");
    } else if (!read_byte(byte, kAckUs, false, Source::Mouse)) {
        log("mouse sent no id after its reset");
    }
    if (!device_write(Source::Mouse, kSetDefaults)) {
        log("mouse refused its defaults");
        return false;
    }
    // The wheel mouse's knock: these three sample rates in a row make a
    // mouse that has a wheel answer the id 3, instead of 0.
    u8 id = 0;
    const bool knocked = device_write2(Source::Mouse, kSetRate, 200) &&
                         device_write2(Source::Mouse, kSetRate, 100) &&
                         device_write2(Source::Mouse, kSetRate, 80);
    if (knocked && device_write(Source::Mouse, kGetId)) {
        if (!read_byte(id, kAckUs, false, Source::Mouse)) {
            id = 0;
        }
    }
    serial::write("ps2: mouse id ");
    serial::write_dec(id);
    serial::write_char('\n');
    device_write2(Source::Mouse, kSetRate, 100);
    if (!device_write(Source::Mouse, kEnableScanning)) {
        log("mouse refused to start");
        return false;
    }
    mouse_decoder.set_wheel(id == kWheelMouseId);
    return true;
}

// Queues what the decoders gave and the queues had no room for, the mouse
// packets through the filter. False while something still waits.
bool flush_pending(const UsbFilter* filter) {
    while (true) {
        if (key_pending) {
            if (!usb_queue_key_report(key_report)) {
                return false;
            }
            key_pending = false;
        }
        if (!mouse_pending) {
            u8 report[4];
            if (!mouse_decoder.next(report)) {
                return true;
            }
            // What the filter holds back is dropped, as the USB pump drops it.
            if (filter != nullptr && !filter->mouse(report, sizeof report)) {
                continue;
            }
            __builtin_memcpy(mouse_report, report, sizeof report);
            mouse_pending = true;
        }
        if (!usb_queue_mouse_report(mouse_report)) {
            return false;
        }
        mouse_pending = false;
    }
}

// Says which make code the decoder could not hold, a few times a boot: a
// key that never comes up again fills the slots, and the keys after it are
// lost while Shift, a modifier, still works. A line the port cannot take
// now waits for the next byte.
void log_unheld() {
    static constexpr u32 kMostLines = 16;
    static constinit u32 lines = 0;
    static constinit Ps2KeyDecoder::Unheld unheld{};
    static constinit bool pending = false;
    pending = key_decoder.take_unheld(unheld) || pending;
    if (!pending || lines >= kMostLines) {
        return;
    }
    constexpr char digits[] = "0123456789abcdef";
    char line[48];
    u32 at = 0;
    const auto add = [&](const char* text) {
        while (*text != '\0' && at + 1 < sizeof line) {
            line[at++] = *text++;
        }
    };
    add(unheld.extended ? "ps2: code e0 " : "ps2: code ");
    const char hex[] = {digits[unheld.code >> 4], digits[unheld.code & 0xF], '\0'};
    add(hex);
    add(unheld.full ? " not held: six keys down" : " not held: no such key");
    line[at] = '\0';
    if (serial::write_line_from_interrupt(line)) {
        pending = false;
        ++lines;
    }
}

void take_key(u8 byte, const UsbFilter* filter) {
    const bool changed = key_decoder.feed(byte);
    log_unheld();
    if (const auto key = key_decoder.take_volume_key(); key != VolumeKey::None) {
        press_volume_key(key);
    }
    if (!changed) {
        return;
    }
    u8 report[8];
    key_decoder.report(report);
    if (filter == nullptr || filter->key(report)) {
        __builtin_memcpy(key_report, report, sizeof report);
        key_pending = true;
    }
}

// A line error or a byte out of step leaves the decoder not knowing what is
// down: what it held is released and it starts afresh.
void lose_sync(bool from_mouse) {
    if (from_mouse) {
        mouse_decoder.reset();
        return;
    }
    if (key_decoder.reset()) {
        u8 none[8] = {};
        __builtin_memcpy(key_report, none, sizeof none);
        key_pending = true;
    }
}

}

Ps2Result ps2_init() {
    Ports ports{};
    if (!start_controller(ports)) {
        log("no controller");
        return Ps2Result{false, false};
    }
    keyboard_up = ports.keyboard && start_keyboard();
    mouse_up = ports.mouse && start_mouse();
    if (!keyboard_up && !mouse_up) {
        return Ps2Result{false, false};
    }
    usb_attach_ps2(keyboard_up, mouse_up, "ps2: keyboard ready");
    __atomic_store_n(&active, true, __ATOMIC_RELEASE);
    return Ps2Result{keyboard_up, mouse_up};
}

bool ps2_pump(const UsbFilter* filter) {
    if (!__atomic_load_n(&active, __ATOMIC_ACQUIRE) ||
        __atomic_exchange_n(&pumping, true, __ATOMIC_ACQUIRE)) {
        return false;
    }
    bool read_any = false;
    for (u32 count = 0; count < kBytesPerPump; ++count) {
        if (!flush_pending(filter)) {
            break;
        }
        const u8 state = status();
        // All ones is a bus with nothing on it, not a controller with data.
        if (state == 0xFF || (state & kOutputFull) == 0) {
            break;
        }
        const u8 byte = inb(kDataPort);
        read_any = true;
        const bool from_mouse = (state & kFromMouse) != 0;
        if ((state & kLineError) != 0) {
            lose_sync(from_mouse);
        } else if (from_mouse) {
            if (mouse_up) {
                mouse_decoder.feed(byte);
            }
        } else if (keyboard_up) {
            take_key(byte, filter);
        }
    }
    (void)flush_pending(filter);
    __atomic_store_n(&pumping, false, __ATOMIC_RELEASE);
    return read_any;
}

void ps2_failsafe_pump(const UsbFilter* filter) {
    // Whoever was pumping when the machine stopped never finishes.
    __atomic_store_n(&pumping, false, __ATOMIC_RELEASE);
    if (__atomic_load_n(&active, __ATOMIC_ACQUIRE)) {
        ps2_pump(filter);
        return;
    }
    // Before ps2_init the controller is as the firmware left it: the
    // keyboard on, its codes translated to set 1. Mouse bytes are dropped.
    static constinit Ps2KeyDecoder decoder{};
    for (u32 count = 0; count < kBytesPerPump; ++count) {
        const u8 state = status();
        if (state == 0xFF || (state & kOutputFull) == 0) {
            return;
        }
        const u8 byte = inb(kDataPort);
        if ((state & (kFromMouse | kLineError)) != 0 || !decoder.feed(byte)) {
            continue;
        }
        u8 report[8];
        decoder.report(report);
        if (filter != nullptr && filter->key(report)) {
            boot_log::key_report(report);
        }
    }
}

}
