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

#include "avail_command.hpp"

#include "format.hpp"
#include "libs/dos/dos.hpp"
#include "libs/exec/exec.hpp"

namespace hombre {

namespace {

u32 number_digits(u64 value) {
    char digits[20];
    return static_cast<u32>(format_u64(digits, sizeof digits, value, 10));
}

struct Writer {
    char* out;
    u32 size;
    u32 pos = 0;

    void put(char c) {
        if (out != nullptr && size != 0 && pos + 1 < size) {
            out[pos++] = c;
        }
    }

    void text(const char* s) {
        for (; *s != '\0'; ++s) {
            put(*s);
        }
    }

    void spaces(u32 count) {
        for (u32 i = 0; i < count; ++i) {
            put(' ');
        }
    }

    void number(u64 value) {
        char digits[20];
        const usize n = format_u64(digits, sizeof digits, value, 10);
        for (usize i = 0; i < n; ++i) {
            put(digits[i]);
        }
    }

    // A figure right-aligned in width columns; one blank first when the
    // digits fill the columns.
    void aligned(u64 value, u32 width) {
        const u32 len = number_digits(value);
        if (len >= width) {
            put(' ');
        } else {
            spaces(width - len);
        }
        number(value);
    }

    void row(const char* label, u32 width, u64 available, u64 in_use, u64 maximum, u64 largest) {
        text(label);
        aligned(available, width);
        const u64 figures[3] = {in_use, maximum, largest};
        for (u64 figure : figures) {
            put(' ');
            const u32 len = number_digits(figure);
            if (len < 9) {
                spaces(9 - len);
            }
            number(figure);
        }
        put('\n');
    }

    void labelled(const char* label, u64 value) {
        text("  ");
        text(label);
        u32 len = 0;
        while (label[len] != '\0') {
            ++len;
        }
        if (len < 16) {
            spaces(16 - len);
        }
        aligned(value, 12);
        put('\n');
    }
};

u64 high_largest(const AvailFigures& f) {
    if (!f.has_private) {
        return 0;
    }
    const u32 room = f.priv.program_limit > f.priv.program_units
                         ? f.priv.program_limit - f.priv.program_units
                         : 0;
    u32 units = f.priv.largest_free_run;
    if (f.priv.pool_units < units) {
        units = f.priv.pool_units;
    }
    if (room < units) {
        units = room;
    }
    return u64{units} * kPrivateUnit;
}

u32 largest_store_units(const AvailFigures& f) {
    const u32 room = f.priv.program_limit > f.priv.program_units
                         ? f.priv.program_limit - f.priv.program_units
                         : 0;
    u32 units = f.priv.pool_units;
    if (room < units) {
        units = room;
    }
    if (PrivateSpaces::kMaxStoreUnits < units) {
        units = PrivateSpaces::kMaxStoreUnits;
    }
    return units;
}

void write_table(Writer& w, const AvailFigures& f) {
    const u32 total_available = f.chip_free + f.fast_free;
    const u32 total_maximum = f.chip_total + f.fast_total;
    const u32 total_in_use = total_maximum - total_available;
    const u32 total_largest =
        f.chip_largest > f.fast_largest ? f.chip_largest : f.fast_largest;
    w.text("Type  Available    In-Use   Maximum   Largest\n");
    w.row("chip", 11, f.chip_free, f.chip_total - f.chip_free, f.chip_total, f.chip_largest);
    w.row("fast", 11, f.fast_free, f.fast_total - f.fast_free, f.fast_total, f.fast_largest);
    w.row("total", 10, total_available, total_in_use, total_maximum, total_largest);
    if (f.high.pool == 0) {
        return;
    }
    const u64 large = high_largest(f);
    w.row("high", 11, f.high.available(), f.high.in_use(), f.high.pool, large);
    w.row("all", 12, u64{total_available} + f.high.available(),
          u64{total_in_use} + f.high.in_use(), u64{total_maximum} + f.high.pool,
          u64{total_largest} > large ? u64{total_largest} : large);
    w.put('\n');
    w.text("High memory in use:\n");
    w.labelled("Ram Disk", f.high.ram_disk);
    w.labelled("disk caches", f.high.caches);
    w.labelled("private memory", f.high.private_memory);
    if (!f.has_private) {
        return;
    }
    w.put('\n');
    w.text("Private memory, for AllocPrivate and CreatePrivateStore:\n");
    w.labelled("available", u64{f.priv.pool_units} * kPrivateUnit);
    w.labelled("largest block", large);
    w.labelled("largest store", u64{largest_store_units(f)} * kPrivateUnit);
    w.labelled("window free", u64{f.priv.free_window_units} * kPrivateUnit);
    w.labelled("this program", u64{f.priv.program_units} * kPrivateUnit);
}

struct AvailAsk {
    const AvailIo& io;
};

bool avail_ask(void* ctx, const char* prompt, char* out, u32 size) {
    const AvailIo& io = static_cast<AvailAsk*>(ctx)->io;
    if (io.write != nullptr) {
        io.write(io.ctx, prompt);
    }
    return io.read_line != nullptr && io.read_line(io.ctx, out, size);
}

}

AvailFigures read_avail_figures(Exec& exec) {
    AvailFigures f;
    f.chip_total = exec.avail_mem(ndk::MEMF_CHIP | ndk::MEMF_TOTAL);
    f.chip_free = exec.avail_mem(ndk::MEMF_CHIP);
    f.chip_largest = exec.avail_mem(ndk::MEMF_CHIP | ndk::MEMF_LARGEST);
    f.fast_total = exec.avail_mem(ndk::MEMF_FAST | ndk::MEMF_TOTAL);
    f.fast_free = exec.avail_mem(ndk::MEMF_FAST);
    f.fast_largest = exec.avail_mem(ndk::MEMF_FAST | ndk::MEMF_LARGEST);
    f.high = exec.high_figures();
    f.has_private = exec.private_figures(f.priv);
    return f;
}

u32 format_avail(const AvailSwitches& s, const AvailFigures& f, char* out, u32 size) {
    Writer w{out, size, 0};
    const u32 chosen = (s.chip ? 1u : 0u) + (s.fast ? 1u : 0u) + (s.total ? 1u : 0u);
    u32 code = 0;
    if (chosen > 1) {
        w.text("only one of CHIP, FAST, or TOTAL allowed\n");
        code = 5;
    } else if (s.chip) {
        w.number(f.chip_free);
        w.put('\n');
    } else if (s.fast) {
        w.number(f.fast_free);
        w.put('\n');
    } else if (s.total) {
        w.number(u64{f.chip_free + f.fast_free});
        w.put('\n');
    } else {
        write_table(w, f);
    }
    if (out != nullptr && size != 0) {
        out[w.pos] = '\0';
    }
    return code;
}

u32 run_avail(Dos& dos, Exec& exec, const char* args, const AvailIo& io) {
    bool set[4] = {};
    AvailAsk ask{io};
    const u32 error = Dos::parse_switches(kAvailTemplate, args, set, 4, &avail_ask, &ask);
    if (error != 0) {
        char message[260];
        const u32 n = dos.fault(error, message, static_cast<u32>(sizeof message) - 2);
        message[n] = '\n';
        message[n + 1] = '\0';
        if (io.write != nullptr) {
            io.write(io.ctx, message);
        }
        dos.set_last_error(error);
        return 20;
    }
    AvailSwitches s;
    s.chip = set[0];
    s.fast = set[1];
    s.total = set[2];
    s.flush = set[3];
    if (s.flush) {
        exec.flush_memory();
    }
    const AvailFigures figures = read_avail_figures(exec);
    char text[kAvailTextBytes];
    const u32 code = format_avail(s, figures, text, sizeof text);
    if (io.write != nullptr) {
        io.write(io.ctx, text);
    }
    return code;
}

}
