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

// The items' spans along an axis, with the room for the labels added.
class Spans {
public:
    Spans(const Group& g, const Item* items, usize count, Axis axis)
        : g_(g), items_(items), axis_(axis),
          column_(axis == Axis::X ? label_column(g, items, count) : 0) {
        for (usize i = 0; g.even && i < count; ++i) {
            largest_ = std::max(largest_, own(i).least);
        }
    }

    Span operator[](usize i) const {
        Span s = own(i);
        if (g_.even) {
            s.least = largest_;
            s.wanted = std::max(s.wanted, largest_);
            s.most = std::max(s.most, largest_);
        }
        return s;
    }

private:
    Span own(usize i) const {
        const Item& item = items_[i];
        Span s = tidy(axis_ == Axis::X ? item.width : item.height);
        if (axis_ == Axis::X && item.label_use == LabelUse::Column && column_ != 0) {
            const i32 extra = column_ + g_.label_gap;
            s.least = bounded(i64{s.least} + extra);
            s.wanted = bounded(i64{s.wanted} + extra);
            s.most = bounded(i64{s.most} + extra);
        } else if (axis_ == Axis::Y && item.label_use == LabelUse::Column) {
            s.least = std::max(s.least, bounded(item.label_height));
            s.wanted = std::max(s.wanted, s.least);
            s.most = std::max(s.most, s.least);
        }
        return s;
    }

    const Group& g_;
    const Item* items_;
    Axis axis_;
    i32 column_;
    i32 largest_ = 0;
};

i32 gaps(const Group& g, usize count) {
    return count > 1 ? bounded(i64{g.spacing} * static_cast<i64>(count - 1)) : 0;
}

Span total(const Group& g, const Item* items, usize count, Axis axis) {
    const Spans s(g, items, count, axis);
    const i32 round = axis == Axis::X ? g.left + g.right : g.top + g.bottom;
    i64 least = 0;
    i64 wanted = 0;
    i64 most = 0;
    if (axis == g.axis) {
        for (usize i = 0; i < count; ++i) {
            const Span one = s[i];
            least += one.least;
            wanted += one.wanted;
            most += one.most;
        }
        const i32 between = gaps(g, count);
        least += between;
        wanted += between;
        // Without shrinking, room beyond the largest sizes goes between the
        // items.
        most = g.shrink ? most + between : kNoLimit;
    } else {
        for (usize i = 0; i < count; ++i) {
            const Span one = s[i];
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

// The sizes in room by one common share a weight, found by halving: for the
// items that are left when settling them one after the other takes too long.
void share_evenly(Item* items, usize count, Span Item::Work::* along, i64 room) {
    constexpr u32 kShift = 16;
    const auto size_at = [along](const Item& item, i64 each) {
        const Span& s = item.work.*along;
        return static_cast<i32>(
            std::clamp<i64>(each * static_cast<i64>(s.weight) >> kShift, s.least, s.most));
    };
    i64 low = 0;
    i64 high = i64{kNoLimit + 1} << kShift;
    while (low + 1 < high) {
        const i64 middle = (low + high) / 2;
        i64 sum = 0;
        for (usize i = 0; i < count; ++i) {
            sum += items[i].work.settled ? 0 : size_at(items[i], middle);
        }
        (sum <= room ? low : high) = middle;
    }
    i64 left = room;
    for (usize i = 0; i < count; ++i) {
        if (!items[i].work.settled) {
            items[i].work.size = size_at(items[i], low);
            left -= items[i].work.size;
        }
    }
    // Rounding leaves less than a pixel for each.
    for (usize i = 0; i < count && left > 0; ++i) {
        if (!items[i].work.settled && size_at(items[i], high) > items[i].work.size) {
            ++items[i].work.size;
            --left;
        }
    }
}

// The sizes of the spans in room. The weighted ones share what the others
// leave; one that would come below its least or above its most size is given
// that, and the rest share again.
void share(Item* items, usize count, Span Item::Work::* along, i32 room) {
    constexpr u32 kMostRounds = 64;
    i64 least = 0;
    for (usize i = 0; i < count; ++i) {
        items[i].work.size = 0;
        items[i].work.settled = false;
        least += (items[i].work.*along).least;
    }
    if (least >= room) {
        i64 taken = 0;
        i64 asked = 0;
        for (usize i = 0; i < count; ++i) {
            asked += (items[i].work.*along).least;
            const i64 end = least == 0 ? 0 : asked * room / least;
            items[i].work.size = static_cast<i32>(end - taken);
            taken = end;
        }
        return;
    }
    i64 free = room;
    u64 weights = 0;
    for (usize i = 0; i < count; ++i) {
        const Span& s = items[i].work.*along;
        if (s.weight == 0) {
            items[i].work.size = s.least;
            items[i].work.settled = true;
            free -= s.least;
        } else {
            weights += s.weight;
        }
    }
    for (u32 round = 0; weights != 0; ++round) {
        if (round == kMostRounds) {
            share_evenly(items, count, along, free);
            return;
        }
        i64 off = 0;
        for (usize i = 0; i < count; ++i) {
            if (!items[i].work.settled) {
                const Span& s = items[i].work.*along;
                const i64 part = free * static_cast<i64>(s.weight) / static_cast<i64>(weights);
                off += std::clamp<i64>(part, s.least, s.most) - part;
            }
        }
        bool clamped = false;
        i64 next_free = free;
        u64 next_weights = weights;
        for (usize i = 0; i < count; ++i) {
            if (items[i].work.settled) {
                continue;
            }
            const Span& s = items[i].work.*along;
            const i64 part = free * static_cast<i64>(s.weight) / static_cast<i64>(weights);
            const bool low = part < s.least && off >= 0;
            const bool high = part > s.most && off <= 0;
            if (low || high) {
                items[i].work.size = low ? s.least : s.most;
                items[i].work.settled = true;
                clamped = true;
                next_free -= items[i].work.size;
                next_weights -= s.weight;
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
        for (usize i = 0; i < count; ++i) {
            if (!items[i].work.settled) {
                const Span& s = items[i].work.*along;
                passed += s.weight;
                const i64 end = free * static_cast<i64>(passed) / static_cast<i64>(weights);
                items[i].work.size = std::clamp(static_cast<i32>(end - taken), s.least, s.most);
                // What a full one cannot take goes to the next.
                taken += items[i].work.size;
            }
        }
        break;
    }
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
    return Extent{total(g, items, count, Axis::X), total(g, items, count, Axis::Y)};
}

void arrange(const Group& g, Item* items, usize count, const Rect& box) {
    if (count == 0) {
        return;
    }
    const Spans across(g, items, count, Axis::X);
    const Spans down(g, items, count, Axis::Y);
    for (usize i = 0; i < count; ++i) {
        items[i].work.across = across[i];
        items[i].work.down = down[i];
    }
    const i32 column = label_column(g, items, count);
    i32 room_x = std::max(0, width_of(box) - g.left - g.right);
    i32 room_y = std::max(0, height_of(box) - g.top - g.bottom);
    if (g.least_width) {
        room_x = std::min(room_x, std::max(0, total(g, items, count, Axis::X).least - g.left - g.right));
    }
    if (g.least_height) {
        room_y = std::min(room_y, std::max(0, total(g, items, count, Axis::Y).least - g.top - g.bottom));
    }
    const bool along_x = g.axis == Axis::X;
    const i32 room = along_x ? room_x : room_y;
    const i32 between = std::min(gaps(g, count), room);
    share(items, count, along_x ? &Item::Work::across : &Item::Work::down, room - between);
    i32 left_over = room - between;
    for (usize i = 0; i < count; ++i) {
        left_over -= items[i].work.size;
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
        const i32 gap_before = slots == 0 ? 0 : static_cast<i32>(i64{between} * index / slots);
        const i32 spread_before = spread ? static_cast<i32>(i64{left_over} * index / slots) : 0;
        const i32 start = at + gap_before + spread_before;
        const i32 size = items[i].work.size;
        at += size;
        const Span& other = along_x ? items[i].work.down : items[i].work.across;
        const i32 cross_room = along_x ? room_y : room_x;
        const i32 cross =
            std::min(cross_room, other.weight == 0 ? other.least
                                                   : std::clamp(cross_room, other.least, other.most));
        const i32 cross_at = aligned(along_x ? g.align_y : g.align_x, 0, cross_room, cross);
        Rect whole = along_x ? box_at(origin_x + start, origin_y + cross_at, size, cross)
                             : box_at(origin_x + cross_at, origin_y + start, cross, size);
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
