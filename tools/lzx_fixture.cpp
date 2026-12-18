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

// Writes the LZX archive the archive boot checks mount, and optionally the
// bytes each entry must read back as:  lzx_fixture OUT.lzx [EXPECT_DIR]
// An entry's expected file is named like the entry with '/' replaced by '_'.

#include "tests/lzx_writer.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace lzx_test;

namespace {

std::vector<u8> text_of(const char* line, u32 repeats) {
    std::vector<u8> data;
    for (u32 i = 0; i < repeats; ++i) {
        for (const char* p = line; *p != '\0'; ++p) {
            data.push_back(static_cast<u8>(*p));
        }
        data.push_back(static_cast<u8>('0' + i % 10));
        data.push_back('\n');
    }
    return data;
}

Entry entry_of(const char* name, std::vector<u8> data, bool merged = false) {
    Entry entry;
    entry.name = name;
    entry.data = std::move(data);
    entry.merged = merged;
    entry.packed_date = pack_date(1999, 6, 24, 20, 30, 30);
    return entry;
}

bool write_file(const std::string& path, const std::vector<u8>& bytes) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) {
        return false;
    }
    const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    return std::fclose(f) == 0 && ok;
}

}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::fprintf(stderr, "usage: lzx_fixture OUT.lzx [EXPECT_DIR]\n");
        return 2;
    }
    const Entry stored = entry_of("stored.txt", text_of("a stored line, ", 40));
    const Entry verbatim = entry_of("verbatim/text.txt", text_of("verbatim block line ", 400));
    const Entry aligned = entry_of("aligned.txt", text_of("an aligned block line ", 900));
    const std::vector<Entry> group = {
        entry_of("merged/one.txt", text_of("first member ", 300), true),
        entry_of("merged/two.txt", text_of("second member ", 200), true),
        entry_of("merged/three.txt", text_of("third member ", 100), true),
    };
    Strategy plain;
    Strategy aligned_blocks;
    aligned_blocks.block_type = 3;

    std::vector<u8> archive = info_header();
    append_stored(archive, stored);
    append_stream(archive, verbatim, compress(verbatim.data, plain));
    append_stream(archive, aligned, compress(aligned.data, aligned_blocks));
    append_merged_group(archive, group, plain);
    if (!write_file(argv[1], archive)) {
        std::fprintf(stderr, "lzx_fixture: cannot write %s\n", argv[1]);
        return 1;
    }
    if (argc == 3) {
        std::vector<Entry> all = {stored, verbatim, aligned};
        all.insert(all.end(), group.begin(), group.end());
        for (const Entry& entry : all) {
            std::string name = entry.name;
            for (char& c : name) {
                c = c == '/' ? '_' : c;
            }
            if (!write_file(std::string(argv[2]) + "/" + name, entry.data)) {
                std::fprintf(stderr, "lzx_fixture: cannot write %s\n", name.c_str());
                return 1;
            }
        }
    }
    return 0;
}
