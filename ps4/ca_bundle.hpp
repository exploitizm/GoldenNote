// GoldenNote - CA certificate bundle lookup shared by PS4 libcurl and FFmpeg HTTPS.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

namespace hui::ps4
{

// Returns the path to a readable PEM/CER CA bundle, or nullptr if none is available.
// On PS4, checks the console's own CA list first, then the bundled Mozilla CA list
// at /app0/assets/certs/cacert.pem. Never disables certificate verification.
const char *ca_bundle_path();

// Host-test hook to point ca_bundle_path() at a test file (or "" to simulate missing CA).
void set_ca_bundle_override(const char *path);

// Initializes libcurl global state exactly once (call on the main thread before spawning
// any worker threads on PS4; safe to call again from worker paths).
void init_curl_once();

} // namespace hui::ps4
