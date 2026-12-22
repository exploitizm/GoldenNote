# GoldenNote - Deployment against a fake FTP server on this machine.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The server answers like the console's ftpsrv: MLSD follows links (so a link to a folder
# is listed as a folder), DELE is remove() and RMD is rmdir(), each error being the text
# of errno. It only ever listens on 127.0.0.1.

import os
from pathlib import Path
import shutil
import socketserver
import subprocess
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[1]
TITLE = "PPSA12345"
HOME = f"/data/homebrew/{TITLE}"
BUILD = {
    "eboot.bin": "new eboot",
    "sce_sys/param.json": "new param",
    "sce_sys/icon0.png": "icon",
    "assets/audio/index.txt": "a.wav",
    "LICENSE": "licence",
    "THIRD_PARTY_NOTICES.md": "notices",
    "licences/curl.txt": "curl",
}


class FtpHandler(socketserver.StreamRequestHandler):
    def reply(self, text):
        self.wfile.write(text.encode() + b"\r\n")

    def local(self, path):
        """The same path below the fake console's root, with links left as they are."""
        absolute = path if path.startswith("/") else f"{self.cwd}/{path}"
        return os.fsencode(self.server.root) + os.fsencode(os.path.normpath("/" + absolute))

    def transfer(self):
        self.reply("150 Opening data transfer")
        return self.passive.accept()[0]

    def handle(self):
        self.server.connections += 1
        self.cwd = "/"
        self.passive = None
        self.reply("220 Service is ready")
        while line := self.rfile.readline():
            command, _, argument = line.decode().rstrip("\r\n").partition(" ")
            self.server.commands.append((command, argument))
            try:
                getattr(self, f"do_{command}")(argument)
            except OSError as error:
                self.reply(f"550 {os.strerror(error.errno)}")
            if command == "QUIT":
                break

    def finish(self):
        if self.passive:
            self.passive.close()
        super().finish()

    def do_USER(self, _):
        self.reply("230 User logged in")

    def do_QUIT(self, _):
        self.reply("221 Goodbye")

    def do_TYPE(self, _):
        self.reply("200 OK")

    def do_PWD(self, _):
        self.reply(f'257 "{self.cwd}"')

    def do_CWD(self, argument):
        os.stat(self.local(argument))
        if not os.path.isdir(self.local(argument)):
            return self.reply("550 No such directory")
        self.cwd = argument
        self.reply("250 OK")

    def do_PASV(self, _):
        if self.passive:
            self.passive.close()
        self.passive = socketserver.socket.create_server(("127.0.0.1", 0))
        port = self.passive.getsockname()[1]
        self.reply(f"227 Entering Passive Mode (127,0,0,1,{port >> 8},{port & 255}).")

    def do_MLSD(self, _):
        folder = self.local(self.cwd)
        lines = []
        for name in [b".", b"..", *os.listdir(folder)]:
            path = os.path.join(folder, name)
            if name in self.server.hidden or not os.path.exists(path):
                continue
            kind = b"dir" if os.path.isdir(path) else b"file"
            if self.server.reports_links and os.path.islink(path):
                kind = b"OS.unix=slink:/somewhere"
            lines.append(b"type=" + kind + b";size=1;modify=20261212000000; " + name + b"\r\n")
        with self.transfer() as data:
            data.sendall(b"".join(lines))
        self.reply("226 Transfer complete")

    def do_STOR(self, argument):
        with open(self.local(argument), "wb") as output, self.transfer() as data:
            while block := data.recv(65536):
                output.write(block)
        self.reply("226 Transfer complete")

    def do_MKD(self, argument):
        os.mkdir(self.local(argument))
        self.reply("226 Directory created")

    def do_DELE(self, argument):
        path = self.local(argument)
        if os.path.isdir(path) and not os.path.islink(path):
            os.rmdir(path)
        else:
            os.unlink(path)
        self.reply("226 File deleted")

    def do_RMD(self, argument):
        if self.server.rmd_reply:
            return self.reply(self.server.rmd_reply)
        os.rmdir(self.local(argument))
        self.reply("226 Directory deleted")

    def do_RNFR(self, argument):
        self.source = self.local(argument)
        os.stat(self.source)
        self.reply("350 Ready for RNTO")

    def do_RNTO(self, argument):
        os.rename(self.source, self.local(argument))
        self.reply("226 File renamed")


class FtpServer(socketserver.ThreadingTCPServer):
    daemon_threads = True

    def __init__(self, root):
        super().__init__(("127.0.0.1", 0), FtpHandler)
        self.root = str(root)
        self.connections = 0
        self.commands = []
        self.hidden = set()
        self.reports_links = False
        self.rmd_reply = None


class DeployTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="deploy test ")
        self.addCleanup(directory.cleanup)
        sandbox = Path(directory.name)
        self.project = sandbox / "project"
        (self.project / "tools").mkdir(parents=True)
        (self.project / "sce_sys").mkdir()
        shutil.copy2(ROOT / "tools/deploy.sh", self.project / "tools/deploy.sh")
        (self.project / "sce_sys/param.json").write_text(f'{{"titleId":"{TITLE}"}}\n')
        self.write(self.project / "dist" / TITLE, BUILD)
        # The build itself isn't under test.
        self.bin = sandbox / "bin"
        self.bin.mkdir()
        (self.bin / "make").write_text("#!/bin/sh\nexit 0\n")
        (self.bin / "make").chmod(0o755)

        self.console = sandbox / "console"
        (self.console / "data/homebrew").mkdir(parents=True)
        self.title = self.console / HOME[1:]
        self.server = FtpServer(self.console)
        self.addCleanup(self.server.server_close)
        thread = threading.Thread(target=self.server.serve_forever, args=(0.02,))
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(self.server.shutdown)

    @staticmethod
    def write(folder, files):
        for name, text in files.items():
            (folder / name).parent.mkdir(parents=True, exist_ok=True)
            (folder / name).write_text(text)

    def deploy(self, expected=0, **values):
        environment = {
            **os.environ, "PS5_HOST": "127.0.0.1", "FTP_PORT": str(self.server.server_address[1]),
            "PS5_FTP_USER": "anonymous", "PS5_FTP_PASSWORD": "x", "DEPLOY_DRY_RUN": "0",
            "DEPLOY_PRUNE": "0", "PATH": f"{self.bin}{os.pathsep}{os.environ['PATH']}", **values,
        }
        environment.pop("DEPLOY_FORMAT", None)
        result = subprocess.run(
            ["bash", str(self.project / "tools/deploy.sh")], env=environment,
            capture_output=True, text=True, timeout=60,
        )
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        return result

    def tree(self, folder=None):
        folder = folder or self.title
        return {
            path.relative_to(folder).as_posix()
            for path in folder.rglob("*") if path.is_symlink() or not path.is_dir()
        }

    def deleted(self):
        """Every DELE of the stale check: those after the last upload."""
        last = max(i for i, (name, _) in enumerate(self.server.commands) if name == "RNTO")
        return [argument for name, argument in self.server.commands[last:] if name == "DELE"]

    def test_first_deploy_creates_the_folder_and_nothing_is_stale(self):
        result = self.deploy()
        self.assertEqual(self.tree(), set(BUILD))
        self.assertEqual((self.title / "eboot.bin").read_text(), "new eboot")
        self.assertIn("Nothing left over from earlier builds", result.stdout)
        self.assertEqual(self.deleted(), [])
        # Again over the same build, now also with pruning on.
        self.assertIn("Nothing left over", self.deploy(DEPLOY_PRUNE="1").stdout)
        self.assertEqual(self.tree(), set(BUILD))
        self.assertEqual(self.deleted(), [])

    def test_stale_files_are_listed_and_kept_then_pruned(self):
        stale = {
            "sce_sys/snd0.at9": "old music",
            "assets/old/deep/file.txt": "x",
            ".eboot.bin.upload": "half",              # an interrupted deploy's, of a file
            "assets/audio/.gone.wav.upload": "half",  # in the build and of one that isn't
            "name with  spaces é.txt": "x",
            " leading;type=dir; x": "x",
            "-rf * $(id) 'q' \"d\" \\b": "x",
            "\x1b[31mred": "x",
        }
        self.write(self.title, {"eboot.bin": "old", **stale})
        (self.title / "assets/empty").mkdir()
        others = {"PPSA99999/eboot.bin": "o", "PPSA99999/snd0.at9": "o", f"{TITLE}x/a": "o",
                  f"{TITLE}.ffpkg": "o", "loose.txt": "o"}
        self.write(self.console / "data/homebrew", others)
        everything = self.tree(self.console)

        result = self.deploy()
        kept = set(stale) - {".eboot.bin.upload"}     # the upload itself replaces that one
        self.assertEqual(self.tree(), set(BUILD) | kept)
        self.assertIn(f"{len(kept)} file(s) on the console are not part", result.stdout)
        self.assertIn(f"\n  {HOME}/sce_sys/snd0.at9\n", result.stdout)
        self.assertIn(f"\n  {HOME}/assets/audio/.gone.wav.upload\n", result.stdout)
        self.assertIn("DEPLOY_PRUNE=1", result.stdout)
        self.assertNotIn("\x1b", result.stdout)
        self.assertNotIn("PPSA99999", result.stdout)
        self.assertEqual(self.deleted(), [])

        result = self.deploy(DEPLOY_PRUNE="1")
        self.assertEqual(self.tree(), set(BUILD))
        self.assertEqual(set(self.deleted()), {f"{HOME}/{name}" for name in kept})
        self.assertIn(f"Removed: {HOME}/sce_sys/snd0.at9\n", result.stdout)
        self.assertTrue((self.title / "assets/empty").is_dir())
        self.assertEqual(
            self.tree(self.console),
            everything - {f"{HOME[1:]}/{name}" for name in stale}
            | {f"{HOME[1:]}/{name}" for name in BUILD},
        )

    def test_names_that_undeploy_refuses_stop_the_pruning(self):
        for name in (b"two\nlines", b"two\r\nlines", b"a\r\ntype=file;size=1; eboot2",
                     b"return\rname", b"not-utf8-\xff"):
            with self.subTest(name=name):
                shutil.rmtree(self.title, ignore_errors=True)
                self.write(self.title, {"old.txt": "x"})
                odd = os.path.join(os.fsencode(self.title), name)
                try:
                    Path(os.fsdecode(odd)).write_text("x")
                except OSError:
                    continue
                if name.startswith(b"a\r\n"):
                    # Looks like two proper lines, so it can't be told apart; only names
                    # that don't exist come out of it, and removing those does nothing.
                    self.deploy(DEPLOY_PRUNE="1")
                    self.assertTrue(os.path.exists(odd))
                    continue
                result = self.deploy()
                self.assertIn("unsafe FTP entry name", result.stderr)
                result = self.deploy(expected=1, DEPLOY_PRUNE="1")
                self.assertIn("the new build itself is in place", result.stderr)
                self.assertTrue(os.path.exists(odd))
                self.assertTrue((self.title / "old.txt").exists())
                self.assertEqual(self.deleted(), [])

    def test_links_are_never_followed(self):
        for reports_links in (False, True):
            with self.subTest(reports_links=reports_links):
                self.server.reports_links = reports_links
                shutil.rmtree(self.console)
                self.write(self.console / "data", {"songs/mine.txt": "x", "other.txt": "x"})
                self.write(self.title, {"old.txt": "x", "olddir/x.txt": "x"})
                (self.title / "songs").symlink_to(self.console / "data/songs")
                (self.title / "same").symlink_to(self.title / "assets")
                (self.title / "olddir/file").symlink_to(self.console / "data/other.txt")
                stale = {"old.txt", "olddir/x.txt", "olddir/file", "songs", "same"}

                result = self.deploy()
                self.assertIn(f"\n  {HOME}/songs\n", result.stdout)
                self.assertNotIn("mine.txt", result.stdout)
                self.assertEqual(self.deleted(), [])

                self.deploy(DEPLOY_PRUNE="1")
                self.assertEqual(set(self.deleted()), {f"{HOME}/{name}" for name in stale})
                self.assertEqual(self.tree(), set(BUILD))
                self.assertEqual(self.tree(self.console / "data") - self.tree_of_title(),
                                 {"songs/mine.txt", "other.txt"})

    def tree_of_title(self):
        return {f"homebrew/{TITLE}/{name}" for name in self.tree()}

    def test_a_link_in_place_of_a_build_folder_is_left_alone(self):
        self.write(self.console / "data/elsewhere", {"private.txt": "x"})
        self.write(self.title, {"old.txt": "x"})
        (self.title / "assets").symlink_to(self.console / "data/elsewhere")
        result = self.deploy(DEPLOY_PRUNE="1")
        self.assertIn(f"Not checked, it is a link: {HOME}/assets\n", result.stdout)
        self.assertEqual(self.deleted(), [f"{HOME}/old.txt"])
        self.assertTrue((self.console / "data/elsewhere/private.txt").exists())
        self.assertTrue((self.title / "assets").is_symlink())

    def test_a_title_folder_that_is_a_link_is_left_alone(self):
        self.write(self.console / "data/elsewhere", {"private.txt": "x"})
        self.title.symlink_to(self.console / "data/elsewhere")
        result = self.deploy(DEPLOY_PRUNE="1")
        self.assertIn(f"Not checked, it is a link: {HOME}\n", result.stdout)
        self.assertEqual(self.deleted(), [])
        self.assertTrue((self.console / "data/elsewhere/private.txt").exists())

    def test_nothing_is_deleted_by_a_doubtful_listing(self):
        self.write(self.title, {"old.txt": "x", "assets/old.txt": "x"})
        self.server.hidden = {b"icon0.png"}
        result = self.deploy(expected=1, DEPLOY_PRUNE="1")
        self.assertIn("does not list 1 uploaded file(s), such as sce_sys/icon0.png", result.stderr)
        self.server.hidden = set()
        self.server.rmd_reply = "550 Computer says no"
        result = self.deploy(expected=1, DEPLOY_PRUNE="1")
        self.assertIn("is a folder or a link: 550 Computer says no", result.stderr)
        # Without pruning the deploy itself still succeeds.
        self.assertIn("Looking for old files failed", self.deploy().stderr)
        self.assertEqual(self.deleted(), [])
        self.assertEqual(self.tree(), set(BUILD) | {"old.txt", "assets/old.txt"})

    def test_dry_run_makes_no_connection(self):
        for prune in ("0", "1"):
            result = self.deploy(DEPLOY_DRY_RUN="1", DEPLOY_PRUNE=prune)
            self.assertIn("no network request was sent", result.stdout)
            self.assertEqual("Would then delete" in result.stdout, prune == "1")
        self.assertEqual(self.server.connections, 0)
        result = self.deploy(expected=2, DEPLOY_PRUNE="yes")
        self.assertIn("DEPLOY_PRUNE must be 0 or 1", result.stderr)
        self.assertEqual(self.server.connections, 0)


if __name__ == "__main__":
    unittest.main()
