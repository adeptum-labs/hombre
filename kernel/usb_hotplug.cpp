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
// How long a medium that becomes ready is given between two asks.
constexpr u64 kReadyIntervalUs = 100000;

enum class HostKind : u8 { Xhci, Ehci };

struct Host {
    bool primed = false;
    PortWatch ports[kMaxWatchedPorts]{};
    bool overcurrent[kMaxWatchedPorts]{};
};

constinit Host xhci_hosts[kMaxControllers]{};
constinit Host ehci_hosts[kMaxControllers]{};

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

    const void* storage(u32 i) const {
        return xhci != nullptr ? xhci->port_storage(i + 1) : ehci->port_storage(i);
    }

    bool input(u32 i) const { return xhci != nullptr && xhci->hid_on_port(i + 1); }

    bool detach(u32 i) const {
        return xhci != nullptr ? xhci->detach_port(i + 1) : ehci->detach_port(i);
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
    u32 port = 0;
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

void write_port(const HostRef& ref, u32 i) {
    serial::write(ref.kind == HostKind::Xhci ? "usb: xhci " : "usb: ehci ");
    serial::write_dec(ref.number);
    serial::write(" port ");
    serial::write_dec(i + 1);
    serial::write(": ");
}

void write_line(const HostRef& ref, u32 i, const char* text) {
    write_port(ref, i);
    serial::write(text);
    serial::write_char('\n');
}

bool job_on(const HostRef& ref, u32 i) {
    return job.stage != Stage::None && job.kind == ref.kind && job.controller == ref.number &&
           job.port == i;
}

// The device on the port left: its disk and volumes go first, so nothing
// reads it once the controller frees it.
void detach(const HostRef& ref, u32 i) {
    if (job_on(ref, i)) {
        job.stage = Stage::None;
    }
    const void* storage = ref.storage(i);
    if (storage != nullptr) {
        usb_volumes_remove(usb_storage_detach(storage));
    }
    const bool released = ref.detach(i);
    if (storage != nullptr) {
        write_line(ref, i, released ? "device removed"
                                    : "device removed; the controller keeps its memory");
    }
    usb_input_changed();
}

void log_input(const HostRef& ref, u32 i) {
    bool keyboard = false;
    bool mouse = false;
    const u32 port = i + 1;
    const u32 entries = ref.xhci->hid_count();
    for (u32 e = 0; e < entries; ++e) {
        const Xhci::HidDevice& device = ref.xhci->hid(e);
        if (device.port != port || device.state == Xhci::HidDevice::State::Absent) {
            continue;
        }
        if (device.protocol == xhci::kKeyboardProtocol) {
            keyboard = true;
        } else if (device.protocol == xhci::kMouseProtocol) {
            mouse = true;
        }
    }
    if (keyboard) {
        write_line(ref, i, "keyboard");
    }
    if (mouse) {
        write_line(ref, i, "mouse");
    }
}

// Brings the device on the port up. True when it is a mass storage device,
// which the job opens from the next poll on.
bool attach(const HostRef& ref, u32 i, u64 now) {
    u32 index = 0;
    bool storage = false;
    if (ref.xhci != nullptr) {
        const char* error = nullptr;
        switch (ref.xhci->attach_port(i + 1, index, error)) {
        case Xhci::Attach::Storage:
            storage = true;
            break;
        case Xhci::Attach::Input:
            log_input(ref, i);
            usb_input_changed();
            return true;
        case Xhci::Attach::Hub:
            write_line(ref, i, "hub; devices behind hubs are not supported");
            break;
        case Xhci::Attach::Other:
            write_line(ref, i, "not a mass storage device");
            break;
        case Xhci::Attach::Failed:
            write_line(ref, i, error != nullptr ? error : "device setup failed");
            break;
        }
    } else {
        // The EHCI driver logs what it found.
        storage = ref.ehci->attach_port(i, index) == Ehci::Attach::Storage;
    }
    if (!storage) {
        return false;
    }
    Job next{};
    if (!ref.pipe(index, next.pipe)) {
        // Gone already; the next sample sees the port change.
        return true;
    }
    if (ref.xhci != nullptr) {
        write_port(ref, i);
        serial::write("mass storage ");
        write_hex4(next.pipe.vendor);
        serial::write_char(':');
        write_hex4(next.pipe.product);
        serial::write_char('\n');
    }
    next.stage = Stage::Open;
    next.kind = ref.kind;
    next.controller = ref.number;
    next.port = i;
    next.next_us = now;
    job = next;
    return true;
}

// A device plugged in since the boot's scan still has its change bit, and is
// brought up as one plugged in later.
void prime(const HostRef& ref, u64 now) {
    for (u32 i = 0; i < ref.ports(); ++i) {
        const PortSample sample = ref.sample(i);
        PortWatch& watch = ref.host->ports[i];
        const bool input = ref.input(i);
        const bool held = ref.storage(i) != nullptr || input;
        watch.prime(sample.connected, held);
        if (!sample.ours && !input) {
            watch.prime(sample.connected, false);
        } else if (!held && sample.changed && sample.connected) {
            (void)watch.step(sample, now);
        }
    }
    ref.host->primed = true;
}

// Looks at every port once. At most one device is brought up per call.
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
            write_line(ref, i, sample.overcurrent ? "over-current" : "over-current ended");
        }
        const PortWatchState before = watch.state;
        const PortWatchAction action = watch.step(sample, now);
        if (action == PortWatchAction::Detach) {
            detach(ref, i);
        } else if (before == PortWatchState::Idle && watch.state != PortWatchState::Idle) {
            // A device that was no stick left: what the driver kept of it,
            // its USB address on EHCI, is free again.
            ref.detach(i);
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
                    sample(ref, now, worked);
                }
            }
        }
    }
    // A device brought up in this call is opened from the next one on.
    if (!worked && job.stage != Stage::None && now >= job.next_us) {
        run_job(pages, now);
    }
}

}
