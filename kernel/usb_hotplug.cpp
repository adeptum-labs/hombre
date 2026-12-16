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


#include "usb_hotplug.hpp"

#include "../common/format.hpp"
#include "../common/serial.hpp"
#include "../common/usb_port_watch.hpp"
#include "clock.hpp"
#include "disk.hpp"
#include "ehci.hpp"
#include "usb_keyboard.hpp"
#include "usb_storage.hpp"
#include "usb_volumes.hpp"
#include "xhci.hpp"

namespace hombre {

namespace {

constexpr u32 kMaxControllers = 4;
// Ports beyond these are not watched.
constexpr u32 kMaxWatchedPorts = 32;
constexpr u64 kSampleIntervalUs = 100000;
constexpr u64 kHubSampleIntervalUs = 250000;
// How long a hub that does not answer is left in peace: every request to it
// holds the main loop until it times out.
constexpr u64 kSilentHubIntervalUs = 5000000;
// How long a medium that becomes ready is given between two asks.
constexpr u64 kReadyIntervalUs = 100000;

enum class HostKind : u8 { Xhci, Ehci };

struct HubWatch {
    bool in_use = false;
    bool primed = false;
    u64 next_us = 0;
    xhci::DeviceRoute hub{};
    PortWatch ports[xhci::kMaxHubPorts]{};

    // Member by member: assigning a fresh HubWatch is more than the
    // compiler can take.
    void clear() {
        in_use = false;
        primed = false;
        next_us = 0;
        hub = xhci::DeviceRoute{};
        for (PortWatch& port : ports) {
            port = PortWatch{};
        }
    }
};

struct Host {
    bool primed = false;
    PortWatch ports[kMaxWatchedPorts]{};
    bool overcurrent[kMaxWatchedPorts]{};
    HubWatch hubs[Xhci::kMaxHubs]{};
};

constinit Host xhci_hosts[kMaxControllers]{};
constinit Host ehci_hosts[kMaxControllers]{};

xhci::DeviceRoute root_route(u32 port) {
    xhci::DeviceRoute route{};
    route.root_port = static_cast<u8>(port);
    return route;
}

// One controller, whichever kind. Port indices count from 0 here.
struct HostRef {
    HostKind kind = HostKind::Xhci;
    u32 number = 0;
    Xhci* xhci = nullptr;
    Ehci* ehci = nullptr;
    Host* host = nullptr;

    u32 ports() const {
        const u32 count = xhci != nullptr ? xhci->port_count() : ehci->port_count();
        return count < kMaxWatchedPorts ? count : kMaxWatchedPorts;
    }

    PortSample sample(u32 i) const {
        return xhci != nullptr ? xhci->sample_port(i + 1) : ehci->sample_port(i);
    }

    bool device(const xhci::DeviceRoute& route) const {
        if (xhci != nullptr) {
            return xhci->device_on_route(route);
        }
        if (route.depth != 0 || route.root_port == 0) {
            return false;
        }
        return ehci->port_storage(static_cast<u32>(route.root_port) - 1u) != nullptr;
    }

    const void* storage(const xhci::DeviceRoute& route) const {
        if (xhci != nullptr) {
            return xhci->storage_on_route(route);
        }
        if (route.depth != 0 || route.root_port == 0) {
            return nullptr;
        }
        return ehci->port_storage(static_cast<u32>(route.root_port) - 1u);
    }

    bool detach(const xhci::DeviceRoute& route) const {
        if (xhci != nullptr) {
            return xhci->detach_route(route);
        }
        if (route.depth != 0 || route.root_port == 0) {
            return true;
        }
        return ehci->detach_port(static_cast<u32>(route.root_port) - 1u);
    }

    void retire(const xhci::DeviceRoute& route) const {
        if (xhci != nullptr) {
            xhci->retire_storage(route);
        } else if (route.depth == 0 && route.root_port != 0) {
            ehci->retire_storage(static_cast<u32>(route.root_port) - 1u);
        }
    }

    void reap() const {
        if (xhci != nullptr) {
            xhci->reap_storage();
        } else {
            ehci->reap_storage();
        }
    }

    bool pipe(u32 index, UsbPipe& out) const {
        return xhci != nullptr ? xhci->storage_pipe(index, out)
                               : ehci->storage_pipe(index, out);
    }
};

// A stick being opened, a step per poll.
enum class Stage : u8 { None, Open, Ready, Volumes };

struct Job {
    Stage stage = Stage::None;
    HostKind kind = HostKind::Xhci;
    u32 controller = 0;
    xhci::DeviceRoute route{};
    UsbPipe pipe{};
    u32 number = 0;
    Disk disk{};
    u64 next_us = 0;
};

constinit Job job{};
constinit u64 next_sample_us = 0;

bool host_ref(HostKind kind, u32 n, HostRef& out) {
    out = HostRef{};
    out.kind = kind;
    out.number = n;
    if (kind == HostKind::Xhci) {
        out.xhci = usb_xhci_controller(n);
        out.host = &xhci_hosts[n];
        return out.xhci != nullptr;
    }
    out.ehci = ehci_controller(n);
    out.host = &ehci_hosts[n];
    return out.ehci != nullptr;
}

void write_hex4(u32 value) {
    char text[5];
    const usize count = format_u64(text, sizeof(text), value, 16);
    for (usize i = count; i < 4; ++i) {
        serial::write_char('0');
    }
    serial::write(text);
}

void write_route_path(const xhci::DeviceRoute& route) {
    serial::write_dec(static_cast<u32>(route.root_port));
    for (u32 i = 0; i < static_cast<u32>(route.depth); ++i) {
        serial::write_char('.');
        serial::write_dec((route.route >> (4 * i)) & 0xFu);
    }
}

void write_port(const HostRef& ref, const xhci::DeviceRoute& route) {
    serial::write(ref.kind == HostKind::Xhci ? "usb: xhci " : "usb: ehci ");
    serial::write_dec(ref.number);
    serial::write(" port ");
    write_route_path(route);
    serial::write(": ");
}

void write_line(const HostRef& ref, const xhci::DeviceRoute& route, const char* text) {
    write_port(ref, route);
    serial::write(text);
    serial::write_char('\n');
}

bool job_under(const HostRef& ref, const xhci::DeviceRoute& route) {
    return job.stage != Stage::None && job.kind == ref.kind && job.controller == ref.number &&
           xhci::route_under(job.route, route);
}

void forget_hub_watches(Host& host, const xhci::DeviceRoute& route) {
    for (HubWatch& watch : host.hubs) {
        if (watch.in_use && xhci::route_under(watch.hub, route)) {
            watch.clear();
        }
    }
}

// The device at the route left: its disk and volumes go first, so nothing
// reads them once the controller frees them.
void detach(const HostRef& ref, const xhci::DeviceRoute& route) {
    if (job_under(ref, route)) {
        job.stage = Stage::None;
    }
    ref.retire(route);
    bool had_storage = false;
    if (ref.xhci != nullptr) {
        const u32 count = ref.xhci->storage_count();
        for (u32 i = 0; i < count; ++i) {
            const Xhci::StorageDevice* entry = ref.xhci->storage_entry(i);
            if (entry == nullptr || !xhci::route_under(entry->route, route)) {
                continue;
            }
            had_storage = true;
            usb_volumes_remove(usb_storage_detach(entry));
        }
    } else {
        const void* storage = ref.storage(route);
        if (storage != nullptr) {
            had_storage = true;
            usb_volumes_remove(usb_storage_detach(storage));
        }
    }
    const bool released = ref.detach(route);
    if (had_storage) {
        write_line(ref, route, released ? "device removed"
                                        : "device removed; the controller keeps its memory");
    }
    if (ref.xhci != nullptr) {
        forget_hub_watches(*ref.host, route);
    }
    usb_input_changed();
}

void log_input(const HostRef& ref, const xhci::DeviceRoute& route) {
    bool keyboard = false;
    bool mouse = false;
    const u32 entries = ref.xhci->hid_count();
    for (u32 e = 0; e < entries; ++e) {
        const Xhci::HidDevice& device = ref.xhci->hid(e);
        if (!xhci::route_same(device.route, route) ||
            device.state == Xhci::HidDevice::State::Absent) {
            continue;
        }
        if (device.protocol == xhci::kKeyboardProtocol) {
            keyboard = true;
        } else if (device.protocol == xhci::kMouseProtocol) {
            mouse = true;
        }
    }
    if (keyboard) {
        write_line(ref, route, "keyboard");
    }
    if (mouse) {
        write_line(ref, route, "mouse");
    }
}

bool begin_storage_job(const HostRef& ref, const xhci::DeviceRoute& route, u32 index,
                       u64 now) {
    Job next{};
    if (!ref.pipe(index, next.pipe)) {
        // Gone already; the next sample sees the port change.
        return true;
    }
    if (ref.xhci != nullptr) {
        write_port(ref, route);
        serial::write("mass storage ");
        write_hex4(next.pipe.vendor);
        serial::write_char(':');
        write_hex4(next.pipe.product);
        serial::write_char('\n');
    }
    next.stage = Stage::Open;
    next.kind = ref.kind;
    next.controller = ref.number;
    next.route = route;
    next.next_us = now;
    job = next;
    return true;
}

bool handle_xhci_attached(const HostRef& ref, const xhci::DeviceRoute& route,
                          Xhci::Attach result, u32 index, const char* error, u64 now) {
    switch (result) {
    case Xhci::Attach::Storage:
        return begin_storage_job(ref, route, index, now);
    case Xhci::Attach::Input:
        log_input(ref, route);
        usb_input_changed();
        return true;
    case Xhci::Attach::Hub: {
        const Xhci::HubDevice* hub = ref.xhci->hub_on_route(route);
        write_port(ref, route);
        serial::write("hub with ");
        serial::write_dec(hub != nullptr ? static_cast<u32>(hub->ports) : 0u);
        serial::write(" ports\n");
        return true;
    }
    case Xhci::Attach::Other:
        write_line(ref, route, "not a mass storage device");
        return false;
    case Xhci::Attach::Failed:
        write_line(ref, route, error != nullptr ? error : "device setup failed");
        return false;
    }
    return false;
}

// Brings the device on root port i up. True when the driver keeps it.
bool attach(const HostRef& ref, u32 i, u64 now) {
    const xhci::DeviceRoute route = root_route(i + 1);
    u32 index = 0;
    if (ref.xhci != nullptr) {
        const char* error = nullptr;
        const Xhci::Attach result = ref.xhci->attach_port(i + 1, index, error);
        return handle_xhci_attached(ref, route, result, index, error, now);
    }
    // The EHCI driver logs what it found.
    if (ref.ehci->attach_port(i, index) != Ehci::Attach::Storage) {
        return false;
    }
    return begin_storage_job(ref, route, index, now);
}

bool attach_hub(const HostRef& ref, const Xhci::HubDevice& hub, u32 port, u64 now) {
    const xhci::DeviceRoute child =
        xhci::route_below(hub.route, hub.slot, hub.speed, static_cast<u8>(port));
    u32 index = 0;
    const char* error = nullptr;
    const Xhci::Attach result =
        ref.xhci->attach_hub_port(hub.route, static_cast<u8>(port), index, error);
    return handle_xhci_attached(ref, child, result, index, error, now);
}

HubWatch* hub_watch_for(Host& host, const xhci::DeviceRoute& route) {
    for (HubWatch& watch : host.hubs) {
        if (watch.in_use && xhci::route_same(watch.hub, route)) {
            return &watch;
        }
    }
    for (HubWatch& watch : host.hubs) {
        if (!watch.in_use) {
            watch.clear();
            watch.in_use = true;
            watch.hub = route;
            return &watch;
        }
    }
    return nullptr;
}

void prime_hub_ports(const HostRef& ref, const Xhci::HubDevice& hub, HubWatch& watch,
                     u64 now) {
    watch.primed = true;
    watch.next_us = now + kHubSampleIntervalUs;
    const u32 ports = hub.ports;
    bool answers = true;
    for (u32 p = 1; p <= ports; ++p) {
        const xhci::DeviceRoute child =
            xhci::route_below(hub.route, hub.slot, hub.speed, static_cast<u8>(p));
        const bool held = ref.xhci->device_on_route(child);
        PortWatch& port = watch.ports[p - 1];
        PortSample sample{};
        answers = answers && ref.xhci->sample_hub_port(hub.route, static_cast<u8>(p), sample);
        if (!answers) {
            port.prime(held, held);
            continue;
        }
        port.prime(sample.connected, held);
        if (!held && sample.changed && sample.connected) {
            (void)port.step(sample, now);
        }
    }
}

void poll_hub(const HostRef& ref, const Xhci::HubDevice& hub, HubWatch& watch, u64 now,
              bool& worked) {
    watch.next_us = now + kHubSampleIntervalUs;
    const u32 ports = hub.ports;
    for (u32 p = 1; p <= ports; ++p) {
        PortSample sample{};
        if (!ref.xhci->sample_hub_port(hub.route, static_cast<u8>(p), sample)) {
            watch.next_us = now + kSilentHubIntervalUs;
            return;
        }
        PortWatch& port = watch.ports[p - 1];
        const PortWatchState before = port.state;
        const PortWatchAction action = port.step(sample, now);
        const xhci::DeviceRoute child =
            xhci::route_below(hub.route, hub.slot, hub.speed, static_cast<u8>(p));
        if (action == PortWatchAction::Detach) {
            detach(ref, child);
        } else if (before == PortWatchState::Idle && port.state != PortWatchState::Idle) {
            // As on a root port: what the driver kept of a device that was
            // not taken on is given back once it leaves.
            ref.detach(child);
        }
        if (action == PortWatchAction::Attach && !worked && job.stage == Stage::None) {
            worked = true;
            if (attach_hub(ref, hub, p, now)) {
                port.attached();
            } else {
                port.rejected();
            }
        }
    }
}

// Looks at at most one hub's ports. True when it did.
bool poll_hub_step(const HostRef& ref, u64 now, bool& worked) {
    if (ref.xhci == nullptr) {
        return false;
    }
    for (u32 h = 0; h < Xhci::kMaxHubs; ++h) {
        const Xhci::HubDevice* hub = ref.xhci->hub(h);
        if (hub == nullptr) {
            continue;
        }
        HubWatch* watch = hub_watch_for(*ref.host, hub->route);
        if (watch == nullptr) {
            continue;
        }
        if (!watch->primed) {
            prime_hub_ports(ref, *hub, *watch, now);
            return true;
        }
        if (now < watch->next_us) {
            continue;
        }
        poll_hub(ref, *hub, *watch, now, worked);
        return true;
    }
    return false;
}

// A device plugged in since the boot's scan still has its change bit, and is
// brought up as one plugged in later.
void prime(const HostRef& ref, u64 now) {
    for (u32 i = 0; i < ref.ports(); ++i) {
        const PortSample sample = ref.sample(i);
        PortWatch& watch = ref.host->ports[i];
        const xhci::DeviceRoute route = root_route(i + 1);
        const bool held = ref.device(route);
        watch.prime(sample.connected, held);
        if (!sample.ours) {
            watch.prime(sample.connected, false);
        } else if (!held && sample.changed && sample.connected) {
            (void)watch.step(sample, now);
        }
    }
    ref.host->primed = true;
}

// Looks at every root port once. At most one device is brought up per call.
void sample(const HostRef& ref, u64 now, bool& attached_one) {
    if (!ref.host->primed) {
        prime(ref, now);
        return;
    }
    for (u32 i = 0; i < ref.ports(); ++i) {
        const PortSample sample = ref.sample(i);
        PortWatch& watch = ref.host->ports[i];
        if (sample.overcurrent != ref.host->overcurrent[i]) {
            ref.host->overcurrent[i] = sample.overcurrent;
            write_line(ref, root_route(i + 1),
                       sample.overcurrent ? "over-current" : "over-current ended");
        }
        const PortWatchState before = watch.state;
        const PortWatchAction action = watch.step(sample, now);
        if (action == PortWatchAction::Detach) {
            detach(ref, root_route(i + 1));
        } else if (before == PortWatchState::Idle && watch.state != PortWatchState::Idle) {
            // A device that was no stick left: what the driver kept of it,
            // its USB address on EHCI, is free again.
            ref.detach(root_route(i + 1));
        }
        if (action == PortWatchAction::Attach && !attached_one && job.stage == Stage::None) {
            attached_one = true;
            if (attach(ref, i, now)) {
                watch.attached();
            } else {
                watch.rejected();
            }
        }
    }
}

void run_job(PhysAllocator& pages, u64 now) {
    switch (job.stage) {
    case Stage::None:
        return;
    case Stage::Open:
        if (!usb_storage_begin(job.pipe, pages, job.number)) {
            // The controller keeps the device until it is pulled out.
            job.stage = Stage::None;
            return;
        }
        job.stage = Stage::Ready;
        return;
    case Stage::Ready:
        switch (usb_storage_ready(job.number, job.disk)) {
        case UsbOpen::Done:
            job.stage = Stage::Volumes;
            return;
        case UsbOpen::Again:
            job.next_us = now + kReadyIntervalUs;
            return;
        case UsbOpen::Failed:
            job.stage = Stage::None;
            return;
        }
        return;
    case Stage::Volumes:
        usb_volumes_add(job.disk, job.number, pages);
        job.stage = Stage::None;
        return;
    }
}

}

void usb_hotplug_poll(PhysAllocator& pages) {
    const u64 now = clock_us();
    if (now == 0) {
        return;
    }
    bool worked = false;
    if (now >= next_sample_us) {
        next_sample_us = now + kSampleIntervalUs;
        const HostKind kinds[] = {HostKind::Xhci, HostKind::Ehci};
        for (HostKind kind : kinds) {
            for (u32 n = 0; n < kMaxControllers; ++n) {
                HostRef ref;
                if (host_ref(kind, n, ref)) {
                    ref.reap();
                    sample(ref, now, worked);
                }
            }
        }
    }
    bool hub_polled = false;
    for (u32 n = 0; n < kMaxControllers && !hub_polled; ++n) {
        HostRef ref;
        if (host_ref(HostKind::Xhci, n, ref)) {
            hub_polled = poll_hub_step(ref, now, worked);
        }
    }
    // A device brought up in this call is opened from the next one on.
    if (!worked && job.stage != Stage::None && now >= job.next_us) {
        run_job(pages, now);
    }
}

}
