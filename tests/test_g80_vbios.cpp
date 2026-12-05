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
#include "g80_fake.hpp"
#include "g80_vbios_builder.hpp"

#include <vector>

using namespace hombre;
using namespace hombre::g80;
using g80_test::VbiosBuilder;

namespace {

VbiosInfo parse_good(const std::vector<u8>& image) {
    VbiosInfo info{};
    CHECK_EQ(parse_vbios(image.data(), image.size(), info), Refusal::None);
    return info;
}

Refusal refusal_of(VbiosBuilder& builder) {
    const std::vector<u8> image = builder.bytes();
    VbiosInfo info{};
    return parse_vbios(image.data(), image.size(), info);
}

VbiosMode strap_mode(const std::vector<u8>& image, const VbiosInfo& info, u32 strap) {
    VbiosMode mode{};
    const VbiosView view{image.data(), static_cast<u32>(image.size())};
    CHECK(vbios_strap_mode(view, info, strap, mode));
    return mode;
}

}

int main() {
    VbiosBuilder builder;
    std::vector<u8> image = builder.bytes();
    const VbiosInfo info = parse_good(image);
    CHECK_EQ(info.image_bytes, 0x10000u);
    CHECK_EQ(info.device_id, 0x0407u);
    CHECK(info.checksum_ok);
    CHECK(info.has_bit);
    CHECK(info.mobile);
    CHECK(info.has_pll_limits);
    CHECK_EQ(info.pll_version, 0x30u);
    CHECK_EQ(info.vpll0_ref_khz, 27000u);
    CHECK_EQ(info.vpll1_ref_khz, 27000u);
    CHECK(info.has_fp_table);
    CHECK_EQ(info.fp_table, 0x600u);
    CHECK(info.has_lvds_table);
    CHECK_EQ(info.lvds_table, 0x700u);
    CHECK(info.has_lvds);
    CHECK_EQ(info.lvds_head_mask, 3u);
    CHECK_EQ(info.lvds_sor, 0u);
    CHECK_EQ(info.lvds_edid_port, 1u);
    CHECK_EQ(info.lvds_bus, 0u);
    CHECK_EQ(info.lvds_edid_source, 0u);
    CHECK_EQ(info.lvds_sub_link_mask, 1u);
    CHECK(info.has_ddc);
    CHECK_EQ(info.ddc_port, 1u);
    CHECK_EQ(info.ddc_pad, 0x00e150u);

    const VbiosMode mode0 = strap_mode(image, info, 0);
    CHECK_EQ(mode0.clock_khz, 88750u);
    CHECK_EQ(mode0.hdisplay, 1440u);
    CHECK_EQ(mode0.hsync_start, 1488u);
    CHECK_EQ(mode0.hsync_end, 1520u);
    CHECK_EQ(mode0.htotal, 1600u);
    CHECK_EQ(mode0.vdisplay, 900u);
    CHECK_EQ(mode0.vsync_start, 903u);
    CHECK_EQ(mode0.vsync_end, 909u);
    CHECK_EQ(mode0.vtotal, 926u);
    CHECK(mode0.hsync_positive);
    CHECK(!mode0.vsync_positive);
    const VbiosMode mode1 = strap_mode(image, info, 1);
    CHECK_EQ(mode1.hdisplay, 1440u);
    VbiosMode unused{};
    const VbiosView full{image.data(), static_cast<u32>(image.size())};
    CHECK(!vbios_strap_mode(full, info, 0xf, unused));
    CHECK(!vbios_strap_mode(full, info, 2, unused));

    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.bad_signature()), Refusal::VbiosInvalid);
    }
    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.no_pcir()), Refusal::VbiosInvalid);
    }
    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.dcb_version(0x41)), Refusal::VbiosInvalid);
    }
    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.dcb_signature(0x12345678)), Refusal::VbiosInvalid);
    }
    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.dcb_pointer_past_end()), Refusal::VbiosInvalid);
    }
    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.entry_size(4)), Refusal::VbiosInvalid);
    }
    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.remove_lvds()), Refusal::NoLvdsInDcb);
    }
    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.second_lvds()), Refusal::AmbiguousLvds);
    }
    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.lvds_sor_mask(0)), Refusal::VbiosInvalid);
    }
    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.lvds_sor_mask(3)), Refusal::VbiosInvalid);
    }
    {
        VbiosBuilder bad;
        const VbiosInfo quiet = parse_good(bad.ccb_method(6).bytes());
        CHECK(!quiet.has_ddc);
    }
    {
        VbiosBuilder bad;
        const VbiosInfo quiet = parse_good(bad.ccb_port(1, 10).bytes());
        CHECK(!quiet.has_ddc);
    }
    {
        VbiosBuilder bad;
        CHECK_EQ(refusal_of(bad.ccb_port(1, 9)), Refusal::None);
        const VbiosInfo port = parse_good(bad.ccb_port(1, 9).bytes());
        CHECK(port.has_ddc);
        CHECK_EQ(port.ddc_port, 9u);
        CHECK_EQ(port.ddc_pad, 0x00e7b8u);
        const VbiosInfo other = parse_good(bad.ccb_port(1, 2).bytes());
        CHECK_EQ(other.ddc_port, 2u);
        CHECK_EQ(other.ddc_pad, 0x00e168u);
    }
    {
        VbiosBuilder bad;
        const VbiosInfo none = parse_good(bad.lvds_edid_port(0xf).bytes());
        CHECK(!none.has_ddc);
    }
    {
        VbiosBuilder bad;
        const VbiosInfo no_bit = parse_good(bad.no_bit().bytes());
        CHECK(!no_bit.has_bit);
        CHECK(!no_bit.mobile);
        CHECK(!no_bit.has_pll_limits);
        CHECK(!no_bit.has_fp_table);
    }
    {
        VbiosBuilder bad;
        const VbiosInfo no_bit = parse_good(bad.bit_token_count(65).bytes());
        CHECK(!no_bit.has_bit);
    }
    {
        VbiosBuilder bad;
        const VbiosInfo tolerant = parse_good(bad.bad_checksum().bytes());
        CHECK(!tolerant.checksum_ok);
        CHECK(tolerant.has_lvds);
    }
    {
        VbiosBuilder other;
        const VbiosInfo pll = parse_good(other.pll_version(0x40).bytes());
        CHECK(pll.has_pll_limits);
        CHECK_EQ(pll.pll_version, 0x40u);
        CHECK_EQ(pll.pll_ref_khz, 27000u);
    }
    {
        VbiosBuilder other;
        const VbiosInfo pll = parse_good(other.pll_version(0x50).bytes());
        CHECK(!pll.has_pll_limits);
    }

    {
        VbiosBuilder counted;
        CHECK_EQ(refusal_of(counted.dcb_entry_count(1)), Refusal::NoLvdsInDcb);
    }
    {
        VbiosBuilder zero;
        zero.remove_lvds().add_entry(0, 0).add_entry(0x01000303, 0x14);
        CHECK_EQ(refusal_of(zero), Refusal::NoLvdsInDcb);
    }
    {
        VbiosBuilder ones;
        ones.remove_lvds().add_entry(0xffffffff, 0).add_entry(0x01000303, 0x14);
        CHECK_EQ(refusal_of(ones), Refusal::NoLvdsInDcb);
    }
    {
        VbiosBuilder skip;
        skip.remove_lvds().add_entry(0x0000030f, 0).add_entry(0x01000303, 0x14);
        CHECK_EQ(refusal_of(skip), Refusal::None);
    }

    {
        VbiosBuilder truncated;
        const std::vector<u8> full_image = truncated.bytes();
        for (u32 length = 0; length <= 0x800; ++length) {
            std::vector<u8> copy = full_image;
            copy.resize(length);
            VbiosInfo partial{};
            (void)parse_vbios(copy.data(), static_cast<u32>(copy.size()), partial);
            VbiosView view{copy.data(), static_cast<u32>(copy.size())};
            VbiosMode mode{};
            (void)vbios_strap_mode(view, info, 0, mode);
        }
    }

    {
        g80_test::FakeG84 fake;
        u8 buffer[kG80VbiosMaxBytes];
        u32 bytes = 0;
        CHECK_EQ(read_vbios(fake, buffer, sizeof buffer, bytes), Refusal::None);
        CHECK_EQ(bytes, 0x10000u);
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        g80_test::FakeG84 fake;
        fake.poke(0x619f04, 0);
        u8 buffer[kG80VbiosMaxBytes];
        u32 bytes = 0;
        CHECK_EQ(read_vbios(fake, buffer, sizeof buffer, bytes), Refusal::VbiosMissing);
    }
    {
        g80_test::FakeG84 fake;
        fake.poke(0x619f04, 0);
        fake.set_legacy_rom(image);
        u8 buffer[kG80VbiosMaxBytes];
        u32 bytes = 0;
        CHECK_EQ(read_vbios(fake, buffer, sizeof buffer, bytes), Refusal::None);
        CHECK_EQ(bytes, 0x10000u);
    }
    {
        // An image that claims more than video memory holds is cut at its end.
        g80_test::FakeG84 fake;
        fake.set_vram_bytes(g80_test::FakeG84::kVbiosAddress + 0x8000);
        u8 buffer[kG80VbiosMaxBytes];
        u32 bytes = 0;
        CHECK_EQ(read_vbios_pramin(fake, buffer, sizeof buffer, bytes), Refusal::None);
        CHECK_EQ(bytes, 0x8000u);
        CHECK_EQ(fake.pramin_past_vram(), 0u);
    }
    {
        g80_test::FakeG84 fake;
        fake.set_vram_bytes(g80_test::FakeG84::kVbiosAddress);
        u8 buffer[kG80VbiosMaxBytes];
        u32 bytes = 0;
        CHECK_EQ(read_vbios_pramin(fake, buffer, sizeof buffer, bytes), Refusal::VbiosMissing);
        CHECK_EQ(fake.pramin_past_vram(), 0u);
    }
    {
        VbiosBuilder bad;
        const std::vector<u8> broken = bad.bad_signature().bytes();
        g80_test::FakeG84 fake;
        fake.install_vbios(broken);
        u8 buffer[kG80VbiosMaxBytes];
        u32 bytes = 0;
        CHECK_EQ(read_vbios(fake, buffer, sizeof buffer, bytes), Refusal::VbiosInvalid);
    }

    return check::finish("test_g80_vbios");
}
