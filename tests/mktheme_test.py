#!/usr/bin/env python3
# The Hombre Operating System.
# Copyright © 2026 Adam Waldenberg and Adeptum AB.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
# Website: https://www.adeptum.se
# Contact: info@adeptum.se

# Tests of tools/mktheme.py: the shipped themes build, every check of the
# validation reports its message on a fixture, and a folder of extra themes
# adds themes without any other change.

import contextlib
import importlib.util
import io
import json
import shutil
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parent.parent
SPEC = importlib.util.spec_from_file_location("mktheme", ROOT / "tools" / "mktheme.py")
mktheme = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(mktheme)

SKINS = ROOT / "skins"
THEMES = ROOT / "themes"
DEFAULTS = THEMES / "defaults.json"
PENS = ROOT / "common" / "libs" / "chrome_palette.hpp"

HOMBRE = json.loads((THEMES / "hombre" / "theme.json").read_text(encoding="utf-8"))["colors"]


def png(width, height, pixels, colour_type=3, interlace=0, palette=29, transparency=None):
    # A PNG of palette indexes, as the pictures of the skins are.
    def chunk(kind, body):
        return (struct.pack(">I", len(body)) + kind + body +
                struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF))

    header = struct.pack(">IIBBBBB", width, height, 8, colour_type, 0, 0, interlace)
    raw = b"".join(b"\0" + bytes(pixels[y * width:(y + 1) * width]) for y in range(height))
    chunks = chunk(b"IHDR", header) + chunk(b"PLTE", bytes(range(palette * 3)))
    if transparency is not None:
        chunks += chunk(b"tRNS", bytes(transparency))
    return (mktheme.PNG_SIGNATURE + chunks + chunk(b"IDAT", zlib.compress(raw)) +
            chunk(b"IEND", b""))


def main_theme(**extra):
    manifest = {"name": "Main", "default": True, "skin": "hombre", "follow": "pens",
                "colors": dict(HOMBRE)}
    manifest.update(extra)
    return manifest


def other_theme(**extra):
    manifest = {"name": "Other", "skin": "hombre", "follow": "pens", "colors": dict(HOMBRE)}
    manifest.update(extra)
    return manifest


class Fixture:
    # A scratch folder with a theme root; themes are written as dictionaries.
    def __init__(self, test):
        self.directory = tempfile.TemporaryDirectory()
        test.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name)
        self.root = self.path / "themes"
        self.root.mkdir()
        self.skins = SKINS
        self.out = self.path / "out"

    def theme(self, name, manifest, root=None, files=None):
        folder = (root or self.root) / name
        folder.mkdir(parents=True, exist_ok=True)
        text = manifest if isinstance(manifest, str) else json.dumps(manifest)
        (folder / "theme.json").write_text(text, encoding="utf-8")
        for file_name, data in (files or {}).items():
            (folder / file_name).write_bytes(data)
        return folder

    def arguments(self, roots=None, check=False):
        arguments = ["--skins", str(self.skins), "--defaults", str(DEFAULTS),
                     "--pens", str(PENS)]
        for root in roots or [self.root]:
            arguments += ["--themes", str(root)]
        for name, option in (("chrome_themes.hpp", "--out"), ("theme_colours.hpp", "--colours"),
                             ("theme_list.hpp", "--list"), ("theme_names.hpp", "--names"),
                             ("toolbar_icons.hpp", "--toolbar")):
            arguments += [option, str(self.out / name)]
        if check:
            arguments.append("--check")
        return arguments

    def run(self, roots=None, check=False):
        errors = io.StringIO()
        with contextlib.redirect_stderr(errors):
            code = mktheme.main(self.arguments(roots, check))
        return code, errors.getvalue()

    def read(self, name):
        return (self.out / name).read_text(encoding="utf-8")


class MkthemeTest(unittest.TestCase):
    def fixture(self):
        return Fixture(self)

    def expect_error(self, fixture, text, roots=None):
        code, errors = fixture.run(roots)
        self.assertEqual(code, 1, errors)
        self.assertIn(text, errors)
        self.assertTrue(errors.startswith("mktheme: "), errors)
        self.assertEqual(errors.count("\n"), 1, errors)
        self.assertFalse((fixture.out / "theme_list.hpp").exists(), "wrote a header")
        return errors

    def expect_theme_error(self, manifest, text, other=None, files=None, name="other"):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        fixture.theme(name, manifest if other is None else other, files=files)
        return self.expect_error(fixture, text)

    # The shipped set.

    def test_shipped_set_builds(self):
        fixture = self.fixture()
        code, errors = fixture.run([THEMES])
        self.assertEqual((code, errors), (0, ""))
        themes = fixture.read("theme_list.hpp")
        self.assertIn("Hombre = 0,", themes)
        self.assertIn("Workbench31 = 1,", themes)
        self.assertIn("OS4 = 2,", themes)
        self.assertIn("Elementary = 3,", themes)
        self.assertIn("kThemeCount = 4;", themes)
        self.assertIn("kDefaultTheme = Theme::Hombre;", themes)
        self.assertIn("{Skin::Classic, Follow::Pens, 1},  // workbench31", themes)
        names = fixture.read("theme_names.hpp")
        self.assertIn('"Workbench 3.1",', names)
        self.assertIn('"theme=os4\\n",', names)
        colours = fixture.read("theme_colours.hpp")
        self.assertNotIn("namespace workbench31 {", colours)
        self.assertIn("0x445E88u, 0x9A9792u,", colours)
        self.assertIn("0x6B747Du, 0x8F8F8Fu,", colours)
        self.assertIn("constexpr u32 kDefaultPenRgb[12] = {", colours)
        self.assertIn("constexpr u32 kTableCount = 4;", colours)
        pictures = fixture.read("chrome_themes.hpp")
        self.assertIn("namespace hombre::chrome::skins {", pictures)
        self.assertIn("constexpr NineSlice face_normal{", pictures)
        self.assertIn("constexpr u32 kThemePictureCount = 4;", pictures)
        self.assertNotIn("namespace hombre::chrome::overrides::", pictures)
        toolbar = fixture.read("toolbar_icons.hpp")
        self.assertIn("{Skin::Classic, classic::kIcons},", toolbar)
        self.assertIn("{Skin::Elementary, elementary::kIcons},", toolbar)
        self.assertIn("{Skin::Hombre, hombre::kIcons},", toolbar)
        self.assertIn("{Skin::OS4, os4::kIcons},", toolbar)
        self.assertIn("kSetCount = 4;", toolbar)

    def test_headers_are_written_only_when_changed(self):
        fixture = self.fixture()
        self.assertEqual(fixture.run([THEMES])[0], 0)
        paths = sorted(fixture.out.iterdir())
        self.assertEqual(len(paths), 5)
        before = [path.stat().st_mtime_ns for path in paths]
        self.assertEqual(fixture.run([THEMES])[0], 0)
        self.assertEqual([path.stat().st_mtime_ns for path in paths], before)

    def test_check_writes_nothing(self):
        fixture = self.fixture()
        self.assertEqual(fixture.run([THEMES], check=True), (0, ""))
        self.assertFalse(fixture.out.exists())

    def test_check_reports_errors(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme(bogus=1))
        code, errors = fixture.run(check=True)
        self.assertEqual(code, 1)
        self.assertIn("unknown keys ['bogus']", errors)

    def test_default_theme_is_first_then_order_then_name(self):
        fixture = self.fixture()
        fixture.theme("zeta", other_theme(order=5))
        fixture.theme("alpha", other_theme(order=5))
        fixture.theme("late", other_theme(order=900))
        fixture.theme("main", main_theme(order=9000))
        self.assertEqual(fixture.run()[0], 0)
        themes = fixture.read("theme_list.hpp")
        positions = [themes.index(f"{name} = {index},") for index, name in
                     enumerate(["Main", "Alpha", "Zeta", "Late"])]
        self.assertEqual(positions, sorted(positions))
        self.assertIn("kDefaultTheme = Theme::Main;", themes)

    # Names and identity.

    def test_folder_name(self):
        self.expect_theme_error(None, "theme folder name", other=other_theme(), name="Bad-Name")

    def test_duplicate_folder_across_roots(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        second = fixture.path / "more"
        fixture.theme("main", main_theme(), root=second)
        errors = self.expect_error(fixture, "duplicate theme main", [fixture.root, second])
        self.assertIn(str(second / "main"), errors)

    def test_json_error_has_line_and_column(self):
        self.expect_theme_error(None, "line 1 column", other='{"name": }')

    def test_duplicate_key(self):
        self.expect_theme_error(None, "duplicate key 'name'", other='{"name": "A", "name": "B"}')

    def test_not_an_object(self):
        self.expect_theme_error(None, "needs an object", other="[1]")

    def test_unknown_keys(self):
        self.expect_theme_error(other_theme(look="x"), "unknown keys ['look']")

    def test_unknown_key_in_element(self):
        self.expect_theme_error(
            other_theme(elements={"size_gadget": {"image": "a.png", "extra": 1}}),
            "size_gadget has unknown keys ['extra']")

    def test_name_required(self):
        manifest = other_theme()
        del manifest["name"]
        self.expect_theme_error(manifest, "name needs a string of 1 to 16")

    def test_name_too_long(self):
        self.expect_theme_error(other_theme(name="x" * 17), "name needs a string of 1 to 16")

    def test_name_characters(self):
        self.expect_theme_error(other_theme(name="Tab\there"), "not printable ASCII or Latin-1")
        self.expect_theme_error(other_theme(name="Wide €"), "not printable ASCII or Latin-1")

    def test_latin1_name_is_escaped(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme(name='A"\\é'))
        self.assertEqual(fixture.run()[0], 0)
        self.assertIn('"A\\"\\\\\\351"', fixture.read("theme_names.hpp"))

    def test_prefs_rules(self):
        self.expect_theme_error(other_theme(prefs="Has Space"), "prefs 'Has Space'")
        self.expect_theme_error(other_theme(prefs="x" * 25), "prefs")
        self.expect_theme_error(other_theme(prefs="main"), "prefs name 'main' is used by theme main")

    def test_alias_rules(self):
        self.expect_theme_error(other_theme(aliases=["Bad Name"]), "alias 'Bad Name'")
        self.expect_theme_error(other_theme(aliases=["main"]), "prefs name 'main'")
        self.expect_theme_error(other_theme(aliases=["same", "same"]), "prefs name 'same'")
        self.expect_theme_error(other_theme(aliases="same"), "aliases needs a list")

    def test_aliases_are_listed(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme(aliases=["first", "primary"]))
        self.assertEqual(fixture.run()[0], 0)
        names = fixture.read("theme_names.hpp")
        self.assertIn('{"primary", 0},', names)
        self.assertIn("{nullptr, 0},", names)

    def test_enum_rules(self):
        self.expect_theme_error(other_theme(enum="1x"), "enum needs a C++ name")
        self.expect_theme_error(other_theme(enum="Main"), "enum Main is used by theme main")

    def test_enum_names_differing_only_by_case_clash(self):
        errors = self.expect_theme_error(other_theme(enum="MAIN"), "enum MAIN is used by theme main")
        self.assertIn("as Main", errors)
        self.assertIn("only by case", errors)
        self.expect_theme_error(other_theme(enum="main"), "enum main is used by theme main")

    def test_keywords_are_not_names(self):
        for keyword in ("new", "class", "default", "auto", "union", "static", "namespace",
                        "and", "nullptr"):
            self.expect_theme_error(other_theme(), f"theme folder name {keyword!r} is a C++ keyword",
                                    name=keyword)
            self.expect_theme_error(other_theme(enum=keyword), f"enum {keyword!r} is a C++ keyword")

    def test_generated_names_are_not_theme_folders(self):
        for name in ("skins", "u8", "u16", "u32"):
            self.expect_theme_error(other_theme(), f"theme folder name {name!r} is a name the "
                                    "generated headers use", name=name)

    def test_skin_names_are_checked(self):
        for name, text in (("new", "is a C++ keyword"), ("skins", "is a name the generated"),
                           ("theme", "is a name the generated")):
            fixture = self.fixture()
            fixture.theme("main", main_theme())
            skins = fixture.path / "skins"
            shutil.copytree(SKINS, skins)
            shutil.copytree(skins / "classic", skins / name)
            fixture.skins = skins
            self.expect_error(fixture, f"skin folder name {name!r} {text}")
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        skins = fixture.path / "skins"
        shutil.copytree(SKINS, skins)
        fixture.skins = skins
        manifest = skins / "classic" / "skin.json"
        manifest.write_text('{"enum": "new", "follow": ["pens"], "monitor": [],'
                            ' "elements": {}}', encoding="utf-8")
        self.expect_error(fixture, "enum 'new' is a C++ keyword")
        manifest.write_text('{"enum": "hombre", "follow": ["pens"], "monitor": [],'
                            ' "elements": {}}', encoding="utf-8")
        self.expect_error(fixture, "enum Hombre is used by skin classic too, as hombre")

    def test_element_names_are_checked(self):
        data = png(7, 7, [1] * 49)
        for name, text in (("new", "is a C++ keyword"), ("skins", "is a name the generated"),
                           ("NineSlice", "is a name the generated"), ("u8", "is a name the gen")):
            fixture = self.fixture()
            fixture.theme("main", main_theme())
            skins = fixture.path / "skins"
            shutil.copytree(SKINS, skins)
            fixture.skins = skins
            manifest = skins / "classic" / "skin.json"
            manifest.write_text(json.dumps({
                "enum": "Classic", "follow": ["pens"], "monitor": [],
                "elements": {name: {"image": "x.png", "slice": [0, 0, 0, 0], "min": [1, 1]}}}),
                encoding="utf-8")
            (skins / "classic" / "x.png").write_bytes(data)
            self.expect_error(fixture, f"element {name!r} {text}")

    def test_element_cannot_take_the_name_of_an_array(self):
        data = png(7, 7, [1] * 49)
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        skins = fixture.path / "skins"
        shutil.copytree(SKINS, skins)
        fixture.skins = skins
        manifest = skins / "classic" / "skin.json"
        element = {"image": "x.png", "slice": [0, 0, 0, 0], "min": [1, 1]}
        manifest.write_text(json.dumps({
            "enum": "Classic", "follow": ["pens"], "monitor": [],
            "elements": {"dot": element, "kDotPixels": element}}), encoding="utf-8")
        (skins / "classic" / "x.png").write_bytes(data)
        self.expect_error(fixture, "element kDotPixels has the name of the array of dot")

    def test_enum_defaults_to_the_folder_name(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        fixture.theme("night_owl", other_theme())
        self.assertEqual(fixture.run()[0], 0)
        self.assertIn("Night_owl = 1,", fixture.read("theme_list.hpp"))

    def test_order_range(self):
        self.expect_theme_error(other_theme(order=10000), "order needs an integer from 0 to 9999")
        self.expect_theme_error(other_theme(order=-1), "order needs an integer")
        self.expect_theme_error(other_theme(order="1"), "order needs an integer")

    def test_exactly_one_default(self):
        fixture = self.fixture()
        fixture.theme("one", other_theme())
        fixture.theme("two", other_theme())
        self.expect_error(fixture, "exactly one theme needs default true, found 0")
        fixture = self.fixture()
        fixture.theme("one", main_theme())
        fixture.theme("two", main_theme())
        self.expect_error(fixture, "found 2")

    def test_default_is_boolean(self):
        self.expect_theme_error(other_theme(default=1), "default needs true or false")

    def test_theme_count_limit(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        for index in range(200):
            fixture.theme(f"t{index:03}", other_theme(prefs=f"p{index}", enum=f"E{index}"))
        self.expect_error(fixture, "201 themes, at most 200")

    # Skin, base and follow.

    def test_skin_must_exist(self):
        self.expect_theme_error(other_theme(skin="nothing"), "skin 'nothing' is not one of")

    def test_skin_or_base_needed(self):
        manifest = other_theme()
        del manifest["skin"]
        self.expect_theme_error(manifest, "needs a skin or a base")

    def test_follow_must_suit_the_skin(self):
        self.expect_theme_error(other_theme(skin="os4", follow="pens"),
                                "follow 'pens' is not one of ['shift', 'fixed'] of skin os4")

    def test_an_empty_follow_is_not_the_default(self):
        self.expect_theme_error(other_theme(follow=""),
                                "follow '' is not one of ['pens', 'shift', 'fixed']")

    def test_follow_defaults_to_the_skins_first(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        manifest = self.os4_theme(name="Two")
        del manifest["follow"]
        fixture.theme("two", manifest)
        self.assertEqual(fixture.run()[0], 0, fixture.run()[1])
        self.assertIn("{Skin::OS4, Follow::Shift, 1},  // two", fixture.read("theme_list.hpp"))

    def test_base_must_exist(self):
        self.expect_theme_error(other_theme(base="ghost"), "base 'ghost' is not a theme")

    def test_base_cycle(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        fixture.theme("a", other_theme(base="b"))
        fixture.theme("b", other_theme(base="a", prefs="bee", enum="B"))
        self.expect_error(fixture, "base cycle")

    def test_base_gives_skin_colours_and_monitor(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        fixture.theme("child", {"name": "Child", "base": "main", "colors": {"kCloseFill": "#010203"}})
        self.assertEqual(fixture.run()[0], 0, fixture.run()[1])
        self.assertIn("{Skin::Hombre, Follow::Pens, 0},  // child", fixture.read("theme_list.hpp"))
        colours = fixture.read("theme_colours.hpp")
        table = colours[colours.index("{  // child"):]
        self.assertIn("0x010203u", table.split("}")[0])
        self.assertIn("0x6D9BE0u", table.split("}")[0])

    # Colours.

    def test_unknown_pen(self):
        manifest = other_theme()
        manifest["colors"]["kNoSuchPen"] = "#000000"
        self.expect_theme_error(manifest, "colors: unknown colour kNoSuchPen")

    def test_bad_colour_value(self):
        manifest = other_theme()
        manifest["colors"]["kCloseFill"] = "red"
        self.expect_theme_error(manifest, "colors.kCloseFill needs #rrggbb")
        manifest["colors"]["kCloseFill"] = "#12345"
        self.expect_theme_error(manifest, "colors.kCloseFill needs #rrggbb")

    def test_missing_colours(self):
        manifest = other_theme()
        del manifest["colors"]["kTrack"]
        self.expect_theme_error(manifest, "colors lacks ['kTrack']")

    def test_screen_colours_have_no_effect_with_pens(self):
        manifest = other_theme()
        manifest["colors"]["kScreenBar0"] = "#000000"
        self.expect_theme_error(manifest, "colors.kScreenBar0 has no effect with follow pens")

    def test_shift_needs_all_32(self):
        self.expect_theme_error(other_theme(follow="shift"), "colors lacks ['kScreenBar0'")

    def test_inherited_screen_colours_are_dropped_with_pens(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        fixture.theme("full", {"name": "Full", "base": "main", "follow": "shift",
                               "colors": {n: "#112233" for n in mktheme.Pens(PENS).screen}})
        fixture.theme("lean", {"name": "Lean", "base": "full", "follow": "pens"})
        self.assertEqual(fixture.run()[0], 0, fixture.run()[1])

    # Monitor colours.

    def os4_theme(self, **extra):
        manifest = {"name": "Four", "skin": "os4", "follow": "shift",
                    "colors": {n: "#101010" for n in mktheme.Pens(PENS).order},
                    "monitor": {"backdrop": "#102030", "shadow": "#405060"}}
        manifest.update(extra)
        return manifest

    def test_monitor_keys_follow_the_skin(self):
        self.expect_theme_error(self.os4_theme(monitor={"backdrop": "#102030", "warning": "#000000"}),
                                "monitor.warning is not a monitor colour of skin os4")

    def test_monitor_colours_needed(self):
        self.expect_theme_error(self.os4_theme(monitor={"backdrop": "#102030"}),
                                "monitor lacks ['shadow']")

    def test_monitor_colour_value(self):
        self.expect_theme_error(self.os4_theme(monitor={"backdrop": "x", "shadow": "#405060"}),
                                "monitor.backdrop needs #rrggbb")

    def test_monitor_is_an_object(self):
        self.expect_theme_error(self.os4_theme(monitor=[]), "monitor needs an object")

    def test_a_skin_without_monitor_colours_takes_none(self):
        self.expect_theme_error(other_theme(monitor={"backdrop": "#000000"}),
                                "monitor.backdrop is not a monitor colour of skin hombre")

    # Pictures.

    def override(self, **entry):
        element = {"image": "mine.png"}
        element.update(entry)
        return other_theme(elements={"size_gadget": element})

    def test_override_must_name_a_skin_element(self):
        self.expect_theme_error(
            other_theme(elements={"nothing": {"image": "mine.png"}}),
            "element nothing is not one of skin hombre")

    def test_override_needs_an_image(self):
        self.expect_theme_error(other_theme(elements={"size_gadget": {}}),
                                "size_gadget needs a plain .png image name")
        self.expect_theme_error(other_theme(elements={"size_gadget": {"image": "../x.png"}}),
                                "size_gadget needs a plain .png image name")

    def test_override_picture_must_exist(self):
        self.expect_theme_error(self.override(), "mine.png: ")

    def test_override_picture_must_be_a_png(self):
        self.expect_theme_error(self.override(), "mine.png: not a PNG",
                                files={"mine.png": b"hello"})

    def test_override_picture_must_be_indexed(self):
        data = png(7, 7, [1] * 49, colour_type=2)
        self.expect_theme_error(self.override(), "mine.png: needs colour type 3, bit depth 8",
                                files={"mine.png": data})

    def test_override_picture_must_not_be_interlaced(self):
        data = png(7, 7, [1] * 49, interlace=1)
        self.expect_theme_error(self.override(), "not interlaced", files={"mine.png": data})

    def test_override_picture_must_have_the_skins_size(self):
        data = png(8, 7, [1] * 56)
        self.expect_theme_error(self.override(), "size_gadget is 8x7, skin hombre has 7x7",
                                files={"mine.png": data})

    def test_override_picture_roles_are_limited(self):
        data = png(7, 7, [29] * 49, palette=40)
        self.expect_theme_error(self.override(), "uses palette index 29, above 28",
                                files={"mine.png": data})

    def test_a_strip_takes_chrome_pens_only(self):
        reference = mktheme.read_png(SKINS / "hombre" / "bar_active.png")
        width, height = len(reference[0]), len(reference)
        count = mktheme.Pens(PENS).count

        def bar(value):
            return {"mine.png": png(width, height, [value] * (width * height))}

        manifest = other_theme(elements={"bar_active": {"image": "mine.png"}})
        for value in (0, count + 1, count + 4):
            self.expect_theme_error(
                manifest, f"mine.png: bar_active uses palette index {value}, outside 1 to "
                f"{count}", files=bar(value))
        # The first and the last chrome pen are fine, and so is a picture
        # that is no strip: it may leave pixels alone and name caller pens.
        for value in (1, count):
            fixture = self.fixture()
            fixture.theme("main", main_theme())
            fixture.theme("other", manifest, files=bar(value))
            self.assertEqual(fixture.run(), (0, ""))
        for value in (0, count + 1, count + 4):
            fixture = self.fixture()
            fixture.theme("main", main_theme())
            fixture.theme("other", self.override(), files={"mine.png": png(7, 7, [value] * 49)})
            self.assertEqual(fixture.run(), (0, ""))

    def test_a_theme_cannot_make_a_picture_a_strip(self):
        self.expect_theme_error(self.override(strip=True), "size_gadget has unknown keys ['strip']",
                                files={"mine.png": png(7, 7, [1] * 49)})

    def test_a_skin_gives_strip_as_a_boolean(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        skins = fixture.path / "skins"
        shutil.copytree(SKINS, skins)
        fixture.skins = skins
        manifest = skins / "elementary" / "skin.json"
        text = manifest.read_text(encoding="utf-8")
        self.assertIn('"strip": true', text)
        manifest.write_text(text.replace('"strip": true', '"strip": "yes"', 1), encoding="utf-8")
        self.expect_error(fixture, "bar_active needs a strip of true or false")

    def test_override_slice_and_min_are_checked(self):
        data = png(7, 7, [1] * 49)
        self.expect_theme_error(self.override(slice=[1, 2]), "needs a slice of four",
                                files={"mine.png": data})
        self.expect_theme_error(self.override(slice=[4, 0, 3, 0]), "slice leaves no middle",
                                files={"mine.png": data})
        self.expect_theme_error(self.override(min=[0, 1]), "needs a min of two sizes",
                                files={"mine.png": data})

    def test_override_small_must_resolve(self):
        data = png(7, 7, [1] * 49)
        self.expect_theme_error(self.override(small="nothing"),
                                "names missing small element nothing", files={"mine.png": data})
        self.expect_theme_error(self.override(small="outline:kNoSuchPen"),
                                "outlines unknown pen kNoSuchPen", files={"mine.png": data})
        self.expect_theme_error(self.override(small="outline:kScreenBar0"),
                                "not a chrome pen", files={"mine.png": data})
        self.expect_theme_error(self.override(small="size_gadget"), "form a cycle",
                                files={"mine.png": data})

    def test_classic_has_no_pictures(self):
        data = png(7, 7, [1] * 49)
        self.expect_theme_error(
            {"name": "Old", "skin": "classic", "base": "main", "follow": "pens",
             "monitor": {"warning": "#9A3330"},
             "elements": {"size_gadget": {"image": "mine.png"}}},
            "element size_gadget is not one of skin classic", files={"mine.png": data})

    # Skin and defaults files.

    def test_skin_files_are_checked(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        skins = fixture.path / "skins"
        shutil.copytree(SKINS, skins)
        fixture.skins = skins
        self.assertEqual(fixture.run()[0], 0)
        for header in fixture.out.iterdir():
            header.unlink()
        manifest = skins / "classic" / "skin.json"
        manifest.write_text('{"enum": "Classic", "follow": ["sideways"], "monitor": [],'
                            ' "elements": {}}', encoding="utf-8")
        self.expect_error(fixture, "follow needs a list of")
        manifest.write_text('{"enum": "Classic", "follow": ["pens"], "monitor": ["glow"],'
                            ' "elements": {}}', encoding="utf-8")
        self.expect_error(fixture, "monitor needs a list of")
        manifest.write_text('{"enum": "Classic", "follow": ["pens"], "monitor": [],'
                            ' "elements": {}, "extra": 1}', encoding="utf-8")
        self.expect_error(fixture, "unknown keys ['extra']")
        manifest.unlink()
        self.expect_error(fixture, "no skin.json")

    def test_skin_picture_missing(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        skins = fixture.path / "skins"
        shutil.copytree(SKINS, skins)
        fixture.skins = skins
        (skins / "hombre" / "size_gadget.png").unlink()
        self.expect_error(fixture, "size_gadget.png: ")

    # Toolbar icons.

    def toolbar_skins(self, fixture):
        skins = fixture.path / "skins"
        shutil.copytree(SKINS, skins, ignore=shutil.ignore_patterns("toolbar"))
        fixture.skins = skins
        return skins

    @staticmethod
    def icon_png(width=16):
        # Two palette entries: index 0 clear, index 1 opaque.
        return png(width, 16, [0, 1] + [1] * (width * 16 - 2), palette=2,
                   transparency=[0])

    def put_toolbar(self, skins):
        folder = skins / "classic" / "toolbar"
        folder.mkdir(parents=True)
        for name in mktheme.TOOLBAR_ICONS:
            (folder / f"{name}.png").write_bytes(self.icon_png())
        return folder

    def test_toolbar_icons_are_built(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        self.put_toolbar(self.toolbar_skins(fixture))
        self.assertEqual(fixture.run(), (0, ""))
        header = fixture.read("toolbar_icons.hpp")
        self.assertIn("namespace hombre::chrome::toolbar_icons {", header)
        self.assertIn("namespace classic {", header)
        self.assertIn("0x00000102u, 0xFF030405u,", header)
        self.assertIn("{Skin::Classic, classic::kIcons},", header)
        self.assertIn("kSetCount = 1;", header)

    def test_skins_without_toolbar_icons(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        self.toolbar_skins(fixture)
        self.assertEqual(fixture.run(), (0, ""))
        header = fixture.read("toolbar_icons.hpp")
        self.assertIn("kSetCount = 0;", header)
        self.assertIn("{Skin::Classic, nullptr},", header)

    def test_toolbar_needs_every_icon(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        folder = self.put_toolbar(self.toolbar_skins(fixture))
        (folder / "delete.png").unlink()
        self.expect_error(fixture, "needs exactly the icons")

    def test_toolbar_takes_no_other_file(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        folder = self.put_toolbar(self.toolbar_skins(fixture))
        (folder / "sheet.png").write_bytes(self.icon_png())
        self.expect_error(fixture, "needs exactly the icons")

    def test_toolbar_icons_are_16_by_16(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        folder = self.put_toolbar(self.toolbar_skins(fixture))
        (folder / "parent.png").write_bytes(self.icon_png(15))
        self.expect_error(fixture, "needs 16x16 pixels")

    def test_defaults_are_checked(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        for text, expected in (
                ('{"drawinfo": {}, "menu": {}, "extra": 1}', "unknown keys ['extra']"),
                ('{"menu": {}}', "needs a drawinfo object"),
                ('{"drawinfo": {"DetailPen": "#000000"}, "menu": {}}', "drawinfo lacks"),
                ('{"drawinfo": {"Nope": "#000000"}, "menu": {}}', "unknown colour Nope")):
            defaults = fixture.path / "defaults.json"
            defaults.write_text(text, encoding="utf-8")
            arguments = fixture.arguments()
            arguments[arguments.index("--defaults") + 1] = str(defaults)
            errors = io.StringIO()
            with contextlib.redirect_stderr(errors):
                code = mktheme.main(arguments)
            self.assertEqual(code, 1)
            self.assertIn(expected, errors.getvalue())

    # Warnings.

    def test_fixed_with_unreadable_titles_warns(self):
        fixture = self.fixture()
        fixture.theme("main", main_theme())
        colours = {n: "#808080" for n in mktheme.Pens(PENS).order}
        fixture.theme("grey", {"name": "Grey", "skin": "os4", "follow": "fixed", "colors": colours,
                               "monitor": {"backdrop": "#102030", "shadow": "#405060"}})
        code, errors = fixture.run()
        self.assertEqual(code, 0)
        self.assertIn("warning: kTitleActive is close to its bar", errors)
        self.assertIn("warning: kTitleInactive is close to its bar", errors)

    # Extra theme folders.

    def test_extra_theme_folder_adds_a_theme(self):
        fixture = self.fixture()
        extra = fixture.path / "extra"
        reference = mktheme.read_png(SKINS / "elementary" / "bar_active.png")
        width, height = len(reference[0]), len(reference)
        pixels = [index % 9 + 1 for index in range(width * height)]
        fixture.theme("midnight", {
            "name": "Midnight", "base": "elementary", "aliases": ["midnite"], "order": 50,
            "colors": {"kActiveBar0": "#050505"},
            "elements": {"bar_active": {"image": "bar.png"}},
        }, root=extra, files={"bar.png": png(width, height, pixels)})
        code, errors = fixture.run([THEMES, extra])
        self.assertEqual((code, errors), (0, ""))
        themes = fixture.read("theme_list.hpp")
        self.assertIn("Midnight = 4,", themes)
        self.assertIn("kThemeCount = 5;", themes)
        self.assertIn("{Skin::Elementary, Follow::Shift, 4},  // midnight", themes)
        self.assertIn('{"midnite", 4},', fixture.read("theme_names.hpp"))
        pictures = fixture.read("chrome_themes.hpp")
        self.assertIn("namespace hombre::chrome::overrides::midnight {", pictures)
        for y in range(height):
            row = ", ".join(str(v) for v in pixels[y * width:(y + 1) * width])
            self.assertIn("    " + row + ",\n", pictures[pictures.index("overrides::midnight {"):])
        self.assertIn("constexpr u32 kThemePictureCount = 5;", pictures)
        self.assertIn("overrides::midnight::bar_active,", pictures)
        self.assertIn("skins::elementary::bar_inactive,", pictures)
        colours = fixture.read("theme_colours.hpp")
        self.assertIn("constexpr u32 kTableCount = 5;", colours)
        self.assertIn("    {  // midnight\n", colours)
        self.assertIn("        0x050505u, 0xECECECu,", colours)
        # The shipped part of the headers is the same with and without it.
        shipped = self.fixture()
        self.assertEqual(shipped.run([THEMES])[0], 0)
        shipped_colours = shipped.read("theme_colours.hpp")
        self.assertIn("    {  // elementary\n", shipped_colours)
        marker = "constexpr u32 kTableCount"
        self.assertEqual(colours[:colours.index(marker)],
                         shipped_colours[:shipped_colours.index(marker)])

    def bar_picture(self, skin, value):
        reference = mktheme.read_png(SKINS / skin / "bar_active.png")
        width, height = len(reference[0]), len(reference)
        return png(width, height, [value] * (width * height))

    def test_picture_sets_are_numbered_by_what_a_theme_draws(self):
        fixture = self.fixture()
        extra = fixture.path / "extra"
        picture = {"bar.png": self.bar_picture("elementary", 5)}
        override = {"bar_active": {"image": "bar.png"}}
        fixture.theme("night", {"name": "Night", "base": "elementary", "order": 10,
                                "elements": override}, root=extra, files=picture)
        # The same picture again, from another file, and the skin's own.
        fixture.theme("twin", {"name": "Twin", "base": "elementary", "order": 20,
                               "elements": override}, root=extra, files=picture)
        fixture.theme("plain", {"name": "Plain", "base": "elementary", "order": 30},
                      root=extra)
        # Another picture, and an inherited one.
        fixture.theme("other", {"name": "Other", "base": "elementary", "order": 40,
                                "elements": override}, root=extra,
                      files={"bar.png": self.bar_picture("elementary", 6)})
        fixture.theme("child", {"name": "Child", "base": "night", "order": 50},
                      root=extra)
        self.assertEqual(fixture.run([THEMES, extra]), (0, ""))
        themes = fixture.read("theme_list.hpp")
        numbers = {}
        for line in themes.splitlines():
            if line.startswith("    {Skin::"):
                numbers[line.split("// ")[1]] = int(line.split(", ")[2].split("}")[0])
        self.assertEqual(numbers["hombre"], 0)
        self.assertEqual(numbers["plain"], numbers["elementary"])
        self.assertEqual(numbers["twin"], numbers["night"])
        self.assertEqual(numbers["child"], numbers["night"])
        self.assertNotEqual(numbers["night"], numbers["elementary"])
        self.assertNotEqual(numbers["other"], numbers["night"])
        self.assertNotEqual(numbers["other"], numbers["elementary"])
        self.assertLessEqual(max(numbers.values()), 5)
        pictures = fixture.read("chrome_themes.hpp")
        # One array for each picture: the three skins', night's and other's.
        self.assertEqual(pictures.count("inline constexpr u8 kBarActivePixels[]"), 5)
        self.assertNotIn("overrides::twin", pictures.replace("// twin", ""))
        self.assertNotIn("overrides::child", pictures)
        self.assertNotIn("namespace hombre::chrome::overrides::plain", pictures)
        self.assertIn("overrides::night::bar_active,", self.picture_block(pictures, "child"))

    def test_an_inherited_override_keeps_the_pixels_of_its_base(self):
        fixture = self.fixture()
        extra = fixture.path / "extra"
        reference = mktheme.read_png(SKINS / "os4" / "bar_active_short.png")
        width, height = len(reference[0]), len(reference)
        fixture.theme("first", {
            "name": "First", "base": "os4",
            "elements": {"depth_normal": {"image": "depth.png"}},
        }, root=extra, files={"depth.png": png(7, 7, [3] * 49)})
        fixture.theme("second", {
            "name": "Second", "base": "first",
            "elements": {"bar_active_short": {"image": "short.png"}},
        }, root=extra, files={"short.png": png(width, height, [4] * (width * height))})
        self.assertEqual(fixture.run([THEMES, extra]), (0, ""))
        pictures = fixture.read("chrome_themes.hpp")
        second = pictures[pictures.index("overrides::second {"):]
        second = second[:second.index("}  // namespace")]
        self.assertNotIn("kDepthNormalPixels", second)
        self.assertNotIn("depth_normal", second)
        self.assertIn("kBarActiveShortPixels", second)
        block = self.picture_block(pictures, "second")
        self.assertIn("overrides::first::depth_normal,", block)
        self.assertIn("overrides::second::bar_active_short,", block)
        themes = fixture.read("theme_list.hpp")
        self.assertIn("// first\n", themes)
        self.assertNotEqual(self.set_of(themes, "first"), self.set_of(themes, "second"))
        self.assertNotEqual(self.set_of(themes, "first"), self.set_of(themes, "os4"))

    def picture_block(self, pictures, name):
        start = pictures.index(f"    {{  // {name}\n")
        return pictures[start:pictures.index("\n    },", start)]

    def set_of(self, themes, name):
        for line in themes.splitlines():
            if line.endswith("// " + name):
                return int(line.split(", ")[2].split("}")[0])
        self.fail(name)

    def test_tables_are_inline(self):
        fixture = self.fixture()
        self.assertEqual(fixture.run([THEMES]), (0, ""))
        for name in ("chrome_themes.hpp", "theme_colours.hpp", "theme_list.hpp"):
            for line in fixture.read(name).splitlines():
                self.assertFalse(line.startswith("constexpr") and "[" in line.split("=")[0]
                                 or line.startswith("constexpr NineSlice"), line)
        self.assertIn("inline constexpr u32 kTable[][32] = {", fixture.read("theme_colours.hpp"))
        self.assertIn("inline constexpr Monitor kMonitor[] = {",
                      fixture.read("theme_colours.hpp"))
        self.assertIn("inline constexpr ThemeInfo kThemeInfo[kThemeCount] = {",
                      fixture.read("theme_list.hpp"))
        self.assertIn("inline constexpr ThemePictures kThemePictures[] = {",
                      fixture.read("chrome_themes.hpp"))

    def test_override_of_a_small_element_reaches_its_users(self):
        fixture = self.fixture()
        extra = fixture.path / "extra"
        reference = mktheme.read_png(SKINS / "os4" / "bar_active_short.png")
        width, height = len(reference[0]), len(reference)
        fixture.theme("tall", {
            "name": "Tall", "base": "os4",
            "elements": {"bar_active_short": {"image": "short.png"}},
        }, root=extra, files={"short.png": png(width, height, [3] * (width * height))})
        self.assertEqual(fixture.run([THEMES, extra]), (0, ""))
        pictures = fixture.read("chrome_themes.hpp")
        self.assertIn("overrides::tall::bar_active,", pictures)
        self.assertIn("overrides::tall::bar_active_short,", pictures)
        tail = pictures[pictures.index("overrides::tall {"):]
        self.assertIn("&bar_active_short, 0};", tail)
        self.assertIn("skins::os4::kBarActivePixels", tail)
        self.assertIn("skins::os4::face_normal,", pictures)


if __name__ == "__main__":
    unittest.main()
