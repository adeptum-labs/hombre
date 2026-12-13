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

#include "check.hpp"
#include "image/decode.hpp"
#include "libs/icon/icon_png.hpp"
#include "png_icon_fixtures.hpp"
#include "png_writer.hpp"

#include <cstdlib>
#include <vector>

using namespace hombre;
using namespace hombre::icon_png;
using hombre::png_icon_fixtures::IconChunk;
using hombre::png_icon_fixtures::pattern;
using hombre::png_icon_fixtures::png_icon;

namespace {

u32 be32_at(const std::vector<u8>& bytes, usize at) {
    return (u32{bytes[at]} << 24) | (u32{bytes[at + 1]} << 16) | (u32{bytes[at + 2]} << 8) |
           bytes[at + 3];
}

u32 count_chunks(const std::vector<u8>& file, const char* id) {
    u32 count = 0;
    usize pos = 8;
    while (pos + 8 <= file.size()) {
        const u32 length = be32_at(file, pos);
        const usize bytes = 12 + static_cast<usize>(length);
        if (bytes > file.size() - pos) {
            break;
        }
        bool same = true;
        for (u32 i = 0; i < 4; ++i) {
            same = same && file[pos + 4 + i] == static_cast<u8>(id[i]);
        }
        if (same) {
            ++count;
        }
        pos += bytes;
    }
    return count;
}

void* heap_alloc(void*, usize bytes) { return std::malloc(bytes); }

void heap_release(void*, void* block, usize) { std::free(block); }

void split_reads_a_dual_icon() {
    IconChunk icon;
    icon.num(attr::StackSize, 0x1000);
    const std::vector<u8> normal = pattern(24, 16, 0xFF00FF);
    const std::vector<u8> selected = pattern(24, 16, 0x00FFFF);
    const std::vector<u8> file = png_icon(24, 16, normal, selected, &icon);
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Ok);
    CHECK_EQ(layout.first.start, 0u);
    CHECK_EQ(layout.first.width, 24u);
    CHECK_EQ(layout.first.height, 16u);
    CHECK(layout.first.end > layout.first.start);
    CHECK(layout.has_second);
    CHECK_EQ(layout.second.start, layout.first.end);
    CHECK_EQ(layout.second.width, 24u);
    CHECK_EQ(layout.second.height, 16u);
    CHECK_EQ(layout.second.end, static_cast<u32>(file.size()));
    CHECK_EQ(layout.rest, layout.second.end);
    CHECK_EQ(layout.first.icon_chunk + 8, layout.first.icon_data);
    CHECK_EQ(layout.first.icon_bytes, static_cast<u32>(icon.bytes.size()));
    CHECK(layout.first.icon_crc_ok);
    CHECK_EQ(layout.second.icon_chunk, 0u);
}

void split_reads_a_single_icon_without_icon_chunk() {
    const std::vector<u8> file = png_icon(8, 8, pattern(8, 8, 0x112233), {}, nullptr);
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Ok);
    CHECK_EQ(layout.first.width, 8u);
    CHECK_EQ(layout.first.height, 8u);
    CHECK_EQ(layout.first.icon_chunk, 0u);
    CHECK(!layout.has_second);
    CHECK_EQ(layout.rest, layout.first.end);
    CHECK_EQ(layout.first.end, static_cast<u32>(file.size()));
}

void split_rejects_no_signature() {
    Layout layout;
    CHECK(split(nullptr, 0, layout) == Split::NotPng);
    const std::vector<u8> short_file = {0x89, 'P', 'N', 'G'};
    CHECK(split(short_file.data(), static_cast<u32>(short_file.size()), layout) ==
          Split::NotPng);
    const std::vector<u8> wrong(16, 0);
    CHECK(split(wrong.data(), static_cast<u32>(wrong.size()), layout) == Split::NotPng);
}

void split_rejects_a_cut_chunk() {
    const std::vector<u8> file = png_writer::rgba_png(16, 16, pattern(16, 16, 0x3366CC));
    Layout layout;
    // The IDAT chunk starts after the signature and IHDR: 8 + 12 + 13.
    CHECK(split(file.data(), 8 + 25 + 12 + 4, layout) == Split::Malformed);
}

void split_rejects_a_length_past_2_31() {
    std::vector<u8> file = png_writer::rgba_png(8, 8, pattern(8, 8, 0x3366CC));
    file[8] = 0x80;
    file[9] = 0x00;
    file[10] = 0x00;
    file[11] = 0x00;
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Malformed);
}

void split_rejects_ihdr_not_first() {
    std::vector<u8> file = png_writer::rgba_png(8, 8, pattern(8, 8, 0x3366CC));
    file[12] = 'I';
    file[13] = 'D';
    file[14] = 'A';
    file[15] = 'T';
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Malformed);
}

void split_rejects_a_side_over_256() {
    std::vector<u8> file = png_writer::rgba_png(16, 16, pattern(16, 16, 0x3366CC));
    file[16] = 0x00;
    file[17] = 0x00;
    file[18] = 0x01;
    file[19] = 0x01;
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Malformed);
}

void split_rejects_a_missing_iend() {
    std::vector<u8> file = png_writer::rgba_png(8, 8, pattern(8, 8, 0x3366CC));
    file.resize(file.size() - 12);
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Malformed);
}

void a_malformed_second_stream_is_left_as_rest() {
    const std::vector<u8> first = png_writer::rgba_png(8, 8, pattern(8, 8, 0x3366CC));
    std::vector<u8> file = first;
    file.insert(file.end(), kSignature, kSignature + sizeof kSignature);
    png_writer::be32(file, 100);
    file.insert(file.end(), {'I', 'D', 'A', 'T'});
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Ok);
    CHECK(!layout.has_second);
    CHECK_EQ(layout.rest, layout.first.end);
    CHECK_EQ(layout.first.end, static_cast<u32>(first.size()));
}

void a_bad_icon_crc_is_reported_not_rejected() {
    IconChunk icon;
    icon.num(attr::StackSize, 1);
    std::vector<u8> file = png_icon(8, 8, pattern(8, 8, 0x3366CC), {}, &icon);
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Ok);
    CHECK(layout.first.icon_crc_ok);
    file[layout.first.icon_chunk + 8 + layout.first.icon_bytes + 3] ^= 0xFF;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Ok);
    CHECK(layout.first.icon_chunk != 0);
    CHECK(!layout.first.icon_crc_ok);
}

void reader_reads_strings_without_padding() {
    IconChunk icon;
    icon.num(attr::StackSize, 0x1000)
        .text(attr::DefaultTool, "")
        .text(attr::ToolType, "(Icon)");
    Reader reader{icon.bytes.data(), static_cast<u32>(icon.bytes.size())};
    Item item;
    CHECK(reader.next(item));
    CHECK_EQ(item.tag, attr::StackSize);
    CHECK_EQ(item.at, 0u);
    CHECK_EQ(item.bytes, 8u);
    CHECK_EQ(item.value, 0x1000u);
    CHECK(reader.next(item));
    CHECK_EQ(item.tag, attr::DefaultTool);
    CHECK_EQ(item.at, 8u);
    CHECK_EQ(item.bytes, 5u);
    CHECK_EQ(item.text_bytes, 0u);
    CHECK(item.text == icon.bytes.data() + 12);
    CHECK(reader.next(item));
    CHECK_EQ(item.tag, attr::ToolType);
    CHECK_EQ(item.at, 13u);
    CHECK_EQ(item.bytes, 11u);
    CHECK_EQ(item.text_bytes, 6u);
    CHECK(item.text == icon.bytes.data() + 17);
    CHECK(!reader.next(item));
    CHECK(!reader.bad);
    CHECK_EQ(reader.pos, 24u);
}

void reader_stops_at_an_unterminated_string() {
    IconChunk icon;
    png_writer::be32(icon.bytes, attr::DefaultTool);
    icon.bytes.insert(icon.bytes.end(), {'a', 'b', 'c'});
    Reader reader{icon.bytes.data(), static_cast<u32>(icon.bytes.size())};
    Item item;
    CHECK(!reader.next(item));
    CHECK(reader.bad);
}

void reader_stops_at_a_short_number() {
    IconChunk icon;
    png_writer::be32(icon.bytes, attr::StackSize);
    icon.bytes.insert(icon.bytes.end(), {1, 2, 3});
    Reader reader{icon.bytes.data(), static_cast<u32>(icon.bytes.size())};
    Item item;
    CHECK(!reader.next(item));
    CHECK(reader.bad);
}

void reader_ends_at_a_zero_tag() {
    IconChunk icon;
    png_writer::be32(icon.bytes, 0);
    png_writer::be32(icon.bytes, 5);
    Reader reader{icon.bytes.data(), static_cast<u32>(icon.bytes.size())};
    Item item;
    CHECK(!reader.next(item));
    CHECK(!reader.bad);
    CHECK_EQ(reader.pos, 0u);
}

void reader_skips_an_unknown_tag_as_a_number() {
    IconChunk icon;
    icon.num(0x8000120D, 4);
    Reader reader{icon.bytes.data(), static_cast<u32>(icon.bytes.size())};
    Item item;
    CHECK(reader.next(item));
    CHECK_EQ(item.tag, 0x8000120Du);
    CHECK_EQ(item.value, 4u);
    CHECK_EQ(item.bytes, 8u);
    CHECK(!reader.next(item));
    CHECK(!reader.bad);
}

void parse_takes_the_last_value_and_counts_tool_types() {
    IconChunk icon;
    icon.num(attr::StackSize, 1)
        .num(attr::StackSize, 2)
        .text(attr::ToolType, "A")
        .text(attr::ToolType, "BB");
    Attrs attrs;
    parse(icon.bytes.data(), static_cast<u32>(icon.bytes.size()), attrs);
    CHECK(attrs.has[7]);  // StackSize's index
    CHECK_EQ(attrs.value[7], 2u);
    CHECK_EQ(attrs.tool_type_count, 2u);
    CHECK_EQ(attrs.tool_type_bytes, 5u);
    CHECK(!attrs.bad);
}

void encode_writes_owned_items_in_order() {
    const char default_tool[] = "C:More";
    const char tool_window[] = "CON:0/0/200/100";
    const u8 tool_types[] = {'D', 'O', 'N', 'O', 'T', 'W', 'A', 'I', 'T', 0,
                             'W', 'I', 'N', 'D', 'O', 'W', '=', 'C', 'O', 'N', ':', 0};
    Fields fields;
    fields.stack = 8192;
    fields.type = 3;
    fields.has_position = true;
    fields.icon_x = 40;
    fields.icon_y = 50;
    fields.has_drawer = true;
    fields.drawer_x = 20;
    fields.drawer_y = 30;
    fields.drawer_width = 600;
    fields.drawer_height = 199;
    fields.drawer_current_x = 5;
    fields.drawer_current_y = 6;
    fields.drawer_flags = 2;
    fields.view_modes = 1;
    fields.has_default_tool = true;
    fields.default_tool = reinterpret_cast<const u8*>(default_tool);
    fields.default_tool_bytes = sizeof default_tool - 1;
    fields.has_tool_window = true;
    fields.tool_window = reinterpret_cast<const u8*>(tool_window);
    fields.tool_window_bytes = sizeof tool_window - 1;
    fields.tool_types = tool_types;
    fields.tool_type_count = 2;
    fields.tool_type_bytes = sizeof tool_types;
    const u32 length = encode(fields, nullptr, 0, nullptr);
    std::vector<u8> out(length);
    CHECK_EQ(encode(fields, nullptr, 0, out.data()), length);

    IconChunk expected;
    expected.num(attr::StackSize, 8192)
        .num(attr::Type, 3)
        .num(attr::IconX, 40)
        .num(attr::IconY, 50)
        .num(attr::DrawerX, 20)
        .num(attr::DrawerY, 30)
        .num(attr::DrawerWidth, 600)
        .num(attr::DrawerHeight, 199)
        .num(attr::DrawerCurrentX, 5)
        .num(attr::DrawerCurrentY, 6)
        .num(attr::DrawerFlags2, 2)
        .num(attr::ViewModes, 1)
        .text(attr::DefaultTool, "C:More")
        .text(attr::ToolWindow, "CON:0/0/200/100")
        .text(attr::ToolType, "DONOTWAIT")
        .text(attr::ToolType, "WINDOW=CON:");
    CHECK(out == expected.bytes);
}

void encode_keeps_unknown_and_unowned_items() {
    IconChunk old;
    old.num(attr::Frameless, 1).num(attr::DrawerFlags, 0xFFFFFFF8).num(0x8000120D, 4);
    Fields fields;
    fields.stack = 0x1000;
    const u32 length =
        encode(fields, old.bytes.data(), static_cast<u32>(old.bytes.size()), nullptr);
    std::vector<u8> out(length);
    CHECK_EQ(encode(fields, old.bytes.data(), static_cast<u32>(old.bytes.size()), out.data()),
             length);
    IconChunk expected;
    expected.num(attr::StackSize, 0x1000)
        .num(attr::Type, 0)
        .num(attr::Frameless, 1)
        .num(attr::DrawerFlags, 0xFFFFFFF8)
        .num(0x8000120D, 4);
    CHECK(out == expected.bytes);
}

void encode_keeps_drawer_items_of_a_non_drawer_icon() {
    IconChunk old;
    old.num(attr::DrawerX, 1)
        .num(attr::DrawerY, 2)
        .num(attr::DrawerWidth, 3)
        .num(attr::DrawerHeight, 4)
        .num(attr::DrawerCurrentX, 5)
        .num(attr::DrawerCurrentY, 6)
        .num(attr::DrawerFlags2, 7)
        .num(attr::ViewModes, 8);
    Fields fields;
    fields.stack = 0x2000;
    const u32 length =
        encode(fields, old.bytes.data(), static_cast<u32>(old.bytes.size()), nullptr);
    std::vector<u8> out(length);
    CHECK_EQ(encode(fields, old.bytes.data(), static_cast<u32>(old.bytes.size()), out.data()),
             length);
    IconChunk expected;
    expected.num(attr::StackSize, 0x2000)
        .num(attr::Type, 0)
        .num(attr::DrawerX, 1)
        .num(attr::DrawerY, 2)
        .num(attr::DrawerWidth, 3)
        .num(attr::DrawerHeight, 4)
        .num(attr::DrawerCurrentX, 5)
        .num(attr::DrawerCurrentY, 6)
        .num(attr::DrawerFlags2, 7)
        .num(attr::ViewModes, 8);
    CHECK(out == expected.bytes);
}

void encode_writes_an_empty_default_tool() {
    Fields fields;
    fields.has_default_tool = true;
    const u32 length = encode(fields, nullptr, 0, nullptr);
    CHECK_EQ(length, 21u);  // StackSize, Type, and the empty DefaultTool
    std::vector<u8> out(length);
    CHECK_EQ(encode(fields, nullptr, 0, out.data()), length);
    IconChunk expected;
    expected.num(attr::StackSize, 0).num(attr::Type, 0).text(attr::DefaultTool, "");
    CHECK(out == expected.bytes);
}

void encode_position_replaces_only_the_position() {
    IconChunk old;
    old.num(attr::IconX, 1).num(attr::IconY, 2).num(attr::StackSize, 3).num(0x8000120D, 4);
    const u32 length =
        encode_position(old.bytes.data(), static_cast<u32>(old.bytes.size()), true, 10, 20,
                        nullptr);
    std::vector<u8> out(length);
    CHECK_EQ(encode_position(old.bytes.data(), static_cast<u32>(old.bytes.size()), true, 10, 20,
                             out.data()),
             length);
    IconChunk expected;
    expected.num(attr::IconX, 10)
        .num(attr::IconY, 20)
        .num(attr::StackSize, 3)
        .num(0x8000120D, 4);
    CHECK(out == expected.bytes);

    const u32 without =
        encode_position(old.bytes.data(), static_cast<u32>(old.bytes.size()), false, 0, 0,
                        nullptr);
    std::vector<u8> plain(without);
    CHECK_EQ(encode_position(old.bytes.data(), static_cast<u32>(old.bytes.size()), false, 0, 0,
                             plain.data()),
             without);
    IconChunk rest;
    rest.num(attr::StackSize, 3).num(0x8000120D, 4);
    CHECK(plain == rest.bytes);
}

void rewrite_puts_the_new_chunk_before_iend() {
    IconChunk old;
    old.num(attr::StackSize, 1);
    std::vector<u8> file = png_icon(16, 16, pattern(16, 16, 0xFF00FF), {}, &old);
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Ok);
    CHECK(layout.first.icon_chunk != 0);
    IconChunk fresh;
    fresh.num(attr::StackSize, 0x1000).text(attr::DefaultTool, "C:Test");
    const u32 length = rewrite(file.data(), static_cast<u32>(file.size()), layout,
                               fresh.bytes.data(), static_cast<u32>(fresh.bytes.size()),
                               nullptr);
    std::vector<u8> out(length);
    CHECK_EQ(rewrite(file.data(), static_cast<u32>(file.size()), layout, fresh.bytes.data(),
                     static_cast<u32>(fresh.bytes.size()), out.data()),
             length);
    Layout after;
    CHECK(split(out.data(), static_cast<u32>(out.size()), after) == Split::Ok);
    CHECK(after.first.icon_chunk != 0);
    CHECK_EQ(after.first.icon_bytes, static_cast<u32>(fresh.bytes.size()));
    CHECK(__builtin_memcmp(out.data() + after.first.icon_data, fresh.bytes.data(),
                           fresh.bytes.size()) == 0);
    const u32 stored = be32_at(out, after.first.icon_chunk + 8 + after.first.icon_bytes);
    CHECK_EQ(stored,
             png_writer::crc32(out.data() + after.first.icon_chunk + 4,
                               static_cast<usize>(after.first.icon_bytes) + 4));
    // The new chunk ends where the IEND chunk, 12 bytes, begins.
    CHECK_EQ(after.first.end - (after.first.icon_chunk + 12 + after.first.icon_bytes), 12u);
}

void rewrite_keeps_the_second_stream_byte_for_byte() {
    IconChunk icon;
    icon.num(attr::StackSize, 1);
    std::vector<u8> file =
        png_icon(16, 16, pattern(16, 16, 0xFF00FF), pattern(16, 16, 0x00FFFF), &icon);
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Ok);
    IconChunk fresh;
    fresh.num(attr::StackSize, 2);
    const u32 length = rewrite(file.data(), static_cast<u32>(file.size()), layout,
                               fresh.bytes.data(), static_cast<u32>(fresh.bytes.size()),
                               nullptr);
    std::vector<u8> out(length);
    CHECK_EQ(rewrite(file.data(), static_cast<u32>(file.size()), layout, fresh.bytes.data(),
                     static_cast<u32>(fresh.bytes.size()), out.data()),
             length);
    const u32 first_bytes = layout.first.end - 12 - layout.first.icon_bytes + 12 +
                            static_cast<u32>(fresh.bytes.size());
    CHECK_EQ(first_bytes + (static_cast<u32>(file.size()) - layout.first.end), length);
    for (usize i = 0; i < file.size() - layout.first.end; ++i) {
        CHECK_EQ(out[first_bytes + i], file[layout.first.end + i]);
    }
}

void rewrite_drops_every_old_icon_chunk_of_the_first_stream() {
    IconChunk first_icon;
    first_icon.num(attr::StackSize, 1);
    IconChunk second_icon;
    second_icon.num(attr::StackSize, 2);
    std::vector<u8> file = png_writer::rgba_png(8, 8, pattern(8, 8, 0x3366CC));
    file = png_writer::insert_before_iend(file, "icOn", first_icon.bytes);
    file = png_writer::insert_before_iend(file, "icOn", second_icon.bytes);
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Ok);
    CHECK_EQ(layout.first.icon_bytes, static_cast<u32>(first_icon.bytes.size()));
    IconChunk fresh;
    fresh.num(attr::StackSize, 3);
    const u32 length = rewrite(file.data(), static_cast<u32>(file.size()), layout,
                               fresh.bytes.data(), static_cast<u32>(fresh.bytes.size()),
                               nullptr);
    std::vector<u8> out(length);
    CHECK_EQ(rewrite(file.data(), static_cast<u32>(file.size()), layout, fresh.bytes.data(),
                     static_cast<u32>(fresh.bytes.size()), out.data()),
             length);
    CHECK_EQ(length, static_cast<u32>(file.size()) - 12 -
                         static_cast<u32>(first_icon.bytes.size()) - 12 -
                         static_cast<u32>(second_icon.bytes.size()) + 12 +
                         static_cast<u32>(fresh.bytes.size()));
    CHECK_EQ(count_chunks(out, "icOn"), 1u);
    Layout after;
    CHECK(split(out.data(), static_cast<u32>(out.size()), after) == Split::Ok);
    CHECK_EQ(after.first.icon_bytes, static_cast<u32>(fresh.bytes.size()));
    CHECK(__builtin_memcmp(out.data() + after.first.icon_data, fresh.bytes.data(),
                           fresh.bytes.size()) == 0);
}

void strip_leaves_a_decodable_png() {
    IconChunk icon;
    icon.num(attr::StackSize, 0x2000);
    const std::vector<u8> pixels = pattern(16, 16, 0x3366CC);
    const std::vector<u8> file = png_icon(16, 16, pixels, {}, &icon);
    Layout layout;
    CHECK(split(file.data(), static_cast<u32>(file.size()), layout) == Split::Ok);
    CHECK(layout.first.icon_chunk != 0);
    std::vector<u8> stripped(layout.first.end - layout.first.start);
    const u32 stripped_bytes = strip_icon_chunks(file.data(), layout.first, stripped.data());
    CHECK_EQ(stripped_bytes,
             static_cast<u32>(stripped.size()) - 12 - layout.first.icon_bytes);
    stripped.resize(stripped_bytes);
    std::vector<u8> decoded(pixels.size());
    const image::Allocator host{nullptr, heap_alloc, heap_release};
    const image::Allocator work{nullptr, heap_alloc, heap_release};
    const image::Progress progress{nullptr, nullptr};
    CHECK(image::decode(stripped.data(), stripped.size(), host, work, decoded.data(),
                        decoded.size(), progress) == image::Status::Ok);
    CHECK(decoded == pixels);
}

void to_planar_maps_clear_black_white_and_mask() {
    // A clear pixel, the workbench blue, white and black, left to right.
    const u8 argb[] = {
        0x00, 0x00, 0x00, 0x00, 0xFF, 0x66, 0x88, 0xBB,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00,
    };
    const u32 row = row_bytes(4);
    CHECK_EQ(row, 2u);
    u8 planes[2 * 2]{};
    u8 mask[2]{};
    to_planar(argb, 4, 1, planes, mask);
    CHECK_EQ(planes[0], 0x50u);
    CHECK_EQ(planes[1], 0u);
    CHECK_EQ(planes[2], 0x60u);
    CHECK_EQ(planes[3], 0u);
    CHECK_EQ(mask[0], 0x70u);
    CHECK_EQ(mask[1], 0u);
}

void make_selected_takes_two_thirds() {
    const u8 argb[] = {200, 255, 3, 254, 1, 0, 0, 0};
    u8 out[8]{};
    make_selected(argb, out, 2);
    CHECK_EQ(out[0], 200u);
    CHECK_EQ(out[1], 170u);
    CHECK_EQ(out[2], 2u);
    CHECK_EQ(out[3], 169u);
    CHECK_EQ(out[4], 1u);
    CHECK_EQ(out[5], 0u);
    CHECK_EQ(out[6], 0u);
    CHECK_EQ(out[7], 0u);
}

void rgba_to_argb_swaps() {
    u8 pixels[] = {1, 2, 3, 4, 5, 6, 7, 8};
    rgba_to_argb(pixels, 2);
    const u8 expected[] = {4, 1, 2, 3, 8, 5, 6, 7};
    for (u32 i = 0; i < 8; ++i) {
        CHECK_EQ(pixels[i], expected[i]);
    }
}

}

int main() {
    split_reads_a_dual_icon();
    split_reads_a_single_icon_without_icon_chunk();
    split_rejects_no_signature();
    split_rejects_a_cut_chunk();
    split_rejects_a_length_past_2_31();
    split_rejects_ihdr_not_first();
    split_rejects_a_side_over_256();
    split_rejects_a_missing_iend();
    a_malformed_second_stream_is_left_as_rest();
    a_bad_icon_crc_is_reported_not_rejected();
    reader_reads_strings_without_padding();
    reader_stops_at_an_unterminated_string();
    reader_stops_at_a_short_number();
    reader_ends_at_a_zero_tag();
    reader_skips_an_unknown_tag_as_a_number();
    parse_takes_the_last_value_and_counts_tool_types();
    encode_writes_owned_items_in_order();
    encode_keeps_unknown_and_unowned_items();
    encode_keeps_drawer_items_of_a_non_drawer_icon();
    encode_writes_an_empty_default_tool();
    encode_position_replaces_only_the_position();
    rewrite_puts_the_new_chunk_before_iend();
    rewrite_keeps_the_second_stream_byte_for_byte();
    rewrite_drops_every_old_icon_chunk_of_the_first_stream();
    strip_leaves_a_decodable_png();
    to_planar_maps_clear_black_white_and_mask();
    make_selected_takes_two_thirds();
    rgba_to_argb_swaps();
    return check::finish("test_icon_png");
}
