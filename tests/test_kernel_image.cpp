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
#include "kernel_image.hpp"

#include <cstring>

using namespace hombre;

namespace {

Segment segment(u64 paddr, u64 mem_size) {
    Segment seg{};
    seg.paddr = paddr;
    seg.vaddr = kKernelBase + paddr;
    seg.mem_size = mem_size;
    seg.file_size = mem_size;
    return seg;
}

ElfImage two_segments() {
    ElfImage image{};
    image.segments[0] = segment(0x100000, 0x1234);
    image.segments[1] = segment(0x200000, 0x5000);
    image.segment_count = 2;
    image.entry = kKernelBase + 0x100010;
    return image;
}

void page_range_rounds_out() {
    u64 start = 0;
    u64 end = 0;
    CHECK(kernel_page_range(0x100010, 0x1000, start, end));
    CHECK_EQ(start, 0x100000ull);
    CHECK_EQ(end, 0x102000ull);
    CHECK(kernel_page_range(0x100000, 0, start, end));
    CHECK_EQ(start, 0x100000ull);
    CHECK_EQ(end, 0x100000ull);
}

void page_range_refuses_wrapping() {
    u64 start = 0;
    u64 end = 0;
    CHECK(!kernel_page_range(0xFFFFFFFFFFFFF000ull, 0x2000, start, end));
    CHECK(!kernel_page_range(0xFFFFFFFFFFFFF001ull, 0x10, start, end));
    CHECK(kernel_page_range(0xFFFFFFFFFFFFE000ull, 0x1000, start, end));
}

void valid_layout_passes_and_spans_its_segments() {
    const ElfImage image = two_segments();
    CHECK_EQ(check_kernel_layout(image), KernelLayoutError::Ok);
    u64 start = 0;
    u64 end = 0;
    kernel_phys_span(image, start, end);
    CHECK_EQ(start, 0x100000ull);
    CHECK_EQ(end, 0x205000ull);
}

void empty_segments_take_no_room() {
    ElfImage image = two_segments();
    image.segments[2] = segment(0x3000000, 0);
    image.segment_count = 3;
    u64 start = 0;
    u64 end = 0;
    kernel_phys_span(image, start, end);
    CHECK_EQ(end, 0x205000ull);
}

void each_error_is_reported() {
    ElfImage image = two_segments();
    image.segment_count = 0;
    CHECK_EQ(check_kernel_layout(image), KernelLayoutError::NoSegments);

    image = two_segments();
    image.entry = kKernelBase + 0x101234;
    CHECK_EQ(check_kernel_layout(image), KernelLayoutError::EntryOutsideSegments);

    image = two_segments();
    image.segments[1].paddr = 0xFFFFFFFFFFFFF000ull;
    image.segments[1].vaddr = kKernelBase + image.segments[1].paddr;
    CHECK_EQ(check_kernel_layout(image), KernelLayoutError::AddressOverflow);

    image = two_segments();
    image.segments[1].vaddr += 0x1000;
    CHECK_EQ(check_kernel_layout(image), KernelLayoutError::NotAtKernelBase);

    image = two_segments();
    image.segments[1] = segment(kKernelWindowSize - 0x1000, 0x1001);
    CHECK_EQ(check_kernel_layout(image), KernelLayoutError::BeyondKernelWindow);
    image.segments[1] = segment(kKernelWindowSize - 0x1000, 0x1000);
    CHECK_EQ(check_kernel_layout(image), KernelLayoutError::Ok);
}

void messages_name_the_file() {
    CHECK_EQ(std::strcmp(to_string(KernelLayoutError::NoSegments),
                         "KERNEL.ELF invalid: no loadable segments"),
             0);
    CHECK_EQ(std::strcmp(to_string(KernelLayoutError::BeyondKernelWindow),
                         "KERNEL.ELF invalid: segment beyond the kernel window"),
             0);
}

}

int main() {
    page_range_rounds_out();
    page_range_refuses_wrapping();
    valid_layout_passes_and_spans_its_segments();
    empty_segments_take_no_room();
    each_error_is_reported();
    messages_name_the_file();
    return check::finish("test_kernel_image");
}
