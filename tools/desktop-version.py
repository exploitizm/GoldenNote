# GoldenNote - Use the Windows resource version for desktop installers.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
import json
from pathlib import Path

version = json.loads(Path("sce_sys/param.json").read_text())["contentVersion"]
major, minor, patch = map(int, version.split("."))
print(f"{major}.{minor}.{patch}")
