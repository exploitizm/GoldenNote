# GoldenNote - Check publication failures without the console toolchain.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class PackageTests(unittest.TestCase):
    def test_rejected_build_keeps_last_package(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            script = root / "tools/build-ps5-fpkg.sh"
            script.parent.mkdir()
            shutil.copyfile(Path(__file__).resolve().parents[1] / "tools" / script.name, script)
            (root / "sce_sys").mkdir()
            (root / "sce_sys/param.json").write_text('{"titleId":"PPSA12345"}')
            (root / "dist/PPSA12345").mkdir(parents=True)
            (root / "dist/PPSA12345/eboot.bin").write_bytes(b"original")
            output = root / "dist/GoldenNote-PS5.pkg"
            output.write_bytes(b"previous")
            base = root / "build/ps5-fpkg"
            (base / "cli").mkdir(parents=True)
            for name in ("LibProsperoPKG.cs", "LibOrbisPkg.cs"):
                (base / name).touch()
            cli = base / "cli/alembic"
            cli.write_text("""#!/bin/bash
set -eu
if [[ $1 == fpkg-info ]]; then
    echo "FIH digest: ok"
    echo "entry digests: $(cat result)"
    echo "outer PFS: unencrypted, ICV ok"
elif [[ $3 == *.pkg ]]; then
    echo candidate > "$3"
else
    mkdir -p "$3/sce_sys"
    touch "$3"/sce_sys/{icon0.dds,keystone,license.dat,license.info,pfs-version.dat,playgo-{chunk,ficm,hash-table}.dat}
    echo changed > "$3/eboot.bin"
fi
""")
            cli.chmod(0o755)
            for digest, message in (("MISMATCH", "Package check failed"),
                                    ("ok", "Package altered eboot.bin")):
                with self.subTest(digest=digest):
                    (root / "result").write_text(digest)
                    run = subprocess.run(["bash", script], cwd=root, capture_output=True, text=True)
                    self.assertNotEqual(run.returncode, 0)
                    self.assertIn(message, run.stderr)
                    self.assertEqual(output.read_bytes(), b"previous")
                    self.assertFalse(list(output.parent.glob(".ps5-fpkg.*")))
