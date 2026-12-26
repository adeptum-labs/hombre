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

#include "monitor.hpp"

#include "../common/chipset_stats.hpp"
#include "../common/core_set.hpp"
#include "../common/format.hpp"
#include "../common/hid_mouse.hpp"
#include "../common/irq_ring.hpp"
#include "../common/libs/pointer_paint.hpp"
#include "../common/monitor/bitmap_surface.hpp"
#include "../common/monitor/level_panel.hpp"
#include "../common/monitor/machine_choice.hpp"
#include "../common/monitor/monitor_hotkey.hpp"
#include "../common/monitor/monitor_paint.hpp"
#include "../common/monitor/monitor_prefs.hpp"
#include "../common/monitor/monitor_ui.hpp"
#include "../common/monitor/monitor_visit.hpp"
#include "../common/per_core.hpp"
#include "../common/port_io.hpp"
#include "../common/serial.hpp"
#include "../common/speed_meter.hpp"
#include "acpi.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "panic.hpp"
#include "ps2.hpp"
#include "task_cores.hpp"
#include "usb_keyboard.hpp"
#include "warm_boot.hpp"

namespace hombre {

namespace {

constexpr u64 kRenderUs = 50000;
// Every cell is drawn again this often, over whatever a draw that was under
// way when the monitor opened has left.
constexpr u64 kRedrawUs = 1000000;
// What a tick may spend drawing; the rest waits for the next.
constexpr u64 kSliceUs = 250;
// How long the tasks have to poll, and so redraw their screen, after the
// monitor closes before the interrupt draws it for them.
constexpr u64 kRestoreUs = 100000;
// How long a level stays on the screen after a press of its keys.
constexpr u64 kPanelUs = 1500000;
// The rows of the window painted and shown in one piece.
constexpr u32 kBandRows = 16;
constexpr u32 kBands = (kMonitorHeight + kBandRows - 1) / kBandRows;
constexpr u32 kLogLineBytes = kChipsetLineBytes;
constexpr u32 kLogLines = 64;
// The tasks the log names, which leaves room in its queue for the rest of a
// report; further ones are counted.
constexpr u32 kLogTasks = 32;
// How often the tasks are looked over for one left waiting.
constexpr u64 kWatchUs = 100000;
// How long after the monitor opens, or the processors that run tasks change,
// the log tells where they run: two of the meter's windows, so that the loads
// are of the time since.
constexpr u64 kReportUs = 2100000;
// The processors whose loads share a line of that.
constexpr u32 kLoadsPerLine = 16;

// A serial line, composed whole: the timer interrupt may only write between
// lines. Too long a line is cut rather than left unterminated.
struct LogLine {
    char text[kLogLineBytes] = {};
    u32 length = 0;

    void add(char c) {
        if (length + 1 < kLogLineBytes) {
            text[length++] = c;
            text[length] = '\0';
        }
    }

    void add(const char* s) {
        for (; *s != '\0'; ++s) {
            add(*s);
        }
    }

    void add_dec(u64 value) { add_number(value, 10); }
    void add_hex(u64 value) { add_number(value, 16); }

    void add_number(u64 value, unsigned base) {
        char digits[21];
        if (format_u64(digits, sizeof digits, value, base) != 0) {
            add(digits);
        }
    }
};

constinit MonitorHost monitor_host{};
constinit CpuMeter cpu_meter{};
// The processors' speeds over the last seconds, one meter each.
constinit PerCore<SpeedMeter> speed_meters;
// Those that ran a task as log_cores looked.
constinit CoreSet running_cores;
constinit MonitorHotkey hotkey{};
// F11, and whether it last asked for the chip set's figures on the screen.
constinit SystemKey figures_key{kUsageF11};
constinit bool figures_wanted = false;
constinit MonitorUi ui{};
constinit MonitorSnapshot snapshot{};
constinit MonitorView view{};
// The pens the window is painted into and those the screen shows, the
// pointer aside.
constinit u8 painted[kMonitorWidth * kMonitorHeight]{};
constinit u8 shown[kMonitorWidth * kMonitorHeight]{};
// A row the screen must be given again although its pens have not changed.
constinit bool stale[kMonitorHeight]{};
constinit u32 colours[256]{};
constinit u32 row_colours[kMonitorWidth]{};
// The pen colours of the default screen: those a task published, under the
// sequence counter, and those this side last took of them. The counter is
// odd while a publish writes.
constinit u32 published_pens[chrome::kDrawInfoPens] = {
    0xAAAAAA, 0x000000, 0x000000, 0xFFFFFF, 0x000000, 0x6688BB,
    0x000000, 0xAAAAAA, 0xFFFFFF, 0x000000, 0xFFFFFF, 0x000000,
};
constinit u32 published_seq = 0;
constinit u32 current_pens[chrome::kDrawInfoPens] = {
    0xAAAAAA, 0x000000, 0x000000, 0xFFFFFF, 0x000000, 0x6688BB,
    0x000000, 0xAAAAAA, 0xFFFFFF, 0x000000, 0xFFFFFF, 0x000000,
};
constinit u32 current_pens_seq = 0;
constinit BitmapSurface bitmap{};
constinit Framebuffer screen{};
constinit MonitorPlacement place{1, 0, 0};
// The monitor's own pointer, in the shape the system has when it opens.
constinit PointerShape shape{};
constinit PointerState pointer{};
constinit MonitorMouseGate mouse_gate{};
// Where the pointer was last drawn, in pixels of the window.
constinit i32 drawn_x = 0;
constinit i32 drawn_y = 0;
constinit bool wanted = false;
constinit bool open = false;
constinit bool restoring = false;
// The level a key has set, whether it is still to be shown, whether the
// bitmap holds its panel, whether that is on the screen, and until when.
constinit PanelLevel panel_level{};
constinit bool panel_due = false;
constinit bool panel_painted = false;
constinit bool panel_shown = false;
constinit u64 panel_until_us = 0;
// The band to paint next; kBands when the window is whole.
constinit u32 band = kBands;
// Input has changed the window since the paint under way began.
constinit bool repaint = false;
constinit u64 next_render_us = 0;
constinit u64 next_redraw_us = 0;
constinit u64 restore_us = 0;
constinit u32 polls_at_close = 0;
// When the snapshot was last taken, or the monitor opened.
constinit u64 taken_us = 0;
constinit u64 next_watch_us = 0;
constinit bool summary_logged = false;
// Whether the log has told, since the monitor opened, of a lock that stayed
// busy.
constinit bool busy_logged = false;
// When to log where the tasks run, 0 for not, and whether one processor alone
// ran them when last looked.
constinit u64 report_us = 0;
constinit bool seen_one_core = false;
// The task Enter asked to see, and whether its registers have been logged.
constinit MonitorRequest inspected{};
constinit bool inspect_logged = false;
// The tab the window showed last, so a change can be logged once.
constinit MonitorUi::Tab last_tab = MonitorUi::Tab::Monitor;
// Lines waiting for the serial port to be between lines.
constinit IrqRing<LogLine, kLogLines> log_lines{};
constinit LogLine log_next{};
constinit bool log_pending = false;
// Whether log_next is still leaving the port, and so has to stay as it is.
constinit bool log_draining = false;

// Writes the lines still waiting, each whole, before a restart or a reset
// that was asked for takes the queue with it.
void flush_log() {
    // The tick takes from the queue as well.
    irq_disable();
    if (log_pending) {
        serial::write_line_before_restart(log_next.text);
        log_pending = false;
    }
    LogLine line;
    while (log_lines.pop(line)) {
        serial::write_line_before_restart(line.text);
    }
}

void log_text(const char* text) {
    LogLine line;
    line.add(text);
    log_lines.push(line);
}

void log_lock_stats() {
    MonitorLockStats stats;
    if (monitor_host.lock_stats == nullptr || !monitor_host.lock_stats(stats)) {
        return;
    }
    LogLine line;
    line.add("monitor: lock taken ");
    line.add_dec(stats.takes);
    line.add(" waited ");
    line.add_dec(stats.waits);
    line.add(" for ");
    line.add_dec(stats.waited_us);
    line.add(" us max ");
    line.add_dec(stats.longest_us);
    line.add(" us irqs off ");
    line.add_dec(stats.irqs_off_waits);
    line.add(" at ");
    line.add_dec(clock_us() / 1000);
    line.add(" ms");
    log_lines.push(line);
}

void watch_tasks(u64 now) {
    // A look the lock is busy for is tried again at the next tick.
    MonitorStranded stranded;
    if (!monitor_watch(monitor_host, now, next_watch_us, kWatchUs, stranded)) {
        return;
    }
    LogLine line;
    line.add("watchdog: task ");
    line.add(stranded.name);
    line.add(" ready for cpu core ");
    line.add_dec(stranded.core);
    line.add(" not run for ");
    line.add_dec(stranded.waited_us / 1000);
    line.add(" ms");
    log_lines.push(line);
}

// What the monitor shows, once per open; a line the full queue has no room
// for is dropped.
// Says how many tasks there are beyond the named ones.
void log_further_tasks(const MonitorSnapshot& out, u32 named) {
    if (out.tasks_total > named) {
        LogLine more;
        more.add("monitor: and ");
        more.add_dec(out.tasks_total - named);
        more.add(" more tasks");
        log_lines.push(more);
    }
}

void log_summary(const MonitorSnapshot& out) {
    LogLine cpus;
    cpus.add("monitor: cpus ");
    cpus.add_dec(out.cpu_count);
    log_lines.push(cpus);

    LogLine memory;
    memory.add("monitor: memory chip ");
    memory.add_dec(out.chip_free >> 20);
    memory.add('/');
    memory.add_dec(out.chip_total >> 20);
    memory.add(" MiB fast ");
    memory.add_dec(out.fast_free >> 20);
    memory.add('/');
    memory.add_dec(out.fast_total >> 20);
    memory.add(" MiB");
    log_lines.push(memory);

    const u32 tasks = out.task_count < kLogTasks ? out.task_count : kLogTasks;
    for (u32 i = 0; i < tasks; ++i) {
        LogLine task;
        task.add("monitor: task ");
        task.add(out.tasks[i].name);
        log_lines.push(task);
    }
    log_further_tasks(out, tasks);
}

// With several processors: which are given tasks, how busy each of those that
// run them is, where each task is and how many run one.
void log_cores(const MonitorSnapshot& out) {
    log_text(out.one_core ? "monitor: tasks on core 0 only" : "monitor: tasks on all cores");
    LogLine loads;
    for (u32 core = 0; core < out.task_cores && core < out.cpu_count; ++core) {
        if (core % kLoadsPerLine == 0) {
            loads = LogLine{};
            loads.add("monitor: core load");
        }
        loads.add(' ');
        loads.add_dec(out.cpus[core].busy_permille / 10);
        if (core % kLoadsPerLine == kLoadsPerLine - 1 || core + 1 == out.task_cores) {
            log_lines.push(loads);
        }
    }
    const u32 tasks =
        out.task_count < MonitorSnapshot::kMaxRows ? out.task_count : MonitorSnapshot::kMaxRows;
    running_cores.clear();
    u32 runners = 0;
    u32 named = 0;
    for (u32 i = 0; i < tasks; ++i) {
        const MonitorTask& task = out.tasks[i];
        if (task.core >= 0 && !running_cores.has(static_cast<u32>(task.core))) {
            running_cores.put(static_cast<u32>(task.core), true);
            ++runners;
        }
        if (named == kLogTasks) {
            continue;
        }
        ++named;
        char core[kMonitorCoreText];
        monitor_core_text(task, core);
        LogLine line;
        line.add("monitor: task ");
        line.add(task.name);
        line.add(" core ");
        line.add(core);
        line.add(" cpu ");
        line.add_dec(task.cpu_permille / 10);
        line.add('.');
        line.add_dec(task.cpu_permille % 10);
        log_lines.push(line);
    }
    log_further_tasks(out, named);
    LogLine line;
    line.add("monitor: ");
    line.add_dec(runners);
    line.add(" of ");
    line.add_dec(out.task_cores);
    line.add(" cores run tasks:");
    running_cores.for_each([&](u32 core) {
        line.add(' ');
        line.add_dec(core);
    });
    log_lines.push(line);
}

void report_cores(u64 now) {
    if (snapshot.one_core != seen_one_core) {
        seen_one_core = snapshot.one_core;
        report_us = now + kReportUs;
    }
    if (snapshot.task_cores > 1 && report_us != 0 && now >= report_us) {
        report_us = 0;
        log_cores(snapshot);
    }
}

u32 backdrop_rgb(MonitorTheme theme);

// Takes the published pen colours when they changed and the read is whole.
bool take_published_pens() {
    const u32 seq = __atomic_load_n(&published_seq, __ATOMIC_ACQUIRE);
    if (seq == current_pens_seq || (seq & 1) != 0) {
        return false;
    }
    u32 pens[chrome::kDrawInfoPens]{};
    for (u32 i = 0; i < chrome::kDrawInfoPens; ++i) {
        pens[i] = __atomic_load_n(&published_pens[i], __ATOMIC_RELAXED);
    }
    if (__atomic_load_n(&published_seq, __ATOMIC_ACQUIRE) != seq) {
        return false;
    }
    for (u32 i = 0; i < chrome::kDrawInfoPens; ++i) {
        current_pens[i] = pens[i];
    }
    current_pens_seq = seq;
    return true;
}

// `how` ends the log line: what closed the window.
void close_monitor(const char* how) {
    wanted = false;
    if (!open) {
        return;
    }
    open = false;
    monitor_host.give_screen();
    restoring = true;
    restore_us = clock_us() + kRestoreUs;
    polls_at_close = monitor_host.polls();
    LogLine line;
    line.add("monitor: closed ");
    line.add(how);
    if (snapshot.running_speed_tenths != 0) {
        line.add(", processor speed ");
        line.add_dec(snapshot.running_speed_tenths / 10);
        line.add('.');
        line.add_dec(snapshot.running_speed_tenths % 10);
        line.add(" MHz");
    }
    log_lines.push(line);
}

// Says, once for each kind of refusal, why F12 opened no window.
void log_no_window(const char* why) {
    static constinit const char* logged = nullptr;
    if (logged == why) {
        return;
    }
    logged = why;
    LogLine line;
    line.add("monitor: F12, but ");
    line.add(why);
    log_lines.push(line);
}

void open_monitor() {
    if (monitor_host.take_screen == nullptr) {
        log_no_window("nothing to open it over yet");
        return;
    }
    if (!monitor_host.take_screen(screen)) {
        log_no_window("no screen to open it on");
        return;
    }
    open = true;
    restoring = false;
    // Taking the screen took the panel away.
    panel_due = false;
    panel_shown = false;
    place = monitor_placement(screen.width(), screen.height());
    const MonitorTheme theme = ui.theme();
    bitmap.init(painted);
    take_published_pens();
    bitmap.set_theme(theme, current_pens, ui.preview_first());
    monitor_palette(colours, theme, current_pens, ui.preview_first());
    screen.fill(backdrop_rgb(theme));
    i32 x = kPointerGridWidth / 2;
    i32 y = kPointerGridHeight / 2;
    u8 buttons = 0;
    shape = kDefaultPointerShape;
    if (monitor_host.pointer != nullptr) {
        monitor_host.pointer(shape, x, y, buttons);
    }
    pointer.init(kPointerGridWidth, kPointerGridHeight, x, y);
    drawn_x = pointer.screen_x(kMonitorWidth);
    drawn_y = pointer.screen_y(kMonitorHeight);
    ui.reset();
    last_tab = ui.tab();
    ui.start_mouse(drawn_x, drawn_y, buttons);
    // The first report after this one starts from the buttons held now.
    pointer.apply(MouseSample{buttons, 0, 0, 0});
    mouse_gate.passes(true, buttons);
    view.count = 0;
    for (bool& row : stale) {
        row = true;
    }
    band = kBands;
    repaint = false;
    next_render_us = 0;
    next_redraw_us = 0;
    summary_logged = false;
    busy_logged = false;
    inspected = MonitorRequest{};
    taken_us = clock_us();
    report_us = taken_us + kReportUs;
    // The tasks must not go on thinking a key or button is held.
    usb_deliver_release();
    log_text("monitor: open");
    log_lock_stats();
}

// Resets the machine by the chipset's reset register, then the keyboard
// controller's reset line, and last by faulting with no handlers left.
[[noreturn]] void reset_machine() {
    constexpr u16 kResetControl = 0xCF9;
    constexpr u8 kHardReset = 0x02;
    constexpr u8 kResetNow = 0x04;
    constexpr u16 kKeyboardCommand = 0x64;
    constexpr u8 kPulseReset = 0xFE;
    // The machine goes down: whoever was writing need not finish.
    serial::take_over();
    serial::write_line_from_interrupt("monitor: machine reset");
    outb(kResetControl, kHardReset);
    outb(kResetControl, kHardReset | kResetNow);
    delay_us(10000);
    outb(kKeyboardCommand, kPulseReset);
    delay_us(10000);
    struct __attribute__((packed)) {
        u16 limit;
        u64 base;
    } const no_handlers{0, 0};
    asm volatile("lidt %0; int3" : : "m"(no_handlers));
    panic();
}

void reset_machine_now() {
    reset_machine();
}

constinit bool reboot_wanted = false;

// Restarts Hombre without a machine reset, keeping the floppy disks (see
// kernel/warm_boot.hpp), or resets the machine where that cannot be done.
[[noreturn]] void reboot() {
    flush_log();
    serial::write_line_before_restart("monitor: reboot");
    warm_boot_restart(&reset_machine_now);
    reset_machine();
}

void log_disk_request(const MonitorRequest& request) {
    LogLine line;
    if (request.op == MonitorOp::MountArchive) {
        line.add("monitor: mount ");
        line.add(request.path);
    } else if (request.op == MonitorOp::UnmountArchive) {
        line.add("monitor: unmount ");
        line.add(request.path);
    } else if (request.op == MonitorOp::CancelUnmount) {
        line.add("monitor: cancel unmount ");
        line.add(request.path);
    } else if (request.op == MonitorOp::Insert) {
        line.add("monitor: insert DF");
        line.add_dec(request.drive);
        line.add(' ');
        line.add(request.path);
    } else {
        line.add("monitor: eject DF");
        line.add_dec(request.drive);
    }
    log_lines.push(line);
}

void relayout();

// The colour around the window: the backdrop pen of a skin that has one,
// else the monitor's pen 0.
u32 backdrop_rgb(MonitorTheme theme) {
    return colours[chrome::has_backdrop(chrome::theme_skin(theme)) ? 4 : 0];
}

// Shows the previews of another page: their pens change, and the window is
// painted again.
void apply_preview_page() {
    bitmap.set_theme(ui.theme(), current_pens, ui.preview_first());
    monitor_palette(colours, ui.theme(), current_pens, ui.preview_first());
    if (open) {
        for (bool& row : stale) {
            row = true;
        }
        band = 0;
        relayout();
    }
}

void set_theme_now(MonitorTheme theme, bool tell_host) {
    panel_painted = false;
    ui.set_theme(theme);
    bitmap.set_theme(theme, current_pens, ui.preview_first());
    monitor_palette(colours, theme, current_pens, ui.preview_first());
    if (open) {
        screen.fill(backdrop_rgb(theme));
        for (bool& row : stale) {
            row = true;
        }
        band = 0;
        relayout();
    }
    if (tell_host && monitor_host.theme != nullptr) {
        monitor_host.theme(theme);
    }
}

bool is_devlink_request(MonitorOp op) {
    return op == MonitorOp::DevLinkSet || op == MonitorOp::DevLinkPair ||
           op == MonitorOp::DevLinkAnswer || op == MonitorOp::DevLinkForget;
}

bool is_network_request(MonitorOp op) {
    return op == MonitorOp::SetNetwork || op == MonitorOp::JoinWifi ||
           op == MonitorOp::ForgetWifi || op == MonitorOp::ScanWifi || is_devlink_request(op);
}

void add_devlink_request(LogLine& line, const MonitorRequest& request) {
    line.add("monitor: devlink ");
    if (request.op == MonitorOp::DevLinkSet) {
        line.add(request.slot != 0 ? "on" : "off");
    } else if (request.op == MonitorOp::DevLinkPair) {
        line.add("pair");
    } else if (request.op == MonitorOp::DevLinkAnswer) {
        line.add(request.slot != 0 ? "yes" : "no");
    } else {
        line.add("remove ");
        line.add_dec(request.slot);
    }
}

// Logs what the Network tab asked for, never the passphrase.
void log_network_request(const MonitorRequest& request) {
    LogLine line;
    if (request.op == MonitorOp::SetNetwork) {
        line.add("monitor: network ");
        line.add(net::iface_name(static_cast<net::Iface>(request.iface)));
        line.add(request.net.enabled ? " on " : " off ");
        line.add(request.net.mode == net::AddressMode::Automatic ? "automatic" : "manual");
    } else if (request.op == MonitorOp::JoinWifi) {
        char name[net::wifi::kSsidBytes + 1];
        net::wifi::format_ssid(request.ssid, name);
        line.add("monitor: wifi join \"");
        line.add(name);
        line.add('"');
    } else if (request.op == MonitorOp::ForgetWifi) {
        line.add("monitor: wifi forget");
    } else if (is_devlink_request(request.op)) {
        add_devlink_request(line, request);
    } else {
        line.add("monitor: wifi search");
    }
    log_lines.push(line);
}

void dispatch_request(const MonitorRequest& request) {
    if (request.op == MonitorOp::Reboot) {
        reboot();
    }
    if (request.op == MonitorOp::Reset) {
        flush_log();
        reset_machine();
    }
    if (request.op == MonitorOp::SetTheme) {
        set_theme_now(static_cast<MonitorTheme>(request.theme), true);
        return;
    }
    if (request.op == MonitorOp::PreviewPage) {
        apply_preview_page();
        return;
    }
    if (request.op == MonitorOp::Close) {
        close_monitor("from the window");
    } else if (request.op == MonitorOp::Inspect) {
        inspected = request;
        inspect_logged = false;
    } else if ((request.op == MonitorOp::Suspend || request.op == MonitorOp::Resume ||
                request.op == MonitorOp::End || request.op == MonitorOp::OneCore ||
                request.op == MonitorOp::AllCores) &&
               monitor_host.rescue != nullptr) {
        if (!monitor_host.rescue(request)) {
            log_text("monitor: request dropped, the queue is full");
        }
    } else if ((request.op == MonitorOp::ListDirectory || request.op == MonitorOp::Insert ||
                request.op == MonitorOp::Eject || request.op == MonitorOp::MountArchive ||
                request.op == MonitorOp::UnmountArchive ||
                request.op == MonitorOp::CancelUnmount) &&
               monitor_host.disk != nullptr) {
        if (request.op != MonitorOp::ListDirectory) {
            log_disk_request(request);
        }
        monitor_host.disk(request);
    } else if (is_network_request(request.op) && monitor_host.network != nullptr) {
        log_network_request(request);
        monitor_host.network(request);
    } else if (request.op == MonitorOp::SaveLog && monitor_host.network != nullptr) {
        monitor_host.network(request);
    } else if (request.op == MonitorOp::SetVolume && monitor_host.volume != nullptr) {
        monitor_host.volume(request.volume, request.muted);
        // Shown, and stepped from, before the next snapshot is taken.
        snapshot.volume = request.volume;
        snapshot.muted = request.muted;
    } else if (request.op == MonitorOp::SetHardware && monitor_host.hardware != nullptr) {
        monitor_host.hardware(request.cpu, request.chipset, request.floppy, request.joystick,
                              request.max_speed);
        // The line a session writes as it starts is written again when the
        // tick changes while it runs.
        if (snapshot.max_speed_live && request.max_speed != snapshot.max_speed_choice) {
            LogLine line;
            line.add(monitor_prefs::speed_line(
                request.max_speed == static_cast<u8>(monitor_prefs::MaxSpeedChoice::On),
                static_cast<monitor_prefs::CpuChoice>(snapshot.running_cpu)));
            log_lines.push(line);
            // A window across the mode change would mix both; the restart
            // runs in the monitor's interrupt, as the snapshot's fill does.
            speed_meters.for_each([](SpeedMeter& meter) { meter.restart(); });
        }
        // Shown, and stepped from, before the next snapshot is taken.
        snapshot.cpu_choice = request.cpu;
        snapshot.chipset_choice = request.chipset;
        snapshot.floppy_choice = request.floppy;
        snapshot.joystick_choice = request.joystick;
        snapshot.max_speed_choice = request.max_speed;
        LogLine line;
        line.add("monitor: hardware cpu=");
        line.add(monitor_prefs::cpu_word(static_cast<monitor_prefs::CpuChoice>(request.cpu)));
        line.add(" chipset=");
        line.add(monitor_prefs::chipset_word(
            static_cast<monitor_prefs::ChipsetChoice>(request.chipset)));
        line.add(" floppy=");
        line.add(monitor_prefs::floppy_word(static_cast<monitor_prefs::FloppyChoice>(request.floppy)));
        line.add(" joystick=");
        line.add(monitor_prefs::joystick_word(
            static_cast<monitor_prefs::JoystickChoice>(request.joystick)));
        line.add(" maxspeed=");
        line.add(monitor_prefs::max_speed_word(
            static_cast<monitor_prefs::MaxSpeedChoice>(request.max_speed)));
        log_lines.push(line);
    }
}

// Carries the request out, then wipes the passphrase a join carries: the
// host has taken its own copy.
void handle_request(MonitorRequest& request) {
    dispatch_request(request);
    wipe_request(request);
}

// Gives the window its parts again, to be painted from the top.
void relayout() {
    ui.layout(snapshot, view);
    if (ui.tab() != last_tab) {
        last_tab = ui.tab();
        log_text(last_tab == MonitorUi::Tab::Settings  ? "monitor: tab settings"
                 : last_tab == MonitorUi::Tab::Network ? "monitor: tab network"
                 : last_tab == MonitorUi::Tab::Hardware ? "monitor: tab hardware"
                 : last_tab == MonitorUi::Tab::Disks   ? "monitor: tab disks"
                                                       : "monitor: tab monitor");
    }
    repaint = true;
}

// Names the keys still held beside F12 when the window opened: a key the
// keyboard never let go of reaches the window as if pressed in it.
void log_held_keys(const u8 (&report)[8]) {
    bool held = report[0] != 0;
    for (u32 i = 2; i < 8; ++i) {
        held = held || report[i] != 0;
    }
    if (!held) {
        return;
    }
    LogLine line;
    line.add("monitor: held with F12: modifiers ");
    line.add_hex(report[0]);
    line.add(", keys");
    for (u32 i = 2; i < 8; ++i) {
        if (report[i] != 0) {
            line.add(" ");
            line.add_hex(report[i]);
        }
    }
    log_lines.push(line);
}

bool take_key_report(u8 (&report)[8]) {
    if (figures_key.take(report)) {
        figures_wanted = !figures_wanted;
        log_text(figures_wanted ? "chipset: figures shown" : "chipset: figures hidden");
    }
    if (hotkey.take(report)) {
        if (open || wanted) {
            close_monitor("by F12");
        } else {
            wanted = true;
            open_monitor();
            log_held_keys(report);
        }
        return false;
    }
    if (!open) {
        return true;
    }
    MonitorRequest request = ui.key_report(report, snapshot);
    handle_request(request);
    if (open) {
        relayout();
    }
    return false;
}

void take_mouse_report(const u8* report, u32 length) {
    MouseSample sample{};
    if (!decode_mouse_report(report, length, sample)) {
        return;
    }
    const u8 held = pointer.buttons();
    pointer.apply(sample);
    const MonitorMouse state{pointer.screen_x(kMonitorWidth), pointer.screen_y(kMonitorHeight),
                             sample.buttons, sample.wheel, clock_us()};
    MonitorRequest request = ui.mouse(state, snapshot, view);
    handle_request(request);
    // A move with no button held changes nothing but the pointer.
    if (open && (request.op != MonitorOp::None || held != 0 || sample.buttons != 0 ||
                 sample.wheel != 0)) {
        relayout();
    }
}

bool mouse_report_passes(const u8* report, u32 length) {
    const bool passes = mouse_gate.passes(open, static_cast<u8>(report[0] & 7u));
    if (open) {
        take_mouse_report(report, length);
    }
    return passes;
}

// F12 and the window see every report before anything else does.
constexpr UsbFilter kInputFilter{&take_key_report, &mouse_report_passes};

// The processors that run tasks, by their numbers, then the machine's others,
// which are off.
void fill_cpus(MonitorSnapshot& out) {
    u32 count = 0;
    u32 fastest = 0;
    while (count < task_cores_count() && count < out.cpus.size()) {
        MonitorCpu cpu{count, true, cpu_meter.busy_permille(count)};
        if (monitor_host.cycles != nullptr) {
            u64 run = 0;
            u64 paced = 0;
            monitor_host.cycles(count, run, paced);
            cpu.speed_tenths =
                speed_meters[count].update(run, paced, clock_us(), cpu.busy_permille);
            if (cpu.speed_tenths > fastest) {
                fastest = cpu.speed_tenths;
            }
        }
        out.cpus[count] = cpu;
        ++count;
    }
    out.running_speed_tenths = fastest;
    const AcpiProcessorList& cpus = acpi_processors();
    // As a rule they are all shown by now, without a search for each.
    for (u32 i = 0; count < cpus.count() && i < cpus.count() && count < out.cpus.size(); ++i) {
        if (!task_cores_include(cpus.processors[i].apic_id)) {
            out.cpus[count] = MonitorCpu{count, false, 0};
            ++count;
        }
    }
    out.cpu_count = count;
}

void fill_task_cpu(MonitorSnapshot& out) {
    const u32 count = out.task_count < MonitorSnapshot::kMaxRows ? out.task_count
                                                                 : MonitorSnapshot::kMaxRows;
    for (u32 i = 0; i < count; ++i) {
        MonitorTask& task = out.tasks[i];
        task.cpu_permille = cpu_meter.task_permille(task.slot, task.task_addr);
    }
}

void log_inspect(const MonitorInspect& out) {
    LogLine line;
    line.add("monitor: inspect ");
    line.add(out.name);
    line.add(" pc=");
    line.add_hex(out.pc);
    if (out.native[0] != '\0') {
        line.add(" in ");
        line.add(out.native);
    }
    log_lines.push(line);
}

void inspect_task(const TrapFrame& frame) {
    if (inspected.op != MonitorOp::Inspect || monitor_host.inspect == nullptr) {
        return;
    }
    monitor_host.inspect(inspected.slot, inspected.task_addr, frame, snapshot.inspect);
    if (snapshot.inspect.valid && !inspect_logged) {
        inspect_logged = true;
        log_inspect(snapshot.inspect);
    }
}

// Asks the machine how it is and lays the window out to match. While another
// processor keeps the system's lock, the tasks alone are asked for, and the
// rest of the snapshot taken last is shown again; false, with nothing done,
// until the lock has been busy that long.
bool refresh_window(u64 now, const TrapFrame& frame) {
    if (take_published_pens()) {
        bitmap.set_theme(ui.theme(), current_pens, ui.preview_first());
        monitor_palette(colours, ui.theme(), current_pens, ui.preview_first());
        screen.fill(backdrop_rgb(ui.theme()));
        for (bool& row : stale) {
            row = true;
        }
        band = 0;
    }
    snapshot.archive_first = ui.archive_first();
    const MonitorRead read = monitor_read(monitor_host, snapshot, now - taken_us,
                                          [&frame] { inspect_task(frame); });
    if (read == MonitorRead::Nothing) {
        return false;
    }
    if (read == MonitorRead::Whole) {
        taken_us = now;
    } else if (!busy_logged) {
        busy_logged = true;
        log_text("monitor: the system stays busy");
    }
    fill_cpus(snapshot);
    fill_task_cpu(snapshot);
    snapshot.uptime_us = now;
    ui.layout(snapshot, view);
    if (now >= next_redraw_us) {
        next_redraw_us = now + kRedrawUs;
        for (bool& row : stale) {
            row = true;
        }
    }
    if (read == MonitorRead::Whole) {
        if (!summary_logged) {
            summary_logged = true;
            seen_one_core = snapshot.one_core;
            log_summary(snapshot);
        }
        report_cores(now);
    }
    return true;
}

// Gives the screen the pixels first to last of a row of the window.
void show_span(u32 row, u32 first, u32 last) {
    const u8* pens = shown + row * kMonitorWidth;
    for (u32 x = first; x <= last; ++x) {
        row_colours[x] = colours[pens[x]];
    }
    screen.put_row(place.left + static_cast<u64>(first) * place.scale,
                   place.top + static_cast<u64>(row) * place.scale, row_colours + first,
                   last - first + 1, place.scale);
}

// Draws the pointer where it was last put, as far as it lies on the rows
// first to last of the window.
void draw_pointer(i32 first, i32 last) {
    const i32 scale = static_cast<i32>(place.scale);
    const i32 left = static_cast<i32>(place.left);
    const i32 top = static_cast<i32>(place.top);
    const Rect clip{left, top + first * scale,
                    left + static_cast<i32>(kMonitorWidth) * scale - 1,
                    top + (last + 1) * scale - 1};
    paint_pointer(shape, left + (drawn_x - shape.hot_x) * scale,
                  top + (drawn_y - shape.hot_y) * scale, scale, scale, clip,
                  [](i64 x, i64 y, i64 width, i64 height, u32 rgb) {
                      screen.fill_rect(static_cast<u64>(x), static_cast<u64>(y),
                                       static_cast<u64>(width), static_cast<u64>(height), rgb);
                  });
}

void paint_band(u32 index) {
    const u32 first = index * kBandRows;
    const u32 last = first + kBandRows < kMonitorHeight ? first + kBandRows - 1
                                                        : kMonitorHeight - 1;
    bitmap.set_clip(Rect{0, static_cast<i32>(first), static_cast<i32>(kMonitorWidth) - 1,
                         static_cast<i32>(last)});
    paint_monitor(bitmap.surface(), view);
    bool changed = false;
    for (u32 row = first; row <= last; ++row) {
        const usize at = static_cast<usize>(row) * kMonitorWidth;
        if (!stale[row] && __builtin_memcmp(painted + at, shown + at, kMonitorWidth) == 0) {
            continue;
        }
        stale[row] = false;
        __builtin_memcpy(shown + at, painted + at, kMonitorWidth);
        show_span(row, 0, kMonitorWidth - 1);
        changed = true;
    }
    if (changed) {
        draw_pointer(static_cast<i32>(first), static_cast<i32>(last));
    }
}

// Paints bands, from where the last tick stopped, until its time is up.
void paint_slice() {
    const u64 until = clock_us() + kSliceUs;
    while (band < kBands) {
        paint_band(band++);
        if (clock_us() >= until) {
            return;
        }
    }
}

i32 clamp_to(i32 value, i32 side) {
    return value < 0 ? 0 : value >= side ? side - 1 : value;
}

// Uncovers what the pointer was over and draws it where it is now.
void move_pointer() {
    const i32 x = pointer.screen_x(kMonitorWidth);
    const i32 y = pointer.screen_y(kMonitorHeight);
    if (x == drawn_x && y == drawn_y) {
        return;
    }
    constexpr i32 kWidth = static_cast<i32>(kMonitorWidth);
    constexpr i32 kHeight = static_cast<i32>(kMonitorHeight);
    const i32 old_left = drawn_x - shape.hot_x;
    const i32 old_top = drawn_y - shape.hot_y;
    const i32 first = clamp_to(old_left, kWidth);
    const i32 last = clamp_to(old_left + shape.width - 1, kWidth);
    const i32 bottom = clamp_to(old_top + shape.height - 1, kHeight);
    drawn_x = x;
    drawn_y = y;
    for (i32 row = clamp_to(old_top, kHeight); row <= bottom; ++row) {
        show_span(static_cast<u32>(row), static_cast<u32>(first), static_cast<u32>(last));
    }
    draw_pointer(0, kHeight - 1);
}

// Paints the panel in the corner of the window's bitmap, which is free while
// the window is closed.
void paint_panel() {
    bitmap.init(painted);
    take_published_pens();
    bitmap.set_theme(ui.theme(), current_pens, ui.preview_first());
    monitor_palette(colours, ui.theme(), current_pens, ui.preview_first());
    bitmap.set_clip(Rect{0, 0, static_cast<i32>(kLevelPanelWidth) - 1,
                         static_cast<i32>(kLevelPanelHeight) - 1});
    layout_level_panel(view, ui.theme(), panel_level);
    paint_monitor(bitmap.surface(), view);
}

bool show_panel() {
    if (!panel_painted) {
        paint_panel();
        panel_painted = true;
    }
    return monitor_host.show_panel(painted, kLevelPanelWidth, kLevelPanelHeight, kMonitorWidth,
                                   colours);
}

// Shows the level a key has set, and takes it away when its time is up. A
// display that is busy is asked again at the next tick.
void run_panel(u64 now) {
    if (monitor_host.show_panel == nullptr) {
        return;
    }
    if (now >= panel_until_us) {
        panel_due = false;
        if (panel_shown && monitor_host.hide_panel()) {
            panel_shown = false;
        }
    } else if (panel_due && show_panel()) {
        panel_due = false;
        panel_shown = true;
    }
}

void show_level(const PanelLevel& level) {
    panel_level = level;
    panel_painted = false;
    panel_until_us = clock_us() + kPanelUs;
    panel_due = !open;
}

void run_monitor(const TrapFrame& frame) {
    if (wanted && !open) {
        open_monitor();
    }
    const u64 now = clock_us();
    if (open) {
        if (band == kBands && (repaint || now >= next_render_us) && refresh_window(now, frame)) {
            repaint = false;
            next_render_us = now + kRenderUs;
            band = 0;
        }
        paint_slice();
        move_pointer();
    } else if (restoring && now >= restore_us) {
        if (monitor_host.polls() != polls_at_close) {
            restoring = false;
        } else if (const MonitorVisit visit(monitor_host); visit.may_read()) {
            restoring = false;
            monitor_host.refresh_screen();
        }
    }
    if (!open) {
        run_panel(now);
    }
}

// Sends a part of the line under way. While a program has the chip set's
// display, a part is over after half a line of its picture, so that one which
// polls the beam keeps its frames; a queue more than half full is sent as fast
// as the port takes it, so that no line is dropped.
void drain_log() {
    u32 budget_us = 0;
    if (monitor_host.half_line_us != nullptr && log_lines.size() <= kLogLines / 2) {
        budget_us = monitor_host.half_line_us();
    }
    const LocalDeadline end = local_deadline_in_us(budget_us);
    log_draining = serial::drain_line(
        [budget_us, end] { return budget_us != 0 && expired(end); });
}

// Each tick takes a line on by one part, or starts the next one.
void write_log() {
    if (!log_draining) {
        if (!log_pending) {
            log_pending = log_lines.pop(log_next);
        }
        if (!log_pending || !serial::start_line(log_next.text)) {
            return;
        }
        log_pending = false;
    }
    drain_log();
}

}

void monitor_set_host(const MonitorHost& host) {
    monitor_host = host;
}

void monitor_reboot() {
    reboot();
}

void monitor_reboot_soon() {
    __atomic_store_n(&reboot_wanted, true, __ATOMIC_RELEASE);
}

void monitor_set_theme(chrome::Theme theme) {
    set_theme_now(static_cast<MonitorTheme>(theme), false);
}

void monitor_set_pens(const u32 pen_rgb[chrome::kDrawInfoPens]) {
    const u32 seq = __atomic_load_n(&published_seq, __ATOMIC_RELAXED);
    __atomic_store_n(&published_seq, seq + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    for (u32 i = 0; i < chrome::kDrawInfoPens; ++i) {
        __atomic_store_n(&published_pens[i], pen_rgb[i], __ATOMIC_RELAXED);
    }
    __atomic_store_n(&published_seq, seq + 2, __ATOMIC_RELEASE);
}

void monitor_log(const char* text) {
    log_text(text);
}

void monitor_log_flush() {
    flush_log();
}

void monitor_show_volume(const Volume& volume) {
    show_level({PanelLevel::Of::Volume, volume.level, volume.muted});
}

void monitor_show_light(u32 percent) {
    show_level({PanelLevel::Of::Light, percent, false});
}

bool monitor_chipset_figures_wanted() {
    return figures_wanted;
}

bool monitor_window_open() {
    return __atomic_load_n(&open, __ATOMIC_RELAXED);
}

void machine_reset_now() {
    reset_machine();
}

bool monitor_reserve_cpus(u32 count) {
    return cpu_meter.reserve_cores(count) && speed_meters.reserve(count) &&
           running_cores.reserve(count) && snapshot.cpus.reserve(count);
}

bool monitor_reserve_task(u32 slot) {
    return cpu_meter.reserve(slot);
}

void monitor_core_tick() {
    u32 core = 0;
    if (monitor_host.current_task == nullptr || !task_cores_self(core)) {
        return;
    }
    i32 slot = -1;
    u32 task = 0;
    const bool let_run = monitor_host.current_task(core, slot, task);
    cpu_meter.sample(core, slot, task, cpu_halted() || !let_run);
}

void monitor_core_slowed(bool slow) {
    u32 core = 0;
    if (task_cores_self(core)) {
        cpu_meter.slowed(core, slow);
    }
}

void monitor_timer_tick(const TrapFrame& frame) {
    usb_pump_from_interrupt(&kInputFilter);
    write_log();
    if (__atomic_load_n(&reboot_wanted, __ATOMIC_ACQUIRE)) {
        reboot();
    }
    if (monitor_host.current_task == nullptr) {
        return;
    }
    watch_tasks(clock_us());
    run_monitor(frame);
}

void monitor_failsafe_start(const MonitorHost& host) {
    // A window that was open when the machine stopped is under the log now,
    // and opens afresh on F12.
    __atomic_store_n(&open, false, __ATOMIC_RELAXED);
    wanted = false;
    restoring = false;
    panel_due = false;
    panel_shown = false;
    band = kBands;
    monitor_host = host;
}

bool monitor_failsafe_key(u8 (&report)[8]) {
    return take_key_report(report);
}

void monitor_failsafe_mouse(const u8* report, u32 length) {
    (void)mouse_report_passes(report, length);
}

void monitor_failsafe_tick() {
    // No task runs, so none is inspected: the frame is never read.
    static constinit TrapFrame none{};
    write_log();
    run_monitor(none);
}

}
