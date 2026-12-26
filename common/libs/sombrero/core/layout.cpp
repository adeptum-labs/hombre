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

#include "layout.hpp"

#include <algorithm>
#include <vector>

namespace hombre::sombrero {

namespace {

i32 bounded(i64 value) {
    return static_cast<i32>(std::clamp<i64>(value, 0, kNoLimit));
}

Span tidy(Span s) {
    s.least = std::clamp(s.least, 0, kNoLimit);
    s.most = std::clamp(s.weight == 0 ? s.least : s.most, s.least, kNoLimit);
    s.wanted = std::clamp(s.wanted, s.least, s.most);
    return s;
}

// The items' spans along the axis, with the room for the labels added.
std::vector<Span> spans(const Group& g, const Item* items, usize count, Axis axis) {
    const i32 column = axis == Axis::X ? label_column(g, items, count) : 0;
    std::vector<Span> out;
    out.reserve(count);
    i32 largest = 0;
    for (usize i = 0; i < count; ++i) {
        Span s = tidy(axis == Axis::X ? items[i].width : items[i].height);
        if (axis == Axis::X && items[i].label_use == LabelUse::Column && column != 0) {
            const i32 extra = column + g.label_gap;
            s.least = bounded(i64{s.least} + extra);
            s.wanted = bounded(i64{s.wanted} + extra);
            s.most = bounded(i64{s.most} + extra);
        } else if (axis == Axis::Y && items[i].label_use == LabelUse::Column) {
            s.least = std::max(s.least, bounded(items[i].label_height));
            s.wanted = std::max(s.wanted, s.least);
            s.most = std::max(s.most, s.least);
        }
        largest = std::max(largest, s.least);
        out.push_back(s);
    }
    if (g.even) {
        for (Span& s : out) {
            s.least = largest;
            s.wanted = std::max(s.wanted, largest);
            s.most = std::max(s.most, largest);
        }
    }
    return out;
}

i32 gaps(const Group& g, usize count) {
    return count > 1 ? bounded(i64{g.spacing} * static_cast<i64>(count - 1)) : 0;
}

Span total(const Group& g, const std::vector<Span>& s, Axis axis) {
    const i32 round = axis == Axis::X ? g.left + g.right : g.top + g.bottom;
    i64 least = 0;
    i64 wanted = 0;
    i64 most = 0;
    if (axis == g.axis) {
        for (const Span& one : s) {
            least += one.least;
            wanted += one.wanted;
            most += one.most;
        }
        const i32 between = gaps(g, s.size());
        least += between;
        wanted += between;
        // Without shrinking, room beyond the largest sizes goes between the
        // items.
        most = g.shrink ? most + between : kNoLimit;
    } else {
        for (const Span& one : s) {
            least = std::max<i64>(least, one.least);
            wanted = std::max<i64>(wanted, one.wanted);
        }
        most = kNoLimit;
    }
    const bool held = axis == Axis::X ? g.least_width : g.least_height;
    Span out;
    out.least = bounded(least + round);
    out.wanted = held ? out.least : bounded(wanted + round);
    out.most = held ? out.least : bounded(std::max(least, most) + round);
    return out;
}

// The sizes of the spans in room. The weighted ones share what the others
// leave; one that would come below its least or above its most size is given
// that, and the rest share again.
std::vector<i32> share(const std::vector<Span>& s, i32 room) {
    std::vector<i32> size(s.size(), 0);
    i64 least = 0;
    for (const Span& one : s) {
        least += one.least;
    }
    if (least >= room) {
        i64 taken = 0;
        i64 asked = 0;
        for (usize i = 0; i < s.size(); ++i) {
            asked += s[i].least;
            const i64 end = least == 0 ? 0 : asked * room / least;
            size[i] = static_cast<i32>(end - taken);
            taken = end;
        }
        return size;
    }
    std::vector<bool> settled(s.size(), false);
    i64 free = room;
    u64 weights = 0;
    for (usize i = 0; i < s.size(); ++i) {
        if (s[i].weight == 0) {
            size[i] = s[i].least;
            settled[i] = true;
            free -= size[i];
        } else {
            weights += s[i].weight;
        }
    }
    while (weights != 0) {
        i64 off = 0;
        for (usize i = 0; i < s.size(); ++i) {
            if (!settled[i]) {
                const i64 part = free * static_cast<i64>(s[i].weight) / static_cast<i64>(weights);
                off += std::clamp<i64>(part, s[i].least, s[i].most) - part;
            }
        }
        bool clamped = false;
        i64 next_free = free;
        u64 next_weights = weights;
        for (usize i = 0; i < s.size(); ++i) {
            if (settled[i]) {
                continue;
            }
            const i64 part = free * static_cast<i64>(s[i].weight) / static_cast<i64>(weights);
            const bool low = part < s[i].least && off >= 0;
            const bool high = part > s[i].most && off <= 0;
            if (low || high) {
                size[i] = low ? s[i].least : s[i].most;
                settled[i] = true;
                clamped = true;
                next_free -= size[i];
                next_weights -= s[i].weight;
            }
        }
        free = next_free;
        weights = next_weights;
        if (clamped) {
            continue;
        }
        // No limit is in the way. The ends are rounded rather than the
        // sizes, so that no pixel is lost.
        i64 taken = 0;
        u64 passed = 0;
        for (usize i = 0; i < s.size(); ++i) {
            if (!settled[i]) {
                passed += s[i].weight;
                const i64 end = free * static_cast<i64>(passed) / static_cast<i64>(weights);
                size[i] = std::clamp(static_cast<i32>(end - taken), s[i].least, s[i].most);
                taken = end;
            }
        }
        break;
    }
    return size;
}

i32 aligned(Align align, i32 start, i32 room, i32 size) {
    const i32 rest = std::max(0, room - size);
    return start + (align == Align::Start ? 0 : align == Align::End ? rest : rest / 2);
}

Rect box_at(i32 x, i32 y, i32 width, i32 height) {
    return Rect{x, y, x + width - 1, y + height - 1};
}

}

i32 label_column(const Group& g, const Item* items, usize count) {
    i32 widest = 0;
    bool any = false;
    for (usize i = 0; i < count; ++i) {
        if (items[i].label_use == LabelUse::Column) {
            any = true;
            widest = std::max(widest, bounded(items[i].label_width));
        }
    }
    return any ? std::max(widest, bounded(g.label_column)) : 0;
}

Extent measure(const Group& g, const Item* items, usize count) {
    return Extent{total(g, spans(g, items, count, Axis::X), Axis::X),
                  total(g, spans(g, items, count, Axis::Y), Axis::Y)};
}

void arrange(const Group& g, Item* items, usize count, const Rect& box) {
    if (count == 0) {
        return;
    }
    const std::vector<Span> across = spans(g, items, count, Axis::X);
    const std::vector<Span> down = spans(g, items, count, Axis::Y);
    const i32 column = label_column(g, items, count);
    i32 room_x = std::max(0, width_of(box) - g.left - g.right);
    i32 room_y = std::max(0, height_of(box) - g.top - g.bottom);
    if (g.least_width) {
        room_x = std::min(room_x, std::max(0, total(g, across, Axis::X).least - g.left - g.right));
    }
    if (g.least_height) {
        room_y = std::min(room_y, std::max(0, total(g, down, Axis::Y).least - g.top - g.bottom));
    }
    const bool along_x = g.axis == Axis::X;
    const std::vector<Span>& along = along_x ? across : down;
    const i32 room = along_x ? room_x : room_y;
    const i32 between = std::min(gaps(g, count), room);
    const std::vector<i32> sizes = share(along, room - between);
    i32 left_over = room - between;
    for (const i32 size : sizes) {
        left_over -= size;
    }
    left_over = std::max(0, left_over);
    const bool spread = !g.shrink && count > 1;
    const i32 lead = spread ? 0 : aligned(along_x ? g.align_x : g.align_y, 0, left_over, 0);
    const i32 origin_x = box.x0 + g.left;
    const i32 origin_y = box.y0 + g.top;
    i32 at = lead;
    for (usize i = 0; i < count; ++i) {
        // What is left over goes between the items, evenly to the pixel.
        const i32 slots = static_cast<i32>(count) - 1;
        const i32 index = static_cast<i32>(i);
        const i32 gap_before = slots == 0 ? 0 : between * index / slots;
        const i32 spread_before = spread ? left_over * index / slots : 0;
        const i32 start = at + gap_before + spread_before;
        at += sizes[i];
        const Span& other = along_x ? down[i] : across[i];
        const i32 cross_room = along_x ? room_y : room_x;
        const i32 cross =
            std::min(cross_room, other.weight == 0 ? other.least
                                                   : std::clamp(cross_room, other.least, other.most));
        const i32 cross_at = aligned(along_x ? g.align_y : g.align_x, 0, cross_room, cross);
        Rect whole = along_x ? box_at(origin_x + start, origin_y + cross_at, sizes[i], cross)
                             : box_at(origin_x + cross_at, origin_y + start, cross, sizes[i]);
        items[i].label_place = Rect{0, 0, -1, -1};
        if (items[i].label_use == LabelUse::Column && column != 0) {
            const i32 taken = std::min(width_of(whole), column + g.label_gap);
            const i32 text = std::min(taken, column);
            const i32 own = std::min(text, bounded(items[i].label_width));
            const i32 tall = std::min(height_of(whole), bounded(items[i].label_height));
            const i32 y = whole.y0 + (height_of(whole) - tall) / 2;
            // Labels stand against the items: ended on the left of them,
            // started on the right.
            const i32 x = g.labels_right ? whole.x1 + 1 - text : whole.x0 + text - own;
            if (own > 0 && tall > 0) {
                items[i].label_place = box_at(x, y, own, tall);
            }
            if (g.labels_right) {
                whole.x1 -= taken;
            } else {
                whole.x0 += taken;
            }
        }
        items[i].place = whole;
    }
}

}
