// GoldenNote - Finds the driver's OpenGL functions on Windows.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#if defined(_WIN32)
#include <GL/glcorearb.h>
#include <SDL3/SDL.h>

// `name` becomes the pointer, #name stays OpenGL's own name.
#define PC_GL_DEFINE(type, name) type name = nullptr;
PC_GL_FUNCTIONS(PC_GL_DEFINE)

namespace hui::windows
{
// The name of the first function the driver lacks, or null.
const char *load_opengl()
{
#define PC_GL_LOAD(type, name)                                                                     \
    name = reinterpret_cast<type>(SDL_GL_GetProcAddress(#name));                                   \
    if (name == nullptr)                                                                           \
        return #name;
    PC_GL_FUNCTIONS(PC_GL_LOAD)
    return nullptr;
}
} // namespace hui::windows
#endif
