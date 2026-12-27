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

#include "form_parts.hpp"

#include "../../graphics/graphics.hpp"
#include "../../intuition/intuition.hpp"
#include "reaction_ndk.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;

namespace {

// The node after its struct Node, all longs.
constexpr u32 kMagic = 16;
constexpr u32 kText = 20;
constexpr u32 kImage = 24;
constexpr u32 kSelImage = 28;
constexpr u32 kUserData = 32;
constexpr u32 kHint = 36;
constexpr u32 kSeparator = 40;
constexpr u32 kDisabled = 44;
constexpr u32 kReadOnly = 48;
constexpr u32 kGround = 52;
constexpr u32 kPen = 56;
constexpr u32 kCopies = 60;
constexpr u32 kCopy = 64;  // the memory of a copied text, and how much
constexpr u32 kCopyBytes = 68;
constexpr u32 kNodeBytes = 72;

constexpr u32 kNoText = 0xFFFFFFFF;

constexpr NodeAttr kRadioAttrs[] = {{RBNA_Label, kText},
                                    {RBNA_UserData, kUserData},
                                    {RBNA_HintInfo, kHint},
                                    {RBNA_Disabled, kDisabled}};
constexpr NodeAttr kChooserAttrs[] = {{CNA_Text, kText},
                                      {CNA_Image, kImage},
                                      {CNA_SelImage, kSelImage},
                                      {CNA_UserData, kUserData},
                                      {CNA_Separator, kSeparator},
                                      {CNA_Disabled, kDisabled},
                                      {CNA_BGPen, kGround},
                                      {CNA_FGPen, kPen},
                                      {CNA_ReadOnly, kReadOnly},
                                      {CNA_CopyText, kCopies}};

bool is_node(Bus& b, const NodeKind& kind, u32 node) {
    return node != 0 && b.r32(node + kMagic) == kind.magic && b.ok();
}

void drop_copy(Bus& b, Exec& exec, u32 node) {
    const u32 copy = b.r32(node + kCopy);
    const u32 bytes = b.r32(node + kCopyBytes);
    b.w32(node + kCopy, 0);
    if (copy != 0 && b.ok()) {
        exec.free_mem(copy, bytes);
    }
}

}

const NodeKind kRadioNode{0x52424E44, kRadioAttrs, std::size(kRadioAttrs), RBNA_Label, 0};
const NodeKind kChooserNode{0x43484E44, kChooserAttrs, std::size(kChooserAttrs), CNA_Text,
                            CNA_CopyText};

u32 domain_draw_info(Bus& b, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    return draw_info != 0 ? draw_info : tags::data(b, GA_DrawInfo, b.r32(msg + gpd_Attrs), 0);
}

void put_domain(Bus& b, u32 msg, i64 width, i64 height, Grows grows) {
    if (b.r32(msg + gpd_Which) == GDOMAIN_MAXIMUM) {
        width = grows == Grows::Neither ? width : sombrero::kNoLimit;
        height = grows == Grows::Both ? sombrero::kNoLimit : height;
    }
    b.w32(msg + gpd_Domain, 0);
    b.w16(msg + gpd_Domain + 4, static_cast<u32>(std::min<i64>(width, sombrero::kNoLimit)));
    b.w16(msg + gpd_Domain + 6, static_cast<u32>(std::min<i64>(height, sombrero::kNoLimit)));
}

Chars formatted(Bus& b, Exec& exec, const Chars& format, u32 args) {
    if (args == 0 || format.empty()) {
        return format;
    }
    const u32 bytes = format.size() + 1;
    const u32 at = exec.alloc_mem(bytes, MEMF_PUBLIC);
    if (at == 0) {
        return format;
    }
    for (u32 i = 0; i < format.size(); ++i) {
        b.w8(at + i, format[i]);
    }
    b.w8(at + bytes - 1, 0);
    NothrowArray<u8> out;
    struct Take {
        NothrowArray<u8>& out;
        bool put(u32 c) {
            return out.push_back(static_cast<u8>(c)) && out.size() < kMostText;
        }
    } take{out};
    exec.format_text(b, at, args, FormatSink(take));
    exec.free_mem(at, bytes);
    Chars said;
    (void)said.copy(out.begin(), out.size());
    return said;
}

i32 width_in(Graphics& graphics, const sombrero::Font& font, const KeyText& label) {
    return static_cast<i32>(
        graphics.text_width(font.id, label.chars.data(), label.chars.size()));
}

u32 make_node(m68k::Machine& m, Exec& exec, const NodeKind& kind, i32 priority, u32 tags) {
    const u32 node = exec.alloc_mem(kNodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (node == 0) {
        return 0;
    }
    Bus b(m);
    b.w8(node + LN_PRI, static_cast<u32>(priority) & 0xFF);
    b.w32(node + kMagic, kind.magic);
    b.w32(node + kPen, 0xFFFFFFFF);
    b.w32(node + kGround, 0xFFFFFFFF);
    set_node(m, exec, kind, node, tags);
    return node;
}

void free_node(m68k::Machine& m, Exec& exec, const NodeKind& kind, u32 node) {
    Bus b(m);
    if (is_node(b, kind, node)) {
        drop_copy(b, exec, node);
        b.w32(node + kMagic, 0);
        exec.free_mem(node, kNodeBytes);
    }
}

void set_node(m68k::Machine& m, Exec& exec, const NodeKind& kind, u32 node, u32 tags) {
    Bus b(m);
    if (!is_node(b, kind, node)) {
        return;
    }
    if (kind.copy_text != 0) {
        // Wherever it stands in the list, it counts for the text.
        b.w32(node + kCopies, tags::data(b, kind.copy_text, tags, b.r32(node + kCopies)));
    }
    for (Tags t(b, tags); t.next();) {
        u32 data = t.data;
        if (t.tag == kind.text && b.r32(node + kCopies) != 0) {
            Chars text;
            const bool read = read_text(b, t.data, text);
            const u32 bytes = text.size() + 1;
            const u32 copy = read ? exec.alloc_mem(bytes, MEMF_PUBLIC) : 0;
            if (copy == 0) {
                return;
            }
            for (u32 i = 0; i < text.size(); ++i) {
                b.w8(copy + i, text[i]);
            }
            b.w8(copy + text.size(), 0);
            drop_copy(b, exec, node);
            b.w32(node + kCopy, copy);
            b.w32(node + kCopyBytes, bytes);
            data = copy;
        }
        for (u32 i = 0; i < kind.attr_count; ++i) {
            if (kind.attrs[i].tag == t.tag) {
                b.w32(node + kind.attrs[i].at, data);
            }
        }
        if (t.tag == kind.text) {
            b.w32(node + LN_NAME, data);
        }
    }
}

void get_node(m68k::Machine& m, const NodeKind& kind, u32 node, u32 tags) {
    Bus b(m);
    if (!is_node(b, kind, node)) {
        return;
    }
    for (Tags t(b, tags); t.next();) {
        for (u32 i = 0; i < kind.attr_count; ++i) {
            if (kind.attrs[i].tag == t.tag) {
                b.w32(t.data, b.r32(node + kind.attrs[i].at));
            }
        }
    }
}

bool Labels::add(Bus& b, Rows& rows, LabelRow label, u32 text) {
    label.first = rows.chars.size();
    for (; text != 0 && label.length < kMostText; ++label.length) {
        const u32 c = b.r8(text + label.length);
        if (c == 0) {
            break;
        }
        if (!b.ok() || !rows.chars.push_back(static_cast<u8>(c))) {
            return false;
        }
    }
    return b.ok() && rows.rows.push_back(label);
}

bool Labels::read_list(m68k::Machine& m, u32 list) {
    sombrero::Shared<Rows> fresh;
    if (list != 0 && list != kNoText) {
        Bus b(m);
        fresh = sombrero::Shared<Rows>::make();
        if (!fresh) {
            return false;
        }
        ListLoop loop;
        for (u32 node = b.r32(list); node != 0 && b.r32(node) != 0 && b.ok() && !loop.met(node);
             node = b.r32(node)) {
            // A plain node may lie at the end of memory.
            Bus plain(m);
            const u32 magic = plain.r32(node + kMagic);
            const bool ours =
                plain.ok() && (magic == kRadioNode.magic || magic == kChooserNode.magic);
            LabelRow label;
            label.node = node;
            if (!ours) {
                if (!add(b, *fresh, label, b.r32(node + LN_NAME))) {
                    return false;
                }
                continue;
            }
            label.image = b.r32(node + kImage);
            label.selected_image = b.r32(node + kSelImage);
            label.pen = pen_value(b.r32(node + kPen));
            label.ground = pen_value(b.r32(node + kGround));
            label.separator = b.r32(node + kSeparator) != 0;
            label.disabled = b.r32(node + kDisabled) != 0;
            label.read_only = b.r32(node + kReadOnly) != 0;
            if (!add(b, *fresh, label, b.r32(node + kText))) {
                return false;
            }
        }
        if (!b.ok()) {
            return false;
        }
    }
    rows_ = std::move(fresh);
    return true;
}

bool Labels::read_array(m68k::Machine& m, u32 array) {
    sombrero::Shared<Rows> fresh;
    if (array != 0 && array != kNoText) {
        Bus b(m);
        fresh = sombrero::Shared<Rows>::make();
        if (!fresh) {
            return false;
        }
        for (;; array += 4) {
            const u32 text = b.r32(array);
            if (text == 0 || !b.ok()) {
                break;
            }
            LabelRow label;
            label.separator = text == kNoText;
            if (!add(b, *fresh, label, label.separator ? 0 : text)) {
                return false;
            }
        }
        if (!b.ok()) {
            return false;
        }
    }
    rows_ = std::move(fresh);
    return true;
}

}
