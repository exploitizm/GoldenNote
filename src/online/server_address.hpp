// GoldenNote - Default online room server address compiled into the game.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Default room server for PS5, PS4, Linux and Windows builds.
// Override at build time with `make GOLDENNOTE_ONLINE_SERVER=<url>` (or empty
// `make GOLDENNOTE_ONLINE_SERVER=` to disable online play).
// Room server URL keeps the running ps5karoke-rooms worker address so existing
// installations stay compatible; migrating the address is a separate step (D-041).
#define GOLDENNOTE_ONLINE_SERVER_DEFAULT "wss://ps5karoke-rooms.ps5karoke.workers.dev"
