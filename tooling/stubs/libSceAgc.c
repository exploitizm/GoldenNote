/*
 * youtube-tv - Import stub for the console's libSceAgc (GPU command buffers).
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Link-time names only: the native link step turns each into an NID import of
 * libSceAgc.prx, resolved by the console's loader. It is the ps5-opengl SDK's
 * own libSceAgc stub (the 20 names its Gallium driver imports) plus the one
 * name the vendored EVO-PLAYER AGC runtime adds, sceAgcDcbDmaData, which EVO
 * calls every frame on current firmware. Every name here must exist on the
 * console: an unresolved import rejects the whole app before main().
 *
 * Build: clang -shared -fPIC -nostdlib -Wl,-soname,libSceAgc.prx
 *        -o tooling/stubs/libSceAgc.so tooling/stubs/libSceAgc.c
 */

void sceAgcCbDispatch(void) {}
void sceAgcCbReleaseMem(void) {}
void sceAgcCbSetShRegisterRangeDirect(void) {}
void sceAgcCreateShader(void) {}
void sceAgcDcbAcquireMem(void) {}
void sceAgcDcbDrawIndex(void) {}
void sceAgcDcbDrawIndexAuto(void) {}
void sceAgcDcbSetCxRegistersIndirect(void) {}
void sceAgcDcbSetFlip(void) {}
void sceAgcDcbSetIndexBuffer(void) {}
void sceAgcDcbSetIndexCount(void) {}
void sceAgcDcbSetIndexSize(void) {}
void sceAgcDcbSetNumInstances(void) {}
void sceAgcDcbSetShRegistersIndirect(void) {}
void sceAgcDcbSetUcRegistersIndirect(void) {}
void sceAgcGetRegisterDefaults(void) {}
void sceAgcInit(void) {}
void sceAgcLinkShaders(void) {}
void sceAgcSetSubmitMode(void) {}
void sceAgcSuspendPoint(void) {}
void sceAgcDcbDmaData(void) {}
