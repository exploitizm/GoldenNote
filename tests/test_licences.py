# GoldenNote - The check that keeps the licence list true, on copies with something left out.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import licences  # noqa: E402  (tools is no package)

OWN = ("eboot.bin", "self-updater.elf", "sce_module/libc.prx", "sce_sys/param.json",
       "assets/audio/sfx/glass/index.txt", "assets/phone/index.html")


class LicenceTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name) / "repository"
        for name in ("LICENSE", licences.NOTICES):
            self.copy(name)
        for name in ("licences", "third_party", "src/third_party", "assets"):
            shutil.copytree(ROOT / name, self.root / name)
        self.manifest = licences.load()
        for part in self.manifest["components"]:
            for name in part.get("pins", {}):
                self.copy(name)

    def copy(self, name):
        (self.root / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / name, self.root / name)

    def save(self):
        (self.root / licences.MANIFEST).write_text(json.dumps(self.manifest), encoding="utf-8")
        licences.write(self.root)

    def part(self, name):
        return next(part for part in self.manifest["components"] if part["id"] == name)

    def package(self):
        """A PS5 package and the linker's map that belongs to it, made from the list."""
        app, lines = self.root / "app", ["             VMA              LMA     Size Align Out     In      Symbol"]
        shutil.copytree(self.root / "assets", app / "assets")
        for name in OWN:
            (app / name).parent.mkdir(parents=True, exist_ok=True)
            (app / name).write_text("x")
        inputs = ["/w/build/obj/app_crt.o", "/w/build/obj/src/main.cpp.o"]
        for part in licences.in_package(self.manifest, "ps5"):
            inputs += [f"/deps/{name}(member.c.o)" for name in part.get("archives", [])]
            inputs += [pattern.replace("*/", "/w/", 1).replace("*", "x.o").replace(".o.o", ".o")
                       for pattern in part.get("objects", [])]
        for name in inputs:
            lines.append(f"         1119a60          1119a60       2c    16         {name}:(.text)")
            lines.append("         1119a60          1119a60       2c     1                 symbol")
        lines.append("               0                0       13     1         <internal>:(.comment)")
        (self.root / "app.map").write_text("\n".join(lines) + "\n")
        licences.stage("ps5", app, self.root)
        return app

    def built(self, app):
        return licences.built(app, [self.root / "app.map"], self.root)

    def test_the_repository_agrees(self):
        self.assertEqual(licences.check(), [])

    def test_a_complete_package_passes(self):
        self.assertEqual(self.built(self.package()), [])

    def test_a_linked_library_without_an_entry(self):
        app = self.package()
        self.manifest["components"].remove(self.part("x264"))
        self.save()
        errors = self.built(app)
        self.assertEqual(len([error for error in errors if "libx264.a" in error]), 1, errors)

    def test_a_member_that_must_not_be_linked(self):
        app = self.package()
        map_file = self.root / "app.map"
        map_file.write_text(map_file.read_text()
                            + "         1119a60          1119a60       2c    16         "
                              "/deps/libm.a(e_fmod.S.o):(.text)\n")
        errors = self.built(app)
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("the linker took e_fmod.S.o from /deps/libm.a: refused, BSD-4-Clause", errors[0])

    def test_vendored_code_without_an_entry(self):
        app = self.package()
        self.part("yyjson")["objects"] = []
        self.save()
        self.assertIn("src/third_party/yyjson", " ".join(self.built(app)))
        (self.root / "third_party/new").mkdir()
        self.assertIn("third_party/new has no entry", " ".join(licences.check(self.root)))

    def test_an_entry_for_a_library_that_is_gone(self):
        self.part("zstd")["archives"].append("libold.a")
        self.save()
        app = self.package()
        map_file = self.root / "app.map"
        map_file.write_text("".join(line for line in map_file.read_text().splitlines(True)
                                    if "libold" not in line))
        self.assertEqual(self.built(app), ["Zstandard: libold.a is no longer linked"])

    def test_fonts_and_sounds(self):
        for name in ("assets/fonts/new.huifont", "assets/audio/sfx/glass/new.ogg"):
            (self.root / name).write_text("x")
            self.assertEqual(licences.check(self.root),
                             [f"{name} has no entry in {licences.MANIFEST}"])
            app = self.package()
            self.assertEqual(self.built(app), [f"{name} has no entry in {licences.MANIFEST}"])
            shutil.rmtree(app)
            (self.root / name).unlink()
        for path in (self.root / "assets/fonts").glob("noto-sans-*.huifont"):
            path.unlink()
        self.assertEqual(licences.check(self.root),
                         ["Noto Sans: nothing matches assets/fonts/noto-sans-*.huifont any more"])

    def test_texts(self):
        app = self.package()
        (app / "licences/curl.txt").unlink()
        (app / "LICENSE").write_text("something else")
        (app / "licences/extra.txt").write_text("x")
        self.assertEqual(self.built(app), [
            "not in the package: licences/curl.txt", "differs from the repository's: LICENSE",
            f"licences/extra.txt has no entry in {licences.MANIFEST}"])
        (self.root / "licences/curl.txt").rename(self.root / "licences/old.txt")
        self.assertEqual(licences.check(self.root), ["licence text missing: licences/curl.txt",
                                                     "licences/old.txt belongs to no component"])

    def test_another_version_is_noticed(self):
        path = self.root / "tools/setup-dav1d.sh"
        path.write_text(path.read_text().replace("fa635e2b", "00000000"))
        self.assertIn("setup-dav1d.sh fetches another version", " ".join(licences.check(self.root)))

    def test_hand_edited_notices(self):
        path = self.root / licences.NOTICES
        path.write_text(path.read_text().replace("### dav1d", "### dav2d"))
        self.assertIn("out of date", " ".join(licences.check(self.root)))

    def test_the_windows_package_gets_its_own_texts(self):
        folder = self.root / "windows"
        shutil.copytree(self.root / "assets", folder / "assets")
        names = licences.stage("windows", folder, self.root)
        self.assertIn("licences/yyjson.txt", names)
        self.assertNotIn("licences/x264.txt", names)
        self.assertTrue(all((folder / name).is_file() for name in names))


if __name__ == "__main__":
    unittest.main()
