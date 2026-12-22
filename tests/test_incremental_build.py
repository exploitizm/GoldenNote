# ps5-native-app-boilerplate - Incremental compiler dependency regression.
# Copyright (C) 2026 BlackBearReloaded
# SPDX-License-Identifier: GPL-3.0-or-later

import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]


class IncrementalBuildTests(unittest.TestCase):
    def test_headers_flags_and_unchanged_build(self):
        compiler = shutil.which("clang++-18") or shutil.which("clang++")
        if not compiler or not shutil.which("ninja"):
            self.skipTest("Clang and Ninja are required")
        with tempfile.TemporaryDirectory(prefix="ninja test ") as directory:
            work = Path(directory)
            header = work / "value.hpp"
            header.write_text("#define VALUE 1\n", encoding="utf-8")
            (work / "main.cpp").write_text(
                '#include "value.hpp"\nint value() { return VALUE + EXTRA; }\n',
                encoding="utf-8",
            )
            script = r'''
set -euo pipefail
source "$1/tools/ninja-build.sh"
cd "$2"
ninja_begin "$2/build.ninja"
ninja_inputs=("$2/main.cpp" "$3")
ninja_edge CXX "$2/main.o" "$3" -DEXTRA="$4" -MD -MF "$2/main.o.d" -c "$2/main.cpp" -o "$2/main.o"
ninja_run
'''

            def build(extra="0"):
                result = subprocess.run(
                    ["bash", "-c", script, "test", str(ROOT), directory, compiler, extra],
                    env={**os.environ, "USE_CCACHE": "0", "BUILD_JOBS": "2"},
                    capture_output=True, text=True,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                return result.stdout

            self.assertIn("CXX main.o", build())
            first = (work / "main.o").read_bytes()
            self.assertIn("no work to do", build())
            header.write_text("#define VALUE 2\n", encoding="utf-8")
            self.assertIn("CXX main.o", build())
            self.assertNotEqual(first, (work / "main.o").read_bytes())
            self.assertIn("CXX main.o", build("3"))
            self.assertIn("no work to do", build("3"))


# Everything a set-up script may look for; nothing here reaches the network. wget and curl
# hand out $ARCHIVE, slowly, and write down that they were called.
FAKE_TOOLS = {
    "clang": 'echo "$RESOURCES"',
    "clang-18": 'echo "$RESOURCES"',
    "llvm-ar-18": "exit 1",
    "llvm-ranlib-18": "exit 1",
    "meson": "exit 1",
    "download": '''
        echo "$0 $*" >> "$DOWNLOADS"
        while [ $# -gt 0 ]; do
            case $1 in -O|-o) output=$2; shift ;; esac
            shift
        done
        head -c 20 "$ARCHIVE" > "$output"
        sleep 0.4
        cp "$ARCHIVE" "$output"''',
    # ninja -C build-ps5 install: what tools/setup-dav1d.sh runs.
    "ninja": '''
        prefix=$(cat "$2/prefix")
        mkdir -p "$prefix/include/dav1d" "$prefix/lib"
        echo h > "$prefix/include/dav1d/dav1d.h"
        sleep 0.2
        echo a > "$prefix/lib/libdav1d.a"''',
}


class SharedDependencyTests(unittest.TestCase):
    """Worktrees that share one .deps through symlinks (tools/*.sh)."""

    def setUp(self):
        if not shutil.which("flock"):
            self.skipTest("flock is required")
        directory = tempfile.TemporaryDirectory(prefix="shared-deps-")
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name).resolve()
        self.deps = self.work / "main/.deps"
        self.trees = [self.work / "main", self.work / "one", self.work / "two"]
        for tree in self.trees:
            (tree / "tools").mkdir(parents=True)
            for script in ("prepare-opengl", "fetch-opengl-sdk", "setup-native-dependencies",
                           "setup-pacbrew-dependencies", "setup-dav1d",
                           "setup-test-dependencies"):
                shutil.copy2(ROOT / f"tools/{script}.sh", tree / "tools")
            if tree / ".deps" != self.deps:
                (tree / ".deps").symlink_to(self.deps)
        self.downloads = self.work / "downloads.txt"
        self.archive = self.work / "archive"
        binaries = self.work / "bin"
        binaries.mkdir()
        tools = dict(FAKE_TOOLS)
        tools["wget"] = tools["curl"] = tools.pop("download")
        for name, text in tools.items():
            (binaries / name).write_text(f"#!/bin/sh\n{text}\n", encoding="utf-8")
            (binaries / name).chmod(0o755)
        self.environment = {
            **os.environ, "PATH": f"{binaries}{os.pathsep}{os.environ['PATH']}",
            "RESOURCES": str(self.work / "clang"), "DOWNLOADS": str(self.downloads),
            "ARCHIVE": str(self.archive),
        }
        for name in ("PS5_OPENGL_PREFIX", "PS5_CLANG"):
            self.environment.pop(name, None)
        self.put(self.work / "clang/lib/linux/libclang_rt.builtins-x86_64.a")

    @staticmethod
    def put(path, text="x", mode=0o644):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        path.chmod(mode)

    def add_zlib(self):
        root = self.deps / "native/zlib/root"
        self.put(root / "usr/include/zlib.h")
        self.put(root / "usr/lib/libz.a")
        self.put(root / ".source-version", "1.3.2\n")

    def add_sdk(self, folder):
        self.put(folder / "bin/prospero-lld", "#!/bin/sh\n", 0o755)
        self.put(folder / "bin/prospero-meson",
                 '#!/bin/sh\nmkdir "$2"\nprintf %s "${4#--prefix=}" > "$2/prefix"\n', 0o755)
        (folder / "target/include").mkdir(parents=True)
        for name in ("libunwind.a", "libc++abi.a", "libc++.a"):
            self.put(folder / "target/lib" / name)

    def add_opengl(self, folder):
        for name in ("include/EGL/egl.h", "include/GL/glcorearb.h", "lib/libPS5OpenGL.a",
                     "lib/libSceAgc.so", "lib/libSceAgcDriver.so"):
            self.put(folder / name)
        self.put(folder / "include/ps5_opengl_display.h",
                 "".join(f"#define PS5_OPENGL_NATIVE_{name} 1\n"
                         for name in ("WIDTH", "HEIGHT", "FPS")))
        digest = hashlib.sha256(b"x").hexdigest()
        self.put(folder / "manifest.sha256", f"{digest}  lib/libPS5OpenGL.a\n")
        self.pin("fetch-opengl-sdk", "manifest_sha256",
                 hashlib.sha256((folder / "manifest.sha256").read_bytes()).hexdigest())

    def pin(self, script, variable, value):
        """Makes the scripts expect this test's files in place of the real downloads."""
        for tree in self.trees:
            path = tree / "tools" / f"{script}.sh"
            text, count = re.subn(rf"(?m)^{variable}=.*$", f"{variable}={value}",
                                  path.read_text(encoding="utf-8"))
            self.assertEqual(count, 1, (script, variable))
            path.write_text(text, encoding="utf-8")

    def start(self, tree, script, *arguments, **values):
        process = subprocess.Popen(
            ["bash", str(tree / "tools" / f"{script}.sh"), *arguments],
            env={**self.environment, **values}, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        self.addCleanup(self.stop, process)
        return process

    @staticmethod
    def stop(process):
        # Only a failed test leaves one running.
        if process.poll() is None:
            process.kill()
        process.stdout.close()
        process.stderr.close()
        process.wait()

    def finish(self, process):
        output, errors = process.communicate(timeout=60)
        self.assertEqual(process.returncode, 0, output + errors)
        return output

    def prepare(self, tree, **values):
        self.finish(self.start(tree, "prepare-opengl", **values))

    def add_everything_for_opengl(self):
        self.add_zlib()
        self.add_sdk(self.deps / "native/ps5-payload-sdk")
        self.opengl = self.deps / "ps5-opengl"
        self.sdk = self.opengl / "ps5-opengl-sdk-1.0.0/sdk"
        self.add_opengl(self.sdk)
        self.link = self.opengl / "current"
        self.group = self.opengl / "libps5opengl-group.a"

    def check_opengl(self, tree):
        """The link and the group file work, as seen from this worktree."""
        shared = tree / ".deps/ps5-opengl"
        self.assertTrue((shared / "current/include/EGL/egl.h").is_file())
        text = (shared / "libps5opengl-group.a").read_text(encoding="utf-8")
        self.assertTrue(text.endswith(")\n"), text)
        paths = re.findall(r'"([^"]+)"', text)
        self.assertEqual(len(paths), 7, text)
        for path in paths:
            self.assertTrue(Path(path).exists(), path)
        return text, paths

    def check_final(self):
        for tree in self.trees:
            if tree.exists():
                _, paths = self.check_opengl(tree)
                self.assertFalse([p for p in paths if "/one/" in p or "/two/" in p])
        self.assertEqual(os.readlink(self.link), "ps5-opengl-sdk-1.0.0/sdk")
        self.assertEqual([p for p in self.opengl.iterdir() if p.name.startswith(".prepare")], [])

    def stamps(self):
        return [(os.lstat(path).st_ino, os.lstat(path).st_mtime_ns)
                for path in (self.link, self.group, self.opengl)]

    def break_opengl(self, round_number):
        """Leaves what older scripts, or an interrupted one, may have left."""
        for path in (self.link, self.group):
            if path.is_symlink() or path.exists():
                path.unlink()
        if round_number % 3 == 1:
            self.link.symlink_to(self.work / "removed/.deps/ps5-opengl/sdk")
            self.group.write_text("/* half", encoding="utf-8")
        elif round_number % 3 == 2:
            self.link.symlink_to(self.trees[1] / ".deps/ps5-opengl/ps5-opengl-sdk-1.0.0/sdk")

    def test_each_worktree_in_turn_prepares_the_same_opengl_sdk(self):
        self.add_everything_for_opengl()
        self.prepare(self.trees[1])
        self.check_final()
        before = self.stamps()
        for tree in self.trees + self.trees:
            self.prepare(tree)
            self.check_final()
            self.assertEqual(self.stamps(), before, "an unneeded write means a new link step")
        for round_number in range(3):
            self.break_opengl(round_number)
            self.prepare(self.trees[round_number])
            self.check_final()
        shutil.rmtree(self.trees[1])
        self.check_final()
        self.prepare(self.trees[2])
        self.check_final()
        self.assertFalse(self.downloads.exists())

    def test_worktrees_prepare_the_opengl_sdk_at_the_same_time(self):
        self.add_everything_for_opengl()
        for round_number in range(24):
            self.break_opengl(round_number)
            for process in [self.start(tree, "prepare-opengl") for tree in self.trees]:
                self.finish(process)
            self.check_final()

    def test_a_running_build_never_sees_a_broken_link_or_group(self):
        self.add_everything_for_opengl()
        self.prepare(self.trees[0])
        # The files as a worktree with the older script wrote them: valid, but not the same.
        old_link = str(self.trees[1] / ".deps/ps5-opengl/ps5-opengl-sdk-1.0.0/sdk")
        old_group = self.group.read_text(encoding="utf-8").replace(
            str(self.deps), str(self.trees[1] / ".deps"))
        for _ in range(8):
            spare = self.work / "spare"
            spare.symlink_to(old_link)
            spare.rename(self.link)
            spare.write_text(old_group, encoding="utf-8")
            spare.rename(self.group)
            processes = [self.start(tree, "prepare-opengl") for tree in self.trees[1:]]
            while any(process.poll() is None for process in processes):
                self.check_opengl(self.trees[2])
            for process in processes:
                self.finish(process)
            self.check_final()

    def test_a_clone_with_its_own_deps_and_an_sdk_elsewhere(self):
        self.add_everything_for_opengl()
        elsewhere = self.work / "elsewhere sdk"
        self.add_opengl(elsewhere)
        self.prepare(self.trees[0], PS5_OPENGL_PREFIX=str(elsewhere))
        self.assertEqual(os.readlink(self.link), str(elsewhere))
        self.check_opengl(self.trees[0])
        self.prepare(self.trees[0])
        self.check_final()
        # Through a worktree's path the SDK still lies inside the shared folder.
        inside = self.trees[2] / ".deps/ps5-opengl/ps5-opengl-sdk-1.0.0/sdk"
        self.prepare(self.trees[1], PS5_OPENGL_PREFIX=str(inside))
        self.check_final()

    def set_up_at_once(self, script, *arguments):
        """Runs a first-time set-up in every worktree at once, then once more."""
        processes = [self.start(tree, script, *arguments) for tree in self.trees * 2]
        for process in processes:
            self.finish(process)
        self.finish(self.start(self.trees[1], script, *arguments))
        calls = self.downloads.read_text(encoding="utf-8").splitlines()
        self.assertEqual(len(calls), 1, calls)

    def pack(self, source, name):
        with tarfile.open(self.archive, "w:gz") as archive:
            archive.add(source, name)
        return hashlib.sha256(self.archive.read_bytes()).hexdigest()

    def test_first_set_up_of_the_opengl_sdk(self):
        release = self.work / "release"
        self.add_opengl(release / "sdk")
        self.put(release / "LICENSE")
        self.put(release / "LICENSES/x")
        self.put(release / "THIRD_PARTY_NOTICES.md")
        self.pin("fetch-opengl-sdk", "archive_sha256",
                 self.pack(release, "ps5-opengl-sdk-1.0.0"))
        self.set_up_at_once("fetch-opengl-sdk")

    def test_first_set_up_of_the_payload_sdk(self):
        self.add_zlib()
        self.add_sdk(self.work / "zip/ps5-payload-sdk")
        with zipfile.ZipFile(self.archive, "w") as archive:
            for path in sorted((self.work / "zip").rglob("*")):
                archive.write(path, path.relative_to(self.work / "zip"))
        self.pin("setup-native-dependencies", "sdk_hash",
                 hashlib.sha256(self.archive.read_bytes()).hexdigest())
        self.set_up_at_once("setup-native-dependencies")

    def test_first_set_up_of_dav1d(self):
        self.add_sdk(self.deps / "native/ps5-payload-sdk")
        self.put(self.work / "source/meson.build")
        self.pin("setup-dav1d", "hash", self.pack(self.work / "source", "dav1d-1.5.1"))
        self.set_up_at_once("setup-dav1d")
        self.assertEqual((self.deps / "dav1d-src/build-ps5/prefix").read_text(encoding="utf-8"),
                         str(self.deps / "dav1d"))

    def test_first_set_up_of_googletest(self):
        for name in ("include/gtest/gtest.h", "src/gtest-all.cc", "src/gtest_main.cc"):
            self.put(self.work / "source/googletest" / name)
        self.pin("setup-test-dependencies", "hash",
                 self.pack(self.work / "source", "googletest-1.17.0"))
        self.set_up_at_once("setup-test-dependencies")

    def test_first_set_up_of_pacbrew(self):
        if not shutil.which("pkg-config"):
            self.skipTest("pkg-config is required")
        for name in ("include/x.h", "lib/pkgconfig/x.pc"):
            self.put(self.work / "source" / name)
        self.pin("setup-pacbrew-dependencies", "hash", self.pack(
            self.work / "source", "opt/ps5-payload-sdk/target/user/homebrew"))
        self.set_up_at_once("setup-pacbrew-dependencies", "--all")
