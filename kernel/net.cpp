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

#include "net.hpp"

#include <new>

#include "../common/crypto/wipe.hpp"
#include "../common/devlink/link_settings.hpp"
#include "../common/net/net_settings.hpp"
#include "../common/net/net_stack.hpp"
#include "../common/net/port.hpp"
#include "../common/net/sockets.hpp"
#include "../common/net/wifi_device.hpp"
#include "../common/net/wifi_station.hpp"
#include "../common/random.hpp"
#include "../common/serial.hpp"
#include "bcm57xx.hpp"
#include "boot_framebuffer.hpp"
#include "boot_log.hpp"
#include "boot_store.hpp"
#include "clock.hpp"
#include "devlink.hpp"
#include "iwn4965.hpp"
#include "iwx.hpp"
#include "monitor.hpp"
#include "nap.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "virtio_net.hpp"

namespace hombre {

namespace {

constexpr u64 kPageBytes = 4096;
constexpr u32 kWifiLines = 3;
constexpr u32 kWifiLineBytes = sizeof MonitorNetwork::wifi_lines[0];

constinit VirtioNet virtio_card;
constinit Bcm57xx bcm_card;

// The WiFi side: the radio, the station over it, in pages of its own when
// there is a radio, and the station as a card of the stack. They are used
// only with the stack's lock held.
constinit net::wifi::Radio wifi_radio{};
constinit net::wifi::Station* station = nullptr;
constinit net::wifi::WifiDevice wifi_device{};

// The stack's lock: 0 when free, else the holder's CPU number plus one. A
// tick that finds it held skips its round; a task waits for it.
constinit u32 lock_owner = 0;
constinit bool running = false;
constinit bool has_card = false;
constinit bool has_radio = false;
// The interrupt flag of the task that holds the lock.
constinit u64 held_flags = 0;
constinit u64 last_activity_us = 0;
constinit u64 seen_rx_frames = 0;
constinit u64 seen_tx_frames = 0;
constinit u32 seen_wired_address = 0;
constinit u32 seen_wifi_address = 0;

// The mailbox and the published state are written and read only on the boot
// CPU with interrupts off: by the tick, where the network and the monitor run
// one after the other, so they need no lock.
enum class NetworkChange : u8 { None, Join, Forget };

constinit bool wired_waiting = false;
constinit net::IfaceSettings wired_requested{};
constinit bool wifi_waiting = false;
constinit net::IfaceSettings wifi_requested{};
constinit NetworkChange network_waiting = NetworkChange::None;
constinit net::wifi::Ssid pending_ssid{};
// The passphrase of a join, from net_request until the next tick hands it to
// the station; wiped there.
constinit char pending_passphrase[net::wifi::kPassphraseMax + 1]{};
constinit bool scan_waiting = false;
constinit MonitorNetwork published{};

// The last lines the station logged, for the Network tab: next is the slot
// the next line takes.
constinit char wifi_lines[kWifiLines][kWifiLineBytes]{};
constinit u32 wifi_line_next = 0;
constinit u32 wifi_line_count = 0;

// Settings in force that the boot volume does not hold yet, handed from the
// tick to the disk poll, which may run on another CPU. The count is odd while
// the tick writes, so a reader that sees it odd or changed tries again later.
// A network handed over stays until a save of it ends, and the tick then
// wipes it.
struct Unsaved {
    net::NetSettings settings{};
    bool has_network = false;
    net::wifi::SavedNetwork network{};
};

constinit u32 unsaved_seq = 0;
constinit Unsaved unsaved{};
constinit u32 saved_seq = 0;
// The settings the boot volume held, kept for an interface without a card.
constinit net::NetSettings loaded{};
// The file's text as read, so that lines this kernel does not know are kept.
constinit settings::Text stored_text{};

// The log is to be saved to the boot volume: set by the tick, taken by the
// disk poll.
constinit bool log_save_wanted = false;

#ifdef HOMBRE_IWN_TRACE
// A trace kernel saves the log by itself once WiFi has stayed in a state
// worth looking at for a while, at most once per kTraceSpacingUs.
constexpr u64 kTraceSettleUs = 5000000;
constexpr u64 kTraceSpacingUs = 10000000;
constinit net::wifi::WifiState trace_state = net::wifi::WifiState::NoCard;
constinit u64 trace_since_us = 0;
constinit bool trace_due = false;
constinit u64 trace_saved_us = 0;
constinit bool trace_saved = false;

bool trace_worth_saving(net::wifi::WifiState state) {
    using net::wifi::WifiState;
    return state == WifiState::Connected || state == WifiState::WrongPassword ||
           state == WifiState::CardFailed || state == WifiState::NoFirmware ||
           state == WifiState::SwitchedOff;
}

void trace_save_log(u64 now_us) {
    const net::wifi::WifiState state = published.wifi_radio.state;
    if (state != trace_state) {
        trace_state = state;
        trace_since_us = now_us;
        trace_due = trace_worth_saving(state);
    }
    if (!trace_due || now_us - trace_since_us < kTraceSettleUs ||
        (trace_saved && now_us - trace_saved_us < kTraceSpacingUs)) {
        return;
    }
    trace_due = false;
    trace_saved = true;
    trace_saved_us = now_us;
    __atomic_store_n(&log_save_wanted, true, __ATOMIC_RELEASE);
}
#endif

// Hands over the settings in force, and network, when not null, as the one
// to save.
void hand_over_for_saving(const net::wifi::SavedNetwork* network) {
    __atomic_store_n(&unsaved_seq, unsaved_seq + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    unsaved.settings.wired = has_card ? net::stack_settings(net::Iface::Wired) : loaded.wired;
    unsaved.settings.wifi = has_radio ? net::stack_settings(net::Iface::Wireless) : loaded.wifi;
    if (network != nullptr) {
        unsaved.network = *network;
        unsaved.has_network = true;
    }
    __atomic_store_n(&unsaved_seq, unsaved_seq + 1, __ATOMIC_RELEASE);
}

// Wipes the network handed over once the disk poll has saved it: with the
// counts equal the poll reads nothing more until the next hand-over.
void forget_saved_network() {
    if (!unsaved.has_network ||
        __atomic_load_n(&saved_seq, __ATOMIC_ACQUIRE) != unsaved_seq) {
        return;
    }
    crypto::secure_zero(&unsaved.network, sizeof unsaved.network);
    unsaved.has_network = false;
}

bool try_lock() {
    u32 free = 0;
    return __atomic_compare_exchange_n(&lock_owner, &free, this_cpu().cpu_id + 1, false,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

void unlock() {
    __atomic_store_n(&lock_owner, 0u, __ATOMIC_RELEASE);
}

bool core_locked() {
    return __atomic_load_n(&lock_owner, __ATOMIC_RELAXED) == this_cpu().cpu_id + 1;
}

void stack_failed(const char* message, const char* file, int line) {
    panic_begin();
    serial::write("net: ");
    serial::write(message);
    serial::write(" at ");
    serial::write(file);
    serial::write(":");
    serial::write_dec(static_cast<u32>(line));
    serial::write("\n");
    panic();
}

// The station's log: the serial line, and the last few lines for the
// Network tab.
void wifi_log(const char* line) {
    monitor_log(line);
    char* const slot = wifi_lines[wifi_line_next];
    u32 i = 0;
    for (; i + 1 < kWifiLineBytes && line[i] != '\0'; ++i) {
        slot[i] = line[i];
    }
    slot[i] = '\0';
    wifi_line_next = (wifi_line_next + 1) % kWifiLines;
    if (wifi_line_count < kWifiLines) {
        ++wifi_line_count;
    }
}

// The first wired card that a driver takes: QEMU's virtio-net, then the
// Broadcom controller of real machines. The WiFi simulation keeps the
// virtio-net card for itself.
bool start_wired_card(PhysAllocator& pages, MmioMapper& mmio, net::NetDevice& out) {
    PciAddress address{};
#ifndef HOMBRE_WIFI_SIM
    if (virtio_net_find(address) && virtio_card.init(address, mmio, pages)) {
        out = virtio_card.device();
        return true;
    }
#endif
    if (bcm57xx_find(address) && bcm_card.init(address, mmio, pages)) {
        out = bcm_card.device();
        return true;
    }
    return false;
}

void publish() {
    net::IfaceStatus status[net::kIfaceCount];
    net::stack_status(status);
    if (has_card) {
        published.wired = status[static_cast<u32>(net::Iface::Wired)];
        published.wired_settings = net::stack_settings(net::Iface::Wired);
    }
    if (!has_radio) {
        return;
    }
    published.wifi = status[static_cast<u32>(net::Iface::Wireless)];
    published.wifi_settings = net::stack_settings(net::Iface::Wireless);
    station->status(published.wifi_radio);
    published.network_count =
        station->scan_results(published.networks, net::wifi::kMaxScanEntries);
    for (u32 row = 0; row < kWifiLines; ++row) {
        published.wifi_lines[row][0] = '\0';
    }
    const u32 oldest = (wifi_line_next + kWifiLines - wifi_line_count) % kWifiLines;
    for (u32 row = 0; row < wifi_line_count; ++row) {
        const char* const line = wifi_lines[(oldest + row) % kWifiLines];
        char* const out = published.wifi_lines[row];
        u32 i = 0;
        for (; i + 1 < kWifiLineBytes && line[i] != '\0'; ++i) {
            out[i] = line[i];
        }
        out[i] = '\0';
    }
}

u64 interrupts_off() {
    u64 flags;
    asm volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

void interrupts_back(u64 flags) {
    asm volatile("pushq %0; popfq" : : "r"(flags) : "memory", "cc");
}

}

namespace {

// Notes when frames or socket events last moved, and tells the sockets when
// an interface's address changes. On the boot CPU with the lock held.
void note_activity() {
    const net::IfaceStatus& wired = published.wired;
    const net::IfaceStatus& wifi = published.wifi;
    const u64 rx_frames = wired.rx_frames + wifi.rx_frames;
    const u64 tx_frames = wired.tx_frames + wifi.tx_frames;
    if (rx_frames != seen_rx_frames || tx_frames != seen_tx_frames ||
        net::sock::changes_waiting()) {
        seen_rx_frames = rx_frames;
        seen_tx_frames = tx_frames;
        __atomic_store_n(&last_activity_us, clock_us(), __ATOMIC_RELAXED);
    }
    if (wired.address != seen_wired_address || wifi.address != seen_wifi_address) {
        seen_wired_address = wired.address;
        seen_wifi_address = wifi.address;
        net::sock::note_address_change();
    }
}

void start_sockets(PhysAllocator& pages) {
    const u64 count = (net::sock::kPoolBytes + kPageBytes - 1) / kPageBytes;
    const u64 phys = pages.alloc_pages(count);
    if (phys == 0 ||
        !net::sock::init(pages.to_ptr(phys), net::sock::kPoolBytes,
                         net::sock::StackLock{&net_stack_enter, &net_stack_leave, nullptr})) {
        serial::write("net: no memory for sockets\n");
    }
}

// Binds the station to the radio and gives it to the stack, on or off as
// settings say, looking for the saved network. With the lock held.
bool attach_radio(const net::IfaceSettings& settings, const net::wifi::SavedNetwork& saved) {
    station->attach(wifi_radio, net::wifi::StationHooks{&clock_us, nullptr, &wifi_log});
    station->set_enabled(settings.enabled);
    if (saved.ssid.length != 0) {
        station->restore(saved);
    }
    wifi_device.bind(*station, wifi_radio);
    return net::stack_attach(net::Iface::Wireless, wifi_device.device(), settings);
}

// Puts the waiting requests in force. On the boot CPU with the lock held.
void apply_requests() {
    bool changed = false;
    if (wired_waiting) {
        wired_waiting = false;
        if (has_card) {
            net::stack_configure(net::Iface::Wired, wired_requested);
            changed = true;
        }
    }
    if (wifi_waiting) {
        wifi_waiting = false;
        if (has_radio) {
            net::stack_configure(net::Iface::Wireless, wifi_requested);
            station->set_enabled(wifi_requested.enabled);
            changed = true;
        }
    }
    if (changed) {
        hand_over_for_saving(nullptr);
    }
    if (network_waiting == NetworkChange::Join && has_radio) {
        station->choose(pending_ssid, pending_passphrase);
    } else if (network_waiting == NetworkChange::Forget && has_radio) {
        station->forget();
    }
    network_waiting = NetworkChange::None;
    crypto::secure_zero(pending_passphrase, sizeof pending_passphrase);
    if (scan_waiting) {
        scan_waiting = false;
        if (has_radio) {
            station->request_scan();
        }
    }
}

}

#ifndef HOMBRE_WIFI_SIM
namespace {

constexpr char kFirmware4965Path[] = "firmware/iwlwifi-4965-2.ucode";
constexpr u64 kFirmware4965MostBytes = 262144;
constexpr char kFirmwareAx200Path[] = "firmware/iwlwifi-cc-a0-77.ucode";
constexpr u64 kFirmwareAx200MostBytes = 2'097'152;
constexpr bool kBootBringUp = false;

enum class WifiCard : u8 { None, Iwn4965, Ax200 };

constinit WifiCard wifi_card = WifiCard::None;
constinit Iwn4965 iwn_card;
constinit IwxAx200 iwx_card;

#ifdef HOMBRE_IWN_TRACE
constexpr u64 kShowStickProblemUs = 60'000'000;
char trace_log[BootLogRing::kBytes];

bool starts_with(const char* line, u32 length, const char* prefix) {
    for (u32 i = 0; prefix[i] != '\0'; ++i) {
        if (i >= length || line[i] != prefix[i]) {
            return false;
        }
    }
    return true;
}

// Without the boot volume no log can be saved, so the lines that say why are
// printed again, last, and left on the screen to be photographed.
void show_stick_problem(const BootInfo& info) {
    const u32 bytes = boot_log::copy_newest(trace_log, sizeof trace_log);
    serial::write("\n---- no WiFi firmware: the USB and stick lines ----\n");
    u32 start = 0;
    for (u32 i = 0; i < bytes; ++i) {
        if (trace_log[i] != '\n') {
            continue;
        }
        const char* line = trace_log + start;
        const u32 length = i - start;
        if (starts_with(line, length, "usb:") || starts_with(line, length, "settings:")) {
            for (u32 n = 0; n <= length; ++n) {
                serial::write_char(line[n]);
            }
        }
        start = i + 1;
    }
    serial::write("---- take a photo; the boot goes on in a minute ----\n");
    boot_log::set_screen(make_framebuffer(info));
    boot_log::show();
    sleep_us(kShowStickProblemUs);
    boot_log::stop_drawing();
}
#endif

// The chosen card's firmware from the boot volume, once it is open. Without
// it the radio stays NoFirmware.
bool load_wifi_firmware([[maybe_unused]] const BootInfo& info, PhysAllocator& pages) {
    const char* path = nullptr;
    u64 most_bytes = 0;
    if (wifi_card == WifiCard::Iwn4965) {
        if (!iwn_card.attached()) {
            return false;
        }
        path = kFirmware4965Path;
        most_bytes = kFirmware4965MostBytes;
    } else if (wifi_card == WifiCard::Ax200) {
        if (!iwx_card.attached()) {
            return false;
        }
        path = kFirmwareAx200Path;
        most_bytes = kFirmwareAx200MostBytes;
    } else {
        return false;
    }
    u64 phys = 0;
    u32 bytes = 0;
    if (!boot_store_read_file(path, pages, most_bytes, phys, bytes)) {
        serial::write(wifi_card == WifiCard::Ax200 ? "iwx: no " : "iwn: no ");
        serial::write(path);
        serial::write(" on the boot volume\n");
#ifdef HOMBRE_IWN_TRACE
        show_stick_problem(info);
#endif
        return false;
    }
    if (wifi_card == WifiCard::Iwn4965) {
        iwn_card.take_firmware(pages, phys, bytes);
    } else {
        iwx_card.take_firmware(pages, phys, bytes);
    }
    return true;
}

}

// A card whose attach fails is still the machine's radio, a failed one, so
// that the Network tab says so and the log can be saved to the stick.
bool wifi_radio_start(PhysAllocator& pages, MmioMapper& mmio, net::wifi::Radio& out) {
    PciAddress address{};
    wifi_card = WifiCard::None;
    if (iwn4965_find(address)) {
        wifi_card = WifiCard::Iwn4965;
        iwn_card.attach(address, mmio);
        out = iwn_card.radio();
        return true;
    }
    if (iwx_find(address)) {
        wifi_card = WifiCard::Ax200;
        iwx_card.attach(address, pages, mmio);
        out = iwx_card.radio();
        return true;
    }
    return false;
}

bool wifi_radio_quiesce() {
    switch (wifi_card) {
    case WifiCard::Iwn4965:
        return iwn_card.quiesce();
    case WifiCard::Ax200:
        return iwx_card.quiesce();
    case WifiCard::None:
        return true;
    }
    return true;
}
#endif

void net_start(const BootInfo& info, PhysAllocator& pages, MmioMapper& mmio) {
    net::NetDevice device{};
    has_card = start_wired_card(pages, mmio, device);
    if (!has_card) {
        serial::write("net: no wired card\n");
    }
    has_radio = wifi_radio_start(pages, mmio, wifi_radio);
    if (!has_radio) {
        serial::write("net: no wifi card\n");
    }

    const u64 heap_pages = (net::kLwipHeapBytes + kPageBytes - 1) / kPageBytes;
    const u64 heap_phys = pages.alloc_pages(heap_pages);
    const u64 station_pages = (sizeof(net::wifi::Station) + kPageBytes - 1) / kPageBytes;
    const u64 station_phys = has_radio ? pages.alloc_pages(station_pages) : 0;
    if (has_radio && station_phys == 0) {
        serial::write("net: no memory for wifi\n");
        wifi_radio_quiesce();
        has_radio = false;
    }
    if (has_radio) {
        station = new (pages.to_ptr(station_phys)) net::wifi::Station{};
    }
    if (heap_phys == 0) {
        serial::write("net: no memory for the stack\n");
        virtio_card.quiesce();
        bcm_card.quiesce();
        wifi_radio_quiesce();
        return;
    }

    net::set_port_hooks(net::PortHooks{&clock_us, &random::next_u32, &stack_failed, &core_locked,
                                       &monitor_log});

    net::NetSettings settings{};
    net::wifi::SavedNetwork saved{};
    devlink::LinkSettings link{};
    if (has_card || has_radio) {
        boot_store_open(info, pages, stored_text);
        net::load_settings(stored_text, settings);
        net::load_wifi_network(stored_text, saved);
        devlink::load_settings(stored_text, link);
    }
    devlink_start(info, pages, link);
    crypto::secure_zero(&link, sizeof link);
#ifndef HOMBRE_WIFI_SIM
    if (has_radio) {
        const bool firmware_loaded = load_wifi_firmware(info, pages);
        if constexpr (kBootBringUp) {
            if (wifi_card == WifiCard::Ax200 && firmware_loaded &&
                !iwx_card.mac_ready()) {
                net::wifi::Radio radio = iwx_card.radio();
                const u64 start = clock_us();
                for (;;) {
                    const net::wifi::RadioState state = radio.service(radio.ctx);
                    if (state == net::wifi::RadioState::Ready ||
                        state == net::wifi::RadioState::Failed) {
                        break;
                    }
                    if (clock_us() - start >= 5'000'000) {
                        break;
                    }
                    sleep_us(1000);
                }
            }
        }
        if (wifi_card == WifiCard::Iwn4965) {
            wifi_radio = iwn_card.radio();
        } else if (wifi_card == WifiCard::Ax200) {
            wifi_radio = iwx_card.radio();
        }
    }
#endif
    loaded = settings;

    // The stack logs through the interrupt's queue, so the tick stays out
    // while the first lines go into it.
    bool started = false;
    const u64 flags = interrupts_off();
    if (try_lock()) {
        if (net::stack_init(pages.to_ptr(heap_phys), net::kLwipHeapBytes) &&
            (!has_card || net::stack_attach(net::Iface::Wired, device, settings.wired)) &&
            (!has_radio || attach_radio(settings.wifi, saved))) {
            publish();
            started = true;
            __atomic_store_n(&running, true, __ATOMIC_RELEASE);
        }
        unlock();
    }
    interrupts_back(flags);
    crypto::secure_zero(&saved, sizeof saved);
    if (!started) {
        return;
    }
    if (!has_card && !has_radio) {
        serial::write("net: loopback only\n");
    }
    start_sockets(pages);
}

// The wait is short: the lock is held only by the boot CPU's tick or by
// another task inside one socket call, each with interrupts off and never
// sleeping, so it lasts at most one poll of the stack.
bool net_stack_enter(void*) {
    const u64 flags = interrupts_off();
    while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
        if (try_lock()) {
            held_flags = flags;
            return true;
        }
        __builtin_ia32_pause();
    }
    interrupts_back(flags);
    return false;
}

void net_stack_leave(void*) {
    const u64 flags = held_flags;
    unlock();
    interrupts_back(flags);
}

u64 net_last_activity_us() {
    return __atomic_load_n(&last_activity_us, __ATOMIC_RELAXED);
}

bool net_failsafe_take() {
    // The holder may be this CPU too, in the work the failure cut short.
    return __atomic_exchange_n(&lock_owner, 0u, __ATOMIC_ACQ_REL) != 0;
}

void net_tick() {
    if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE) || !try_lock()) {
        return;
    }
    apply_requests();
    net::stack_poll();
    devlink_tick(clock_us());
    if (has_radio) {
        forget_saved_network();
        net::wifi::SavedNetwork network{};
        if (station->take_saved_network(network)) {
            hand_over_for_saving(&network);
        }
        crypto::secure_zero(&network, sizeof network);
    }
    publish();
    note_activity();
#ifdef HOMBRE_IWN_TRACE
    trace_save_log(clock_us());
#endif
    unlock();
}

namespace {

// Saves the network settings the tick handed over, if any.
void save_network_settings() {
    const u32 seq = __atomic_load_n(&unsaved_seq, __ATOMIC_ACQUIRE);
    if (seq == __atomic_load_n(&saved_seq, __ATOMIC_RELAXED) || (seq & 1) != 0) {
        return;
    }
    Unsaved copy = unsaved;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&unsaved_seq, __ATOMIC_RELAXED) != seq) {
        crypto::secure_zero(&copy, sizeof copy);
        return;
    }
    if (boot_store_state() == BootStoreState::Volume &&
        net::store_settings(copy.settings, stored_text) &&
        (!copy.has_network || net::store_wifi_network(copy.network, stored_text))) {
        boot_store_save(stored_text);
    }
    crypto::secure_zero(&copy, sizeof copy);
    __atomic_store_n(&saved_seq, seq, __ATOMIC_RELEASE);
}

}

void net_poll_save() {
    if (__atomic_exchange_n(&log_save_wanted, false, __ATOMIC_ACQUIRE)) {
        boot_store_save_log();
    }
    save_network_settings();
    devlink_poll_normal(stored_text);
}

bool net_quiesce() {
    __atomic_store_n(&running, false, __ATOMIC_RELEASE);
    // A holder on a stopped CPU never lets go, so the lock is simply taken.
    __atomic_store_n(&lock_owner, this_cpu().cpu_id + 1, __ATOMIC_RELEASE);
    const bool virtio_stopped = virtio_card.quiesce();
    const bool radio_stopped = wifi_radio_quiesce();
    const bool bcm_stopped = bcm_card.quiesce();
    // The next kernel takes over this memory: the WiFi key, the session
    // keys, a key derivation under way and the settings text that holds the
    // key are wiped once no card can write to memory any more.
    if (station != nullptr) {
        station->wipe();
    }
    devlink_quiesce();
    crypto::secure_zero(&stored_text, sizeof stored_text);
    crypto::secure_zero(&unsaved, sizeof unsaved);
    crypto::secure_zero(pending_passphrase, sizeof pending_passphrase);
    return bcm_stopped && virtio_stopped && radio_stopped;
}

void net_snapshot(MonitorNetwork& out) {
    out = published;
    out.saved_on_boot_volume = boot_store_state() == BootStoreState::Volume;
    out.save_failures = boot_store_failures();
    devlink_snapshot(out.devlink);
}

void net_request(const MonitorRequest& request) {
    switch (request.op) {
    case MonitorOp::SetNetwork:
        if (request.iface == static_cast<u8>(net::Iface::Wired)) {
            wired_requested = request.net;
            wired_waiting = true;
        } else if (request.iface == static_cast<u8>(net::Iface::Wireless)) {
            wifi_requested = request.net;
            wifi_waiting = true;
        }
        break;
    case MonitorOp::JoinWifi: {
        crypto::secure_zero(pending_passphrase, sizeof pending_passphrase);
        pending_ssid = request.ssid;
        for (u32 i = 0; i < net::wifi::kPassphraseMax && request.passphrase[i] != '\0'; ++i) {
            pending_passphrase[i] = request.passphrase[i];
        }
        network_waiting = NetworkChange::Join;
        break;
    }
    case MonitorOp::ForgetWifi:
        crypto::secure_zero(pending_passphrase, sizeof pending_passphrase);
        network_waiting = NetworkChange::Forget;
        break;
    case MonitorOp::ScanWifi:
        scan_waiting = true;
        break;
    case MonitorOp::SaveLog:
        __atomic_store_n(&log_save_wanted, true, __ATOMIC_RELEASE);
        break;
    case MonitorOp::DevLinkSet:
    case MonitorOp::DevLinkPair:
    case MonitorOp::DevLinkAnswer:
    case MonitorOp::DevLinkForget:
        devlink_request(request);
        break;
    default:
        break;
    }
}

}
