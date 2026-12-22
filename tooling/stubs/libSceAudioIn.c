/*
 * GoldenNote - Import stub for the console's microphone library (libSceAudioIn).
 * Copyright (C) 2026 GoldenNote contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The public PS5 payload SDK ships no libSceAudioIn stub. Link-time names only:
 * tools/build-import-stubs.sh compiles this into tooling/stubs/libSceAudioIn.so
 * with the SONAME libSceAudioIn.sprx, and the native link step turns each name
 * into the console's NID import. The bodies never run.
 *
 * Keep the list to these five names, which T-001 called on the console. One
 * name the console lacks makes its loader refuse the whole title before main().
 */

int sceAudioInInit(void)
{
    return 0;
}
int sceAudioInOpen(void)
{
    return 0;
}
int sceAudioInInput(void)
{
    return 0;
}
int sceAudioInGetSilentState(void)
{
    return 0;
}
int sceAudioInClose(void)
{
    return 0;
}
