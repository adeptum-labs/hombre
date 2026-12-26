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

// What a 68040 leaves to its support software: the functions, the constants
// and packed decimal. The numbers in the table are the nearest ones to values
// worked out to 180 digits.

#include "check.hpp"
#include "m68k/fpu.hpp"
#include "m68k/fpu_decimal.hpp"
#include "m68k/fpu_float.hpp"

#include <cstdlib>
#include <cstring>
#include <initializer_list>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::m68k::fpu;

namespace {

struct Value {
    u32 operation;
    FpuRegister argument;
    FpuRegister result;
};

const Value kValues[] = {
    {0x02, {{0x3FD70000, 0xE513270E, 0x269E0D37}}, {{0x3FD70000, 0xE513270E, 0x269E0D37}}},
    {0x02, {{0x40010000, 0xDD9DC9F8, 0x1818E811}}, {{0x40070000, 0xFE7A7968, 0x8C6E4C83}}},
    {0x02, {{0xBFD70000, 0xEF03675A, 0x1600A35A}}, {{0xBFD70000, 0xEF03675A, 0x1600A35A}}},
    {0x02, {{0x40040000, 0xECAD4A26, 0x8D116ECE}}, {{0x40530000, 0xA4A348D1, 0x55BAB712}}},
    {0x02, {{0x40040000, 0xA0000000, 0x00000000}}, {{0x40370000, 0xD11069CB, 0xCB97545A}}},
    {0x02, {{0x3FB90000, 0xF9EBDACC, 0x0CB1E29C}}, {{0x3FB90000, 0xF9EBDACC, 0x0CB1E29C}}},
    {0x02, {{0xBFF50000, 0xCA23D596, 0x2217BEAD}}, {{0xBFF50000, 0xCA23DAD6, 0x7640882E}}},
    {0x02, {{0x3FD70000, 0xCEF8AA38, 0x92276658}}, {{0x3FD70000, 0xCEF8AA38, 0x92276658}}},
    {0x02, {{0xBFD70000, 0xB01850C5, 0xA38FD547}}, {{0xBFD70000, 0xB01850C5, 0xA38FD547}}},
    {0x06, {{0x5F3F0000, 0x907A70C3, 0x1012F037}}, {{0x400B0000, 0xAD4A636A, 0xBBCFCE1E}}},
    {0x06, {{0x3FFF0000, 0x881ED162, 0xAE2EB154}}, {{0x3FFE0000, 0xB9709F4D, 0x3843BF49}}},
    {0x06, {{0xBFFE0000, 0xF403E430, 0xEC66A787}}, {{0xC0000000, 0xC3F03E6C, 0x227DBFBA}}},
    {0x06, {{0x3FEB0000, 0xB2F14C94, 0x2E05319A}}, {{0x3FEB0000, 0xB2F144C2, 0xE75ACF05}}},
    {0x06, {{0x40130000, 0xFEBFF206, 0x86734721}}, {{0x40020000, 0xE8D1B28A, 0xBF3A5368}}},
    {0x06, {{0x40630000, 0x92BD4ACE, 0xFAECBD38}}, {{0x40050000, 0x8AE716D8, 0x6B016FDB}}},
    {0x06, {{0x40130000, 0xD790F82E, 0xC1D3FCFF}}, {{0x40020000, 0xE6259C6A, 0x3294A43A}}},
    {0x06, {{0x40630000, 0xAB1031D0, 0xF646E1F4}}, {{0x40050000, 0x8B359E05, 0x237FE094}}},
    {0x06, {{0x3FFF0000, 0xD17F9ACA, 0xE01F5057}}, {{0x3FFE0000, 0xF833297A, 0xFB3C172D}}},
    {0x08, {{0xBFD70000, 0xFF26144B, 0x98289FCD}}, {{0xBFD70000, 0xFF26144B, 0x972A52EB}}},
    {0x08, {{0xC00A0000, 0xC51ABD81, 0xF1D69ED6}}, {{0xBFFF0000, 0x80000000, 0x00000000}}},
    {0x08, {{0xC0070000, 0xBB2D420F, 0x0F88080B}}, {{0xBFFF0000, 0x80000000, 0x00000000}}},
    {0x08, {{0xBFFD0000, 0xD269A9A5, 0xAE658F33}}, {{0xBFFD0000, 0xAC89B571, 0xD0691869}}},
    {0x08, {{0xBFB90000, 0xAB2CD31E, 0xE3151288}}, {{0xBFB90000, 0xAB2CD31E, 0xE3151288}}},
    {0x08, {{0x40000000, 0xAB0537E6, 0x5AFFB229}}, {{0x40020000, 0xD78BFE4F, 0xD10ADFAB}}},
    {0x08, {{0x3FFF0000, 0xA1000000, 0x00000000}}, {{0x40000000, 0xA1224AEA, 0x5E9E4F98}}},
    {0x08, {{0x3FF50000, 0xFF1B103C, 0xDF1582B0}}, {{0x3FF50000, 0xFF5AA887, 0xA37C7FB5}}},
    {0x08, {{0x3FFF0000, 0xC720771F, 0x8CA81811}}, {{0x40000000, 0xEF404B7E, 0x4DA123CE}}},
    {0x09, {{0xC0010000, 0xB4D66A3A, 0x47469A4D}}, {{0xBFFE0000, 0xFFFE61CF, 0xE4DB37B7}}},
    {0x09, {{0x3FFB0000, 0xF52DDF5D, 0x616499C9}}, {{0x3FFB0000, 0xF403BA4E, 0xBC0FC4BD}}},
    {0x09, {{0x3FB90000, 0xA8000000, 0x00000000}}, {{0x3FB90000, 0xA8000000, 0x00000000}}},
    {0x09, {{0xBFFF0000, 0xAEAE05CF, 0x96D0CC5F}}, {{0xBFFE0000, 0xE0A23A69, 0xA0E3CB77}}},
    {0x09, {{0xBFFB0000, 0xDE000000, 0x00000000}}, {{0xBFFB0000, 0xDD2271F0, 0xA3679FBC}}},
    {0x09, {{0x40060000, 0xF341E07A, 0x83F73F16}}, {{0x3FFF0000, 0x80000000, 0x00000000}}},
    {0x09, {{0xC0040000, 0xF3AED0B6, 0xC7AC1491}}, {{0xBFFF0000, 0x80000000, 0x00000000}}},
    {0x09, {{0xBFB90000, 0xFB45145C, 0x1A81682C}}, {{0xBFB90000, 0xFB45145C, 0x1A81682C}}},
    {0x09, {{0x3FEB0000, 0xF0000000, 0x00000000}}, {{0x3FEB0000, 0xEFFFFFFF, 0xFEE6C000}}},
    {0x0A, {{0x40450000, 0x9A358CA0, 0x0D75985D}}, {{0x3FFF0000, 0xC90FDAA2, 0x2168C235}}},
    {0x0A, {{0x3FEB0000, 0xDD000000, 0x00000000}}, {{0x3FEB0000, 0xDCFFFFFF, 0xFF2465F9}}},
    {0x0A, {{0x43E70000, 0xE050914A, 0x9D33A01C}}, {{0x3FFF0000, 0xC90FDAA2, 0x2168C235}}},
    {0x0A, {{0xC0040000, 0x9A2EF80F, 0x58EE8571}}, {{0xBFFF0000, 0xC5BDF0CA, 0xB87E78BC}}},
    {0x0A, {{0xC0040000, 0xFE000000, 0x00000000}}, {{0xBFFF0000, 0xC70BDD7D, 0x44B8596A}}},
    {0x0A, {{0x40000000, 0xA4E4E25A, 0x15FC899E}}, {{0x3FFF0000, 0x99AC2721, 0xF99E4BD0}}},
    {0x0A, {{0x40130000, 0xD42FDDBB, 0x7A86F7A2}}, {{0x3FFF0000, 0xC90FD5CE, 0xB11B17E8}}},
    {0x0A, {{0xBFFB0000, 0x87000000, 0x00000000}}, {{0xBFFB0000, 0x86CE12DA, 0x28E1D838}}},
    {0x0A, {{0xC3E70000, 0x86EC41AD, 0xEA057543}}, {{0xBFFF0000, 0xC90FDAA2, 0x2168C235}}},
    {0x0C, {{0xBFF70000, 0xD86F40F6, 0xB239F3C7}}, {{0xBFF70000, 0xD86FA819, 0xF090E33F}}},
    {0x0C, {{0x3FF70000, 0xC59DB916, 0x5B0EE76F}}, {{0x3FF70000, 0xC59E0797, 0xE52F0618}}},
    {0x0C, {{0x3FFD0000, 0xCFBF3360, 0x9CFC8652}}, {{0x3FFD0000, 0xD5EA975A, 0x533465B2}}},
    {0x0C, {{0x3FFD0000, 0xCDA6C6FD, 0xBD685167}}, {{0x3FFD0000, 0xD3A0435E, 0xFF7328C1}}},
    {0x0C, {{0x3FFE0000, 0xBB2313F5, 0x5B06258E}}, {{0x3FFE0000, 0xD1DDE58E, 0x9C29072E}}},
    {0x0C, {{0x3FF70000, 0xC2594052, 0x78E4B98D}}, {{0x3FF70000, 0xC2598AFF, 0x7D8BAED4}}},
    {0x0C, {{0xBFF70000, 0xB91EE9E5, 0xEFE09F07}}, {{0xBFF70000, 0xB91F2A6F, 0x17225C4B}}},
    {0x0C, {{0x3FF70000, 0xF8000000, 0x00000000}}, {{0x3FF70000, 0xF8009B2A, 0x5B7331A1}}},
    {0x0C, {{0x3FB90000, 0xFC394724, 0x9FC2D0A1}}, {{0x3FB90000, 0xFC394724, 0x9FC2D0A1}}},
    {0x0D, {{0x3FFE0000, 0xCCB573D9, 0x5810D60E}}, {{0x3FFF0000, 0x8C7EED13, 0xABA319E8}}},
    {0x0D, {{0x3FB90000, 0xB6246771, 0xC8450070}}, {{0x3FB90000, 0xB6246771, 0xC8450070}}},
    {0x0D, {{0xBFFE0000, 0xCA04C79F, 0x6F15B6AD}}, {{0xBFFF0000, 0x88D971A3, 0x2F8D06A7}}},
    {0x0D, {{0xBFB90000, 0xB8C9817A, 0xF8BE8831}}, {{0xBFB90000, 0xB8C9817A, 0xF8BE8831}}},
    {0x0D, {{0x3FFE0000, 0x95BD448F, 0xF26149ED}}, {{0x3FFE0000, 0xAB7F144C, 0x7E0F72AE}}},
    {0x0D, {{0xBFFE0000, 0xA6B1CFFC, 0x070D7109}}, {{0xBFFE0000, 0xC6FCBAD6, 0xE13678D2}}},
    {0x0D, {{0xBFF70000, 0xFAF55496, 0x988AF3FB}}, {{0xBFF70000, 0xFAF69629, 0x2799EDA2}}},
    {0x0D, {{0x3FFE0000, 0x85000000, 0x00000000}}, {{0x3FFE0000, 0x9360E935, 0xA5C27F51}}},
    {0x0D, {{0xBFFD0000, 0xA3A5EF88, 0xEF02090B}}, {{0xBFFD0000, 0xA996F36E, 0x233BA9CA}}},
    {0x0E, {{0xBFFE0000, 0x872A98D2, 0x3606DEFC}}, {{0xBFFE0000, 0x80F91F38, 0x0F4C460A}}},
    {0x0E, {{0xBFFF0000, 0xC38084A0, 0x3D93FD4C}}, {{0xBFFE0000, 0xFFC22F42, 0x78A0D24E}}},
    {0x0E, {{0x40630000, 0xA18E0B7B, 0xD58DCDB4}}, {{0xBFFE0000, 0x8A59CC4A, 0xAD2902DB}}},
    {0x0E, {{0xFE7F0000, 0xA997F351, 0x754A09CD}}, {{0xBFFE0000, 0xFBABE941, 0x27FEE962}}},
    {0x0E, {{0x40130000, 0xA179B37D, 0x806C10B5}}, {{0x3FFE0000, 0xE9B4E9BB, 0x8833485B}}},
    {0x0E, {{0x403E0000, 0xF0AC06AC, 0xDF703017}}, {{0xBFFD0000, 0xB164FE10, 0x955FFE22}}},
    {0x0E, {{0x40040000, 0xAC000000, 0x00000000}}, {{0xBFFE0000, 0xD4EF3085, 0x3A889772}}},
    {0x0E, {{0x40000000, 0x8E752FDF, 0x1ECE615D}}, {{0x3FFE0000, 0xCB00F2F3, 0x2EC61B28}}},
    {0x0E, {{0xC3E70000, 0x8E317041, 0x87DDAEB7}}, {{0x3FFE0000, 0xD9FC8DD8, 0x60C5A1D2}}},
    {0x0F, {{0x3FFE0000, 0x8F6F915F, 0xE21B37CA}}, {{0x3FFE0000, 0xA09ACE62, 0x57B5226A}}},
    {0x0F, {{0xC0130000, 0x99000000, 0x00000000}}, {{0x3FFB0000, 0xB53AFA19, 0x48923C37}}},
    {0x0F, {{0xC0000000, 0x90000000, 0x00000000}}, {{0x3FFF0000, 0x9E8B5987, 0xCD6E74E5}}},
    {0x0F, {{0x40630000, 0x9B2BD6C0, 0x816BEE06}}, {{0x3FFE0000, 0x8AF13454, 0x88C8FA12}}},
    {0x0F, {{0xC0130000, 0x888564E8, 0x8216858F}}, {{0x40000000, 0xB966D962, 0x9E67A716}}},
    {0x0F, {{0xC0130000, 0x85F1115B, 0xB2FFF17B}}, {{0x40010000, 0x824C9266, 0x0F00A001}}},
    {0x0F, {{0xBFFB0000, 0xD70A39D1, 0x33DCD77F}}, {{0xBFFB0000, 0xD7D56E77, 0x4E8179AD}}},
    {0x0F, {{0xBFEB0000, 0xF12EA6B3, 0x6471FDE4}}, {{0xBFEB0000, 0xF12EA6B3, 0x658F6B26}}},
    {0x0F, {{0x403F0000, 0x92B80AED, 0x6DA79A87}}, {{0x3FFA0000, 0xEFBE8AFA, 0xDBE944CC}}},
    {0x10, {{0x400A0000, 0xE5A3863E, 0x1F525265}}, {{0x54B30000, 0xDBB252A9, 0x67D2E05A}}},
    {0x10, {{0xBFF50000, 0xA49A4584, 0x5DBE3023}}, {{0x3FFE0000, 0xFFADC016, 0x93C00D17}}},
    {0x10, {{0x3FFF0000, 0xBF268EA0, 0x3836E865}}, {{0x40010000, 0x8E772CF3, 0x1D40A73B}}},
    {0x10, {{0x3FF50000, 0xFD68373B, 0x29ACF1A5}}, {{0x3FFF0000, 0x803F69BD, 0xD7B7DDD7}}},
    {0x10, {{0xBFFE0000, 0x83FEB17B, 0xFE7B8AE4}}, {{0x3FFE0000, 0x98DE1CFF, 0x0003C612}}},
    {0x10, {{0x400A0000, 0xD18AE452, 0x5B4B1B75}}, {{0x52E30000, 0xEE2CEBBD, 0xFC38EE0F}}},
    {0x10, {{0xC0000000, 0x8DD63CB9, 0x5685D624}}, {{0x3FFB0000, 0xDF47302D, 0x06FC5004}}},
    {0x10, {{0xC0010000, 0xD4DD0BA5, 0x626467BA}}, {{0x3FF50000, 0xA94627E5, 0x977A9BFB}}},
    {0x10, {{0x3FD70000, 0xFC2E6A59, 0x1CE3BC0C}}, {{0x3FFF0000, 0x80000000, 0x00FC2E6A}}},
    {0x11, {{0x3FFD0000, 0xE7000000, 0x00000000}}, {{0x3FFF0000, 0xAEFEC816, 0xA3E32457}}},
    {0x11, {{0xBFFF0000, 0xEC18D982, 0xD1DCEC53}}, {{0x3FFD0000, 0x8E9108FC, 0xDA443796}}},
    {0x11, {{0xC00A0000, 0x92000000, 0x00000000}}, {{0x36DF0000, 0x80000000, 0x00000000}}},
    {0x11, {{0x3FFF0000, 0x8EBA0EA8, 0x4770A087}}, {{0x40000000, 0x8AA03AFB, 0xDDDC0BDE}}},
    {0x11, {{0x40070000, 0xF037AFC6, 0x44D82A53}}, {{0x41DF0000, 0xAD0D0087, 0x4A5E04BD}}},
    {0x11, {{0x3FD70000, 0x9B000000, 0x00000000}}, {{0x3FFF0000, 0x80000000, 0x006B7015}}},
    {0x11, {{0x3FFE0000, 0xF42A8063, 0x1F2642AA}}, {{0x3FFF0000, 0xF7ED65B2, 0xD2C17BD5}}},
    {0x11, {{0xC0040000, 0xED3A32A8, 0x6AF25748}}, {{0x3FC30000, 0xCEF43788, 0xE130E401}}},
    {0x11, {{0x3FF50000, 0xBD000000, 0x00000000}}, {{0x3FFF0000, 0x8020C47F, 0xEC312118}}},
    {0x12, {{0xC0070000, 0xB3A71568, 0x2E5F950C}}, {{0x3B550000, 0xAA7BF122, 0x4BA57F4D}}},
    {0x12, {{0xC0000000, 0xB4B3FF60, 0xC26E7A42}}, {{0x3FF50000, 0xC4CCA4C7, 0x5EF7A8BE}}},
    {0x12, {{0xBFB90000, 0xC540F426, 0x2D8AD8C0}}, {{0x3FFF0000, 0x80000000, 0x00000000}}},
    {0x12, {{0x400A0000, 0x83EDB920, 0x09758340}}, {{0x5B630000, 0x8ADC2460, 0xC29C8F6F}}},
    {0x12, {{0xBFFB0000, 0xB0803889, 0xFA619774}}, {{0x3FFE0000, 0xD1EC068B, 0xDA465270}}},
    {0x12, {{0xC0070000, 0xA887AE22, 0x1B35411B}}, {{0x3B9F0000, 0x9EC8665E, 0x1A7671F6}}},
    {0x12, {{0xC0010000, 0xE3838B9E, 0xD5A9422A}}, {{0x3FE70000, 0xA6C58726, 0xA440AA2B}}},
    {0x12, {{0x3FFE0000, 0xFB813921, 0x37161C16}}, {{0x40020000, 0x99A8EEA2, 0xF55FB9E7}}},
    {0x12, {{0x3FFF0000, 0xBA000000, 0x00000000}}, {{0x40030000, 0xE3195003, 0xD16DC71A}}},
    {0x14, {{0x017F0000, 0x8DEC6823, 0xFB5C9D56}}, {{0xC00C0000, 0xAD4901AB, 0xA2702CC0}}},
    {0x14, {{0x3FFC0000, 0xC1000000, 0x00000000}}, {{0xBFFF0000, 0xD59AA2D1, 0xEF41222A}}},
    {0x14, {{0x40630000, 0xE1000000, 0x00000000}}, {{0x40050000, 0x8BC1F086, 0xB514CDE7}}},
    {0x14, {{0x3FFC0000, 0x8B94AF3A, 0x4B05E1AE}}, {{0xBFFF0000, 0xFF14FE53, 0x15D866B4}}},
    {0x14, {{0x3FFF0000, 0xC3000000, 0x00000000}}, {{0x3FFD0000, 0xD7894992, 0x3BC3588A}}},
    {0x14, {{0x017F0000, 0xD2D31E1B, 0x8C0D0033}}, {{0xC00C0000, 0xAD476C6F, 0x0AEC99AC}}},
    {0x14, {{0x3FFC0000, 0xB7C60E98, 0x4F3E885E}}, {{0xBFFF0000, 0xDBDFC944, 0x4D72372C}}},
    {0x14, {{0x40130000, 0xF9000000, 0x00000000}}, {{0x40020000, 0xE8743029, 0x930DA3EB}}},
    {0x14, {{0x3F9B0000, 0x81365ACC, 0x3F88AF59}}, {{0xC0050000, 0x8A9C4F25, 0xFB737BF5}}},
    {0x15, {{0x40630000, 0xA4D4589C, 0x16FA1421}}, {{0x40030000, 0xF1B3DD51, 0xD7DBE838}}},
    {0x15, {{0x3F9B0000, 0xCD000000, 0x00000000}}, {{0xC0030000, 0xEF300987, 0x67E8C5BA}}},
    {0x15, {{0x5F3F0000, 0xDA6E6D8E, 0x8778F742}}, {{0x400A0000, 0x96878D99, 0x9E682BB3}}},
    {0x15, {{0x3FFF0000, 0xE10C167D, 0xC8B6EAFF}}, {{0x3FFC0000, 0xFAF1F920, 0xE31C0761}}},
    {0x15, {{0x40630000, 0xA6433798, 0x7E834904}}, {{0x40030000, 0xF1BB906E, 0xED27C6F2}}},
    {0x15, {{0x40130000, 0xD329D65C, 0x0B35B1DE}}, {{0x40010000, 0xC79DC44E, 0x90777307}}},
    {0x15, {{0x5F3F0000, 0x81000000, 0x00000000}}, {{0x400A0000, 0x9683E4BD, 0xC82228C2}}},
    {0x15, {{0x3F9B0000, 0xB6104B84, 0xE4907D49}}, {{0xC0030000, 0xEF999268, 0xD80766C6}}},
    {0x15, {{0x3FFF0000, 0xDC000000, 0x00000000}}, {{0x3FFC0000, 0xF0DB99D8, 0x639C084A}}},
    {0x16, {{0x5F3F0000, 0x8CFFF054, 0x8EFBA442}}, {{0x400B0000, 0xFA011DCB, 0xD119F038}}},
    {0x16, {{0x017F0000, 0xFD42646F, 0x3E9B768F}}, {{0xC00C0000, 0xF9FC0FE6, 0xA6FE0F6D}}},
    {0x16, {{0x5F3F0000, 0xBF8E51AA, 0x11F2D44D}}, {{0x400B0000, 0xFA04A729, 0x62A04CD5}}},
    {0x16, {{0x3FFE0000, 0xBC9E28EA, 0xBEE80626}}, {{0xBFFD0000, 0xE1A08842, 0xBF461E7C}}},
    {0x16, {{0x3FFE0000, 0xC3FB9FBC, 0xD89C36B2}}, {{0xBFFD0000, 0xC5553E6C, 0x0F49F997}}},
    {0x16, {{0x40020000, 0xF9C9C679, 0xA661F62C}}, {{0x40000000, 0xFDBB5FDA, 0x42C50AE2}}},
    {0x16, {{0x017F0000, 0xFAA068F1, 0x13A5397F}}, {{0xC00C0000, 0xF9FC1F56, 0xB931C673}}},
    {0x16, {{0x40630000, 0xB2C32444, 0xA48C1D5C}}, {{0x40050000, 0xC8F6BB65, 0xAE60392F}}},
    {0x16, {{0x40630000, 0xBE000000, 0x00000000}}, {{0x40050000, 0xC923C41D, 0x42727C81}}},
    {0x19, {{0x40000000, 0xFB7FEC4B, 0x03312EAD}}, {{0x40030000, 0xCBA45587, 0x66D9F077}}},
    {0x19, {{0x40070000, 0x997A14E2, 0xAC084BA5}}, {{0x41B80000, 0xE53BA405, 0xE6865B9C}}},
    {0x19, {{0xC0000000, 0x843BAEE9, 0xB578909C}}, {{0x40010000, 0x8055F720, 0x76B93CC3}}},
    {0x19, {{0x3FFD0000, 0x9E563408, 0xC4653CDE}}, {{0x3FFF0000, 0x862B6F69, 0x4673B413}}},
    {0x19, {{0x3FFD0000, 0xF912EF4A, 0xEFAE5D4E}}, {{0x3FFF0000, 0x8F726FF9, 0x7AB99AA0}}},
    {0x19, {{0xBFFD0000, 0x81B1C025, 0xD1E4D0A3}}, {{0x3FFF0000, 0x8420EC18, 0xAFEF9B8C}}},
    {0x19, {{0x3FD70000, 0xF21201E4, 0xEAA3556C}}, {{0x3FFF0000, 0x80000000, 0x00000000}}},
    {0x19, {{0xBFFE0000, 0xBF5B411B, 0x24491DF6}}, {{0x3FFF0000, 0xA574944B, 0xD1FCEC78}}},
    {0x19, {{0xBFD70000, 0x82000000, 0x00000000}}, {{0x3FFF0000, 0x80000000, 0x00000000}}},
    {0x1C, {{0xBFE10000, 0xFF7595B5, 0x3B3BF4BF}}, {{0x3FFF0000, 0xC90FDAA6, 0x1F3F190A}}},
    {0x1C, {{0xBFE10000, 0xFD000000, 0x00000000}}, {{0x3FFF0000, 0xC90FDAA6, 0x1568C235}}},
    {0x1C, {{0xBFE10000, 0xEA8AD9CB, 0x24056360}}, {{0x3FFF0000, 0xC90FDAA5, 0xCB942961}}},
    {0x1C, {{0x3FF70000, 0xD4D1AC6B, 0xD7196189}}, {{0x3FFF0000, 0xC83B0893, 0xA78FF006}}},
    {0x1C, {{0x3FFD0000, 0xE5F456AA, 0xD6CFF718}}, {{0x3FFF0000, 0x8D70CF86, 0xF8235834}}},
    {0x1C, {{0xBFFC0000, 0xBD6A996D, 0xE6CD10F1}}, {{0x3FFF0000, 0xE0E049D9, 0x9E1C9179}}},
    {0x1C, {{0x3FF70000, 0xE3E19869, 0x64950DC2}}, {{0x3FFF0000, 0xC82BF891, 0x560E20BB}}},
    {0x1C, {{0x3FFC0000, 0xC6709312, 0xC172B298}}, {{0x3FFF0000, 0xB0195995, 0x76C71BD1}}},
    {0x1C, {{0x3FFD0000, 0xC9000000, 0x00000000}}, {{0x3FFF0000, 0x956C2899, 0xDA37D3DB}}},
    {0x1D, {{0xBFFE0000, 0x82CE786F, 0x6FAD7936}}, {{0x3FFE0000, 0xDF4D5934, 0x1EB74436}}},
    {0x1D, {{0xBFB90000, 0xF4C73F2B, 0xC8FF1C38}}, {{0x3FFF0000, 0x80000000, 0x00000000}}},
    {0x1D, {{0x40630000, 0xE6692158, 0xA1826327}}, {{0xBFFE0000, 0xF7F83BD1, 0xEC3E9F8A}}},
    {0x1D, {{0xC03E0000, 0xE9000000, 0x00000000}}, {{0x3FFD0000, 0xA80A8D42, 0x82E4299E}}},
    {0x1D, {{0xC0040000, 0xDE962A6D, 0xA4FD57C5}}, {{0x3FFE0000, 0x9EB9F843, 0xBEFECC36}}},
    {0x1D, {{0x40040000, 0xA0000000, 0x00000000}}, {{0xBFFE0000, 0xAABC73EB, 0x410C7548}}},
    {0x1D, {{0xC0630000, 0xCC3AC6FC, 0x48208231}}, {{0x3FFE0000, 0xA4E46D8C, 0x864D76F4}}},
    {0x1D, {{0xC03F0000, 0xC29A7079, 0xA71F11B2}}, {{0xBFFE0000, 0xF660D829, 0x961038F8}}},
    {0x1D, {{0xBFEB0000, 0x8EACA288, 0x7BB1D124}}, {{0x3FFE0000, 0xFFFFFFFF, 0xFF60F80F}}},
};

constexpr u32 kPc = 0x1000;

FpuRegister reg(u32 a, u32 b, u32 c) {
    return FpuRegister{{a, b, c}};
}

const FpuRegister kZeroReg = reg(0, 0, 0);
const FpuRegister kMinusZero = reg(0x80000000, 0, 0);
const FpuRegister kOne = reg(0x3FFF0000, 0x80000000, 0);
const FpuRegister kMinusOne = reg(0xBFFF0000, 0x80000000, 0);
const FpuRegister kTwo = reg(0x40000000, 0x80000000, 0);
const FpuRegister kInf = reg(0x7FFF0000, 0, 0);
const FpuRegister kMinusInf = reg(0xFFFF0000, 0, 0);
const FpuRegister kMadeNan = reg(0x7FFF0000, 0xFFFFFFFF, 0xFFFFFFFF);
const FpuRegister kHalfPi = reg(0x3FFF0000, 0xC90FDAA2, 0x2168C235);
const FpuRegister kMinusHalfPi = reg(0xBFFF0000, 0xC90FDAA2, 0x2168C235);
const FpuRegister kPi = reg(0x40000000, 0xC90FDAA2, 0x2168C235);

void check_register(const FpuRegister& got, const FpuRegister& want, u32 operation,
                    const FpuRegister& of) {
    ++check::checks_run;
    if (got.word[0] != want.word[0] || got.word[1] != want.word[1] ||
        got.word[2] != want.word[2]) {
        std::fprintf(stderr, "%02x of %08x %08x %08x: %08x %08x %08x, not %08x %08x %08x\n",
                     operation, of.word[0], of.word[1], of.word[2], got.word[0], got.word[1],
                     got.word[2], want.word[0], want.word[1], want.word[2]);
        std::abort();
    }
}

struct Done {
    FpuRegister result;
    u32 exceptions;
};

// FP1 = operation of FP0.
Done run(u32 operation, const FpuRegister& of, u32 fpcr = 0) {
    FpuState f{};
    start(f);
    f.fpcr = fpcr;
    f.r[0] = of;
    operate(f, 0x0080 | operation, nullptr, kPc);
    return Done{f.r[1], f.fpsr & 0xFF00};
}

u64 mantissa(const FpuRegister& r) {
    return static_cast<u64>(r.word[1]) << 32 | r.word[2];
}

void nearest_values() {
    for (const Value& v : kValues) {
        const Done d = run(v.operation, v.argument);
        check_register(d.result, v.result, v.operation, v.argument);
        // The other modes give the same number or one next to it, and between
        // them the two sides of the value.
        const FpuRegister down = run(v.operation, v.argument, 0x20).result;
        const FpuRegister up = run(v.operation, v.argument, 0x30).result;
        const FpuRegister cut = run(v.operation, v.argument, 0x10).result;
        const bool inexact = (d.exceptions & kInex2) != 0;
        const bool negative = (v.result.word[0] & 0x80000000) != 0;
        CHECK_EQ(mantissa(cut), mantissa(negative ? up : down));
        if ((d.exceptions & (kOvfl | kUnfl)) != 0) {
            continue;
        }
        const u64 low = mantissa(negative ? up : down);
        const u64 high = mantissa(negative ? down : up);
        CHECK(!inexact ? low == high : high == low + 1 || (low == ~u64{0} && high == u64{1} << 63));
        CHECK(mantissa(v.result) == low || mantissa(v.result) == high);
    }
}

void edges() {
    struct Edge {
        u32 operation;
        FpuRegister argument;
        FpuRegister result;
        u32 exceptions;
    };
    const Edge edges[] = {
        {0x02, kMinusZero, kMinusZero, 0},           {0x02, kMinusInf, kMinusInf, 0},
        {0x06, kMinusZero, kMinusZero, 0},           {0x06, kMinusOne, kMinusInf, kDz},
        {0x06, kMinusInf, kMadeNan, kOperr},         {0x06, kInf, kInf, 0},
        {0x08, kMinusInf, kMinusOne, 0},             {0x08, kMinusZero, kMinusZero, 0},
        {0x09, kInf, kOne, 0},                       {0x09, kMinusInf, kMinusOne, 0},
        {0x0A, kInf, kHalfPi, kInex2},               {0x0A, kMinusInf, kMinusHalfPi, kInex2},
        {0x0A, kMinusZero, kMinusZero, 0},           {0x0C, kOne, kHalfPi, kInex2},
        {0x0C, kTwo, kMadeNan, kOperr},              {0x0D, kOne, kInf, kDz},
        {0x0D, kMinusOne, kMinusInf, kDz},           {0x0D, kTwo, kMadeNan, kOperr},
        {0x0E, kMinusZero, kMinusZero, 0},           {0x0E, kInf, kMadeNan, kOperr},
        {0x0F, kMinusZero, kMinusZero, 0},           {0x0F, kInf, kMadeNan, kOperr},
        {0x10, kZeroReg, kOne, 0},                   {0x10, kMinusInf, kZeroReg, 0},
        {0x10, kInf, kInf, 0},                       {0x11, kOne, kTwo, 0},
        {0x11, kMinusZero, kOne, 0},                 {0x12, kZeroReg, kOne, 0},
        {0x12, kOne, reg(0x40020000, 0xA0000000, 0), 0},
        {0x14, kOne, kZeroReg, 0},                   {0x14, kZeroReg, kMinusInf, kDz},
        {0x14, kMinusZero, kMinusInf, kDz},          {0x14, kMinusOne, kMadeNan, kOperr},
        {0x14, kMinusInf, kMadeNan, kOperr},         {0x14, kInf, kInf, 0},
        {0x15, reg(0x40050000, 0xC8000000, 0), kTwo, 0},
        {0x15, kZeroReg, kMinusInf, kDz},            {0x16, kTwo, kOne, 0},
        {0x16, kMinusOne, kMadeNan, kOperr},         {0x19, kMinusZero, kOne, 0},
        {0x19, kMinusInf, kInf, 0},                  {0x1C, kOne, kZeroReg, 0},
        {0x1C, kZeroReg, kHalfPi, kInex2},           {0x1C, kMinusOne, kPi, kInex2},
        {0x1C, kTwo, kMadeNan, kOperr},              {0x1D, kMinusZero, kOne, 0},
        {0x1D, kInf, kMadeNan, kOperr},
    };
    for (const Edge& e : edges) {
        const Done d = run(e.operation, e.argument);
        check_register(d.result, e.result, e.operation, e.argument);
        CHECK_EQ(d.exceptions, e.exceptions);
    }
    // Far out of range.
    const FpuRegister far = reg(0x40200000, 0x80000000, 0);
    const FpuRegister minus_far = reg(0xC0200000, 0x80000000, 0);
    for (u32 operation : {0x10u, 0x11u, 0x12u}) {
        check_register(run(operation, far).result, kInf, operation, far);
        CHECK_EQ(run(operation, far).exceptions & kOvfl, kOvfl);
        check_register(run(operation, minus_far).result, kZeroReg, operation, minus_far);
        CHECK_EQ(run(operation, minus_far).exceptions, kUnfl | kInex2);
    }
}

void sine_with_cosine() {
    for (const Value& v : kValues) {
        if (v.operation != 0x0E && v.operation != 0x1D) {
            continue;
        }
        FpuState f{};
        start(f);
        f.r[0] = v.argument;
        operate(f, 0x0100 | 0x30 | 3, nullptr, kPc);  // FSINCOS FP0,FP3:FP2
        const bool sine = v.operation == 0x0E;
        check_register(f.r[sine ? 2 : 3], v.result, v.operation, v.argument);
        // To one register, which is the sine's then.
        f.r[0] = v.argument;
        operate(f, 0x0100 | 0x30 | 2, nullptr, kPc);
        check_register(f.r[2], run(0x0E, v.argument).result, 0x0E, v.argument);
    }
}

void constants() {
    const auto constant = [](u32 offset, u32 fpcr = 0) {
        FpuState f{};
        start(f);
        f.fpcr = fpcr;
        operate(f, 0x5C00 | offset, nullptr, kPc);
        return Done{f.r[0], f.fpsr & 0xFF00};
    };
    check_register(constant(0x00).result, kPi, 0, kPi);
    CHECK_EQ(constant(0x00).exceptions, kInex2);
    check_register(constant(0x00, 0x30).result, reg(0x40000000, 0xC90FDAA2, 0x2168C235), 0, kPi);
    check_register(constant(0x00, 0x20).result, reg(0x40000000, 0xC90FDAA2, 0x2168C234), 0, kPi);
    check_register(constant(0x00, 0x40).result, reg(0x40000000, 0xC90FDB00, 0), 0, kPi);
    check_register(constant(0x0C).result, reg(0x40000000, 0xADF85458, 0xA2BB4A9B), 0x0C, kOne);
    check_register(constant(0x30).result, reg(0x3FFE0000, 0xB17217F7, 0xD1CF79AC), 0x30, kOne);
    check_register(constant(0x0F).result, kZeroReg, 0x0F, kOne);
    check_register(constant(0x32).result, kOne, 0x32, kOne);
    CHECK_EQ(constant(0x32).exceptions, 0u);
    check_register(constant(0x33).result, reg(0x40020000, 0xA0000000, 0), 0x33, kOne);
    check_register(constant(0x36).result, reg(0x40190000, 0xBEBC2000, 0), 0x36, kOne);  // 10^8
    check_register(constant(0x10).result, kZeroReg, 0x10, kOne);
}

u64 next_random(u64& state) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

FpuRegister of_long_double(long double v) {
    u8 raw[16] = {};
    std::memcpy(raw, &v, 10);
    u64 bits = 0;
    u16 top = 0;
    std::memcpy(&bits, raw, 8);
    std::memcpy(&top, raw + 8, 2);
    return reg(static_cast<u32>(top) << 16, static_cast<u32>(bits >> 32),
               static_cast<u32>(bits));
}

// d.ddd...e+dddd as the C library writes and reads a number, which rounds to
// the nearest as the unit does.
void as_the_c_library_converts() {
    u64 state = 0x96;
    for (u32 i = 0; i < 4000; ++i) {
        // Any exponent up to that of 10^999.
        long double v = 0;
        const u64 bits = next_random(state) | u64{1} << 63;
        const u16 top = static_cast<u16>(16383 - 3300 + next_random(state) % 6600);
        std::memcpy(&v, &bits, 8);
        std::memcpy(reinterpret_cast<u8*>(&v) + 8, &top, 2);
        if (i % 3 == 0) {
            v = static_cast<long double>(next_random(state) % 100000) / 8;
        }
        const u32 digits = 1 + i % 17;
        char text[64];
        std::snprintf(text, sizeof text, "%.*Le", static_cast<int>(digits - 1), v);
        u32 longs[3] = {};
        u32 status = 0;
        to_decimal(from_register(of_long_double(v)), static_cast<i32>(digits), Rounding::Nearest,
                   longs, status);
        // The same from the longs.
        char ours[64];
        char* at = ours;
        *at++ = static_cast<char>('0' + (longs[0] & 15));
        if (digits > 1) {
            *at++ = '.';
        }
        for (u32 k = 1; k < 17; ++k) {
            const u32 d = longs[1 + (k - 1) / 8] >> (28 - 4 * ((k - 1) % 8)) & 15;
            if (k < digits) {
                *at++ = static_cast<char>('0' + d);
            } else {
                CHECK_EQ(d, 0u);
            }
        }
        const u32 e = (longs[0] >> 24 & 15) * 100 + (longs[0] >> 20 & 15) * 10 +
                      (longs[0] >> 16 & 15);
        std::snprintf(at, 16, "e%c%02u", (longs[0] & 0x40000000) != 0 ? '-' : '+', e);
        ++check::checks_run;
        if (std::strcmp(text, ours) != 0) {
            std::fprintf(stderr, "%s, not %s\n", ours, text);
            std::abort();
        }
        // And back.
        status = 0;
        const long double back = std::strtold(ours, nullptr);
        const FpuRegister want = of_long_double(back);
        check_register(to_register(from_decimal(longs, Rounding::Nearest, status)), want, 0, want);
    }
}

void k_factors() {
    // 12345.678765 with the k-factors of the manual.
    const FpuRegister n = of_long_double(12345.678765L);
    const struct {
        i32 k;
        u32 longs[3];
    } cases[] = {
        {-5, {0x00040001, 0x23456787, 0x70000000}}, {-3, {0x00040001, 0x23456790, 0x00000000}},
        {-1, {0x00040001, 0x23457000, 0x00000000}}, {0, {0x00040001, 0x23460000, 0x00000000}},
        {1, {0x00040001, 0x00000000, 0x00000000}},  {3, {0x00040001, 0x23000000, 0x00000000}},
        {5, {0x00040001, 0x23460000, 0x00000000}},
    };
    for (const auto& c : cases) {
        FpuState f{};
        start(f);
        f.r[4] = n;
        u32 longs[3] = {};
        store(f, 0x6000 | 3 << 10 | 4 << 7 | (static_cast<u32>(c.k) & 0x7F),
              static_cast<u32>(c.k), longs, kPc);
        CHECK_EQ(longs[0], c.longs[0]);
        CHECK_EQ(longs[1], c.longs[1]);
        CHECK_EQ(longs[2], c.longs[2]);
        CHECK_EQ(f.fpsr & 0xFF00, kInex2);
    }
    u32 longs[3] = {};
    u32 status = 0;
    to_decimal(from_register(n), 18, Rounding::Nearest, longs, status);
    CHECK_EQ(status, kOperr | kInex2);
    CHECK_EQ(longs[1], 0x23456787u);
    CHECK_EQ(longs[2], 0x65000000u);
}

void decimal_edges() {
    u32 longs[3] = {};
    u32 status = 0;
    to_decimal(infinity(true), 5, Rounding::Nearest, longs, status);
    CHECK_EQ(longs[0], 0xFFFF0000u);
    CHECK_EQ(longs[1] | longs[2], 0u);
    to_decimal(zero(true), 5, Rounding::Nearest, longs, status);
    CHECK_EQ(longs[0], 0x80000000u);
    CHECK_EQ(status, 0u);
    // 9.996 to three digits goes on to 1.00E+1.
    to_decimal(from_register(of_long_double(9.996L)), 3, Rounding::Nearest, longs, status);
    CHECK_EQ(longs[0], 0x00010001u);
    CHECK_EQ(longs[1], 0u);
    to_decimal(from_register(of_long_double(-9.996L)), 3, Rounding::Up, longs, status);
    CHECK_EQ(longs[0], 0x80000009u);
    CHECK_EQ(longs[1], 0x99000000u);
    // An exponent of four digits.
    status = 0;
    to_decimal(from_register(reg(0x7FFE0000, 0xFFFFFFFF, 0xFFFFFFFF)), 17, Rounding::Nearest,
               longs, status);
    CHECK_EQ(longs[0], 0x09324001u);
    CHECK_EQ(longs[1], 0x18973149u);
    CHECK_EQ(longs[2], 0x53572318u);
    CHECK_EQ(status, kOperr | kInex2);
    // The smallest number there is: 2^-16446.
    status = 0;
    to_decimal(from_register(reg(0, 0, 1)), 17, Rounding::Nearest, longs, status);
    CHECK_EQ(longs[0], 0x49514001u);
    CHECK_EQ(longs[1], 0x82259976u);

    status = 0;
    const u32 minus_zero[3] = {0x81230000, 0, 0};
    CHECK(from_decimal(minus_zero, Rounding::Nearest, status).kind == Kind::Zero);
    CHECK(from_decimal(minus_zero, Rounding::Nearest, status).negative);
    const u32 infinite[3] = {0x7FFF0000, 0, 0};
    CHECK(from_decimal(infinite, Rounding::Nearest, status).kind == Kind::Infinity);
    // 1.5 exactly, and 0.1, which is not.
    const u32 one_and_a_half[3] = {0x00000001, 0x50000000, 0};
    check_register(to_register(from_decimal(one_and_a_half, Rounding::Nearest, status)),
                   reg(0x3FFF0000, 0xC0000000, 0), 0, kOne);
    CHECK_EQ(status, 0u);
    const u32 tenth[3] = {0x40010001, 0, 0};
    check_register(to_register(from_decimal(tenth, Rounding::Nearest, status)),
                   reg(0x3FFB0000, 0xCCCCCCCC, 0xCCCCCCCD), 0, kOne);
    CHECK_EQ(status, kInex1);
    check_register(to_register(from_decimal(tenth, Rounding::Zero, status)),
                   reg(0x3FFB0000, 0xCCCCCCCC, 0xCCCCCCCC), 0, kOne);
    const u32 large[3] = {0x09990009, 0x99999999, 0x99999999};
    check_register(to_register(from_decimal(large, Rounding::Nearest, status)),
                   of_long_double(std::strtold("9.9999999999999999e999", nullptr)), 0, kOne);
}

}

int main() {
    nearest_values();
    edges();
    sine_with_cosine();
    constants();
    as_the_c_library_converts();
    k_factors();
    decimal_edges();
    return check::finish("test_m68k_fpu_functions");
}
