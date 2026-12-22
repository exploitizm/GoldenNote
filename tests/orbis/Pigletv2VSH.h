// GoldenNote - The part of Piglet that the PS4 start-up code needs, for the PC.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

using khronos_uint32_t = std::uint32_t;
using EGLDisplay = void *;
using EGLSurface = void *;
using EGLContext = void *;
using EGLConfig = void *;
using EGLint = std::int32_t;
using EGLBoolean = unsigned;
using GLenum = unsigned;
using GLint = int;

#define EGL_NO_DISPLAY nullptr
#define EGL_NO_SURFACE nullptr
#define EGL_NO_CONTEXT nullptr
#define EGL_DEFAULT_DISPLAY nullptr
constexpr EGLBoolean EGL_TRUE = 1;
constexpr EGLint EGL_ALPHA_SIZE = 0x3021, EGL_BLUE_SIZE = 0x3022, EGL_GREEN_SIZE = 0x3023,
                 EGL_RED_SIZE = 0x3024, EGL_DEPTH_SIZE = 0x3025, EGL_STENCIL_SIZE = 0x3026,
                 EGL_SAMPLES = 0x3031, EGL_SAMPLE_BUFFERS = 0x3032, EGL_SURFACE_TYPE = 0x3033,
                 EGL_NONE = 0x3038, EGL_RENDERABLE_TYPE = 0x3040, EGL_BACK_BUFFER = 0x3084,
                 EGL_RENDER_BUFFER = 0x3086, EGL_CONTEXT_CLIENT_VERSION = 0x3098,
                 EGL_OPENGL_ES2_BIT = 4, EGL_WINDOW_BIT = 4;
constexpr unsigned EGL_OPENGL_ES_API = 0x30A0;
constexpr GLenum GL_VENDOR = 0x1F00, GL_RENDERER = 0x1F01, GL_VERSION = 0x1F02,
                 GL_EXTENSIONS = 0x1F03, GL_SHADING_LANGUAGE_VERSION = 0x8B8C,
                 GL_MAX_TEXTURE_IMAGE_UNITS = 0x8872, GL_MAX_VARYING_VECTORS = 0x8DFC,
                 GL_MAX_VERTEX_ATTRIBS = 0x8869, GL_MAX_TEXTURE_SIZE = 0x0D33;
constexpr unsigned GL_COLOR_BUFFER_BIT = 0x4000;

struct OrbisPglConfig
{
    std::uint32_t size, flags;
    std::uint8_t processOrder;
    std::uint64_t systemSharedMemorySize, videoSharedMemorySize, maxMappedFlexibleMemory;
    std::uint32_t dbgPosCmd_0x40, dbgPosCmd_0x44, drawCommandBufferSize, lcueResourceBufferSize;
    std::uint32_t unk_0x5C;
};

struct OrbisPglWindow
{
    khronos_uint32_t id, width, height, unused;
};

extern "C"
{
    bool scePigletSetConfigurationVSH(const OrbisPglConfig *config);
    EGLDisplay eglGetDisplay(void *native);
    EGLBoolean eglInitialize(EGLDisplay display, EGLint *major, EGLint *minor);
    EGLBoolean eglBindAPI(unsigned api);
    EGLBoolean eglSwapInterval(EGLDisplay display, EGLint interval);
    EGLBoolean eglChooseConfig(EGLDisplay display, const EGLint *attributes, EGLConfig *configs,
                               EGLint size, EGLint *count);
    EGLSurface eglCreateWindowSurface(EGLDisplay display, EGLConfig config, void *window,
                                      const EGLint *attributes);
    EGLContext eglCreateContext(EGLDisplay display, EGLConfig config, EGLContext share,
                                const EGLint *attributes);
    EGLBoolean eglMakeCurrent(EGLDisplay display, EGLSurface draw, EGLSurface read,
                              EGLContext context);
    EGLBoolean eglSwapBuffers(EGLDisplay display, EGLSurface surface);
    EGLBoolean eglDestroyContext(EGLDisplay display, EGLContext context);
    EGLBoolean eglDestroySurface(EGLDisplay display, EGLSurface surface);
    EGLBoolean eglTerminate(EGLDisplay display);
    EGLint eglGetError();
    const unsigned char *glGetString(GLenum name);
    void glGetIntegerv(GLenum name, GLint *value);
    void glViewport(int x, int y, int width, int height);
    void glClearColor(float r, float g, float b, float a);
    void glClear(unsigned mask);
    GLenum glGetError();
}
