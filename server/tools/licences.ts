// GoldenNote - Checks the licences of all packages in the lock file, and lists them.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

import { readFileSync } from "node:fs";

// All of these may be combined with GPL-3.0-or-later.
const FINE = ["MIT", "ISC", "0BSD", "BSD-2-Clause", "BSD-3-Clause", "CC0-1.0", "Apache-2.0"];
const ALSO_FINE = ["LGPL-3.0-or-later"];

interface Lock {
  packages: Record<string, { version?: string; license?: string }>;
}

const lock = JSON.parse(
  readFileSync(new URL("../package-lock.json", import.meta.url), "utf8"),
) as Lock;
const byLicence = new Map<string, string[]>();
let bad = 0;
for (const [path, { version, license = "none given" }] of Object.entries(lock.packages)) {
  if (path === "") {
    continue;
  }
  const parts = license.split(/ (?:AND|OR) /).map((part) => part.replace(/[()]/g, ""));
  if (!parts.every((part) => [...FINE, ...ALSO_FINE].includes(part))) {
    console.error(`look at the licence of ${path}: ${license}`);
    bad += 1;
  }
  const name = `${path.slice(path.lastIndexOf("node_modules/") + 13)} ${version}`;
  byLicence.set(license, [...(byLicence.get(license) ?? []), name]);
}
if (process.argv.includes("--list")) {
  for (const [licence, names] of [...byLicence].sort()) {
    console.log(`${licence}: ${names.sort().join(", ")}`);
  }
}
console.log(`licences: ${Object.keys(lock.packages).length - 1} packages, ${bad} to look at`);
process.exit(bad === 0 ? 0 : 1);
