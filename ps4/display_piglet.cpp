// GoldenNote - PS4 Piglet EGL + OpenGL ES 2.0 display wrapper.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The order of the steps, one folder for both modules, trying several configurations and the
// swap interval before the surface come from Ps4Platform.cpp in libultraship's PS4 branch (the
// port of Ship of Harkinian), which proved them on a console: Copyright (c) 2022 kenix3,
// Copyright (c) 2026 Ship of Harkinian PS4 port contributors, MIT License
// (licences/shipofharkinian-ps4.txt).

#include "display_piglet.hpp"

#include "boot_ps4.hpp"
#include "modules_ps4.hpp"

#include "core/save_file.hpp"
#include "platform/ps5/system.hpp"

#include <orbis/libkernel.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace hui::ps4
{

namespace
{

constexpr std::int64_t kFrameUs = 16683; // 59.94 pictures a second
constexpr std::uint32_t kMiB = 1024 * 1024;

const char *or_none(const void *text)
{
    return text != nullptr ? static_cast<const char *>(text) : "(none)";
}

bool is_file(const std::string &path)
{
    struct stat facts
    {
    };
    return ::stat(path.c_str(), &facts) == 0 && S_ISREG(facts.st_mode);
}

// Logs the result of an EGL call.
bool egl_step(bool worked)
{
    if (worked)
        boot::step_ok();
    else
        boot::step_failed(egl_error(eglGetError()).text);
    return worked;
}

} // namespace

DisplayPiglet::~DisplayPiglet()
{
    close();
}

bool DisplayPiglet::fail(const char *message)
{
    last_error_ = message;
    return false;
}

bool DisplayPiglet::load_modules()
{
    const auto folders = module_folders(sceKernelGetFsSandboxRandomWord(), overrides_.modules);
    for (const std::string &folder : folders)
        boot::say("looking in %s: Piglet %s, shader compiler %s", folder.c_str(),
                  is_file(folder + "/" + kPigletFile) ? "yes" : "no",
                  is_file(folder + "/" + kCompilerFile) ? "yes" : "no");
    const auto choices = module_choices(folders, is_file);
    if (choices.empty())
        return fail("the two graphics modules are missing. Put libScePigletv2VSH.sprx and "
                    "libSceShaccVSH.sprx into /data/GoldenNote/modules");

    // A damaged pair must not hide a good one further down.
    for (const ModuleChoice &choice : choices)
    {
        boot::step("loading the graphics modules");
        boot::say("from %s%s (a pair known to work has 744208 and 10394272 bytes)",
                  choice.folder.c_str(), choice.compiler ? "" : ", WITHOUT a shader compiler");
        piglet_mod_ = modules::load_file((choice.folder + "/" + kPigletFile).c_str());
        if (piglet_mod_ < 0)
            continue;
        shacc_mod_ = choice.compiler
                         ? modules::load_file((choice.folder + "/" + kCompilerFile).c_str())
                         : -1;
        if (choice.compiler && shacc_mod_ < 0)
        {
            std::int32_t result = 0;
            boot::say("-> unloading this Piglet, its compiler doesn't load");
            const std::int32_t error =
                sceKernelStopUnloadModule(piglet_mod_, 0, nullptr, 0, nullptr, &result);
            boot::say("   %s", system_error(error).text);
            piglet_mod_ = -1;
            continue;
        }
        module_folder_ = choice.folder;
        boot::step_ok();
        if (!modules::piglet_complete(piglet_mod_))
            return fail("this Piglet module lacks functions");
        return true;
    }
    return fail("the graphics modules can't be loaded. Copy both again, in binary mode");
}

bool DisplayPiglet::start_display(int width, int height)
{
    const boot::Memory free = boot::memory("before Piglet");
    const auto configs = piglet_configs(free.direct_block, free.flexible, overrides_.config);
    for (const PigletConfig &plan : configs)
    {
        char name[160];
        std::snprintf(name, sizeof(name),
                      "configuration %d: flags 0x%x, system %u, video %u, flexible %u, commands "
                      "2 x %u MiB",
                      plan.number, plan.flags, plan.system_mib, plan.video_mib, plan.flexible_mib,
                      plan.command_mib);
        boot::step(name);
        OrbisPglConfig config;
        std::memset(&config, 0, sizeof(config));
        config.size = sizeof(config);
        config.flags = plan.flags;
        config.processOrder = 1;
        config.systemSharedMemorySize = std::uint64_t{plan.system_mib} * kMiB;
        config.videoSharedMemorySize = std::uint64_t{plan.video_mib} * kMiB;
        config.maxMappedFlexibleMemory = std::uint64_t{plan.flexible_mib} * kMiB;
        config.drawCommandBufferSize = plan.command_mib * kMiB;
        config.lcueResourceBufferSize = plan.command_mib * kMiB;
        config.dbgPosCmd_0x40 = static_cast<std::uint32_t>(width);
        config.dbgPosCmd_0x44 = static_cast<std::uint32_t>(height);
        config.unk_0x5C = 2;
        if (!scePigletSetConfigurationVSH(&config))
        {
            boot::step_failed("scePigletSetConfigurationVSH said no");
            continue;
        }
        boot::step_ok("accepted, which proves little");

        boot::step("eglGetDisplay");
        display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (egl_step(display_ != EGL_NO_DISPLAY))
        {
            set_up_ =
                "configuration " + std::to_string(plan.number) + ", modules " + module_folder_;
            return true;
        }
        (void)boot::memory("after the failed try");
    }
    return fail("no configuration of Piglet works");
}

bool DisplayPiglet::choose_config(EGLConfig *config)
{
    // We need no depth. The others only in case this Piglet has no such configuration.
    static constexpr EGLint kTries[][3] = {{8, 0, 0}, {0, 0, 0}, {8, 24, 8}, {8, 16, 0}};
    for (const auto &attempt : kTries)
    {
        const EGLint attributes[] = {
            EGL_RED_SIZE,
            8,
            EGL_GREEN_SIZE,
            8,
            EGL_BLUE_SIZE,
            8,
            EGL_ALPHA_SIZE,
            attempt[0],
            EGL_DEPTH_SIZE,
            attempt[1],
            EGL_STENCIL_SIZE,
            attempt[2],
            EGL_SAMPLE_BUFFERS,
            0,
            EGL_SAMPLES,
            0,
            EGL_RENDERABLE_TYPE,
            EGL_OPENGL_ES2_BIT,
            EGL_SURFACE_TYPE,
            EGL_WINDOW_BIT,
            EGL_NONE,
        };
        char name[80];
        std::snprintf(name, sizeof(name), "eglChooseConfig (alpha %d, depth %d, stencil %d)",
                      attempt[0], attempt[1], attempt[2]);
        boot::step(name);
        EGLint count = 0;
        if (eglChooseConfig(display_, attributes, config, 1, &count) == EGL_TRUE && count > 0)
        {
            boot::step_ok();
            return true;
        }
        boot::step_failed(egl_error(eglGetError()).text);
    }
    return false;
}

void DisplayPiglet::log_limits()
{
    const char *const name = or_none(glGetString(GL_RENDERER));
    renderer_name_ = name;
    boot::say("OpenGL: %s, %s, %s, GLSL %s", or_none(glGetString(GL_VENDOR)), name,
              or_none(glGetString(GL_VERSION)), or_none(glGetString(GL_SHADING_LANGUAGE_VERSION)));
    // In pieces: the list is longer than a line of the log.
    const char *extensions = or_none(glGetString(GL_EXTENSIONS));
    for (std::size_t left = std::strlen(extensions); left > 0;)
    {
        std::size_t piece = left < 400 ? left : 400;
        while (piece < left && piece > 1 && extensions[piece] != ' ')
            --piece;
        boot::say("extensions: %.*s", static_cast<int>(piece), extensions);
        extensions += piece;
        left -= piece;
    }
    // What our shaders use: src and ps4/gles2_renderer.cpp.
    const struct
    {
        const char *name;
        GLenum what;
        GLint needed;
    } kLimits[] = {
        {"textures in one shader", GL_MAX_TEXTURE_IMAGE_UNITS, 9},
        {"varying vectors", GL_MAX_VARYING_VECTORS, 8},
        {"attributes", GL_MAX_VERTEX_ATTRIBS, 7},
        {"texture size", GL_MAX_TEXTURE_SIZE, 2048},
    };
    for (const auto &limit : kLimits)
    {
        GLint value = 0;
        glGetIntegerv(limit.what, &value);
        boot::say("limit, %s: %d, needed %d%s", limit.name, value, limit.needed,
                  value < limit.needed ? "  TOO FEW" : "");
    }
    boot::say("OpenGL error after the start: 0x%x", static_cast<unsigned>(glGetError()));
}

bool DisplayPiglet::open(int width, int height)
{
    const char *overrides_path = boot::graphics_path();
    std::string text;
    if (save::read_file(overrides_path, &text, 4096))
    {
        overrides_ = parse_overrides(text);
        boot::say("%s: config=%d swap=%d modules=%s", overrides_path, overrides_.config,
                  overrides_.swap_interval, overrides_.modules.c_str());
    }
    if (!load_modules() || !start_display(width, height))
        return false;

    EGLint major = 0;
    EGLint minor = 0;
    boot::step("eglInitialize");
    if (!egl_step(eglInitialize(display_, &major, &minor) == EGL_TRUE))
        return fail("eglInitialize failed");
    boot::say("EGL %d.%d", major, minor);

    boot::step("eglBindAPI");
    if (!egl_step(eglBindAPI(EGL_OPENGL_ES_API) == EGL_TRUE))
        return fail("eglBindAPI failed");

    // Before the surface is made: set to 1 afterwards, the first swap never came back (Ship of
    // Harkinian). 0 and a timer of our own is what the Piglet programs that work use.
    boot::step(overrides_.swap_interval == 1 ? "eglSwapInterval 1" : "eglSwapInterval 0");
    (void)egl_step(eglSwapInterval(display_, overrides_.swap_interval) == EGL_TRUE);

    EGLConfig config = nullptr;
    if (!choose_config(&config))
        return fail("eglChooseConfig failed");

    OrbisPglWindow window{0, static_cast<khronos_uint32_t>(width),
                          static_cast<khronos_uint32_t>(height), 0};
    const EGLint surface_attributes[] = {EGL_RENDER_BUFFER, EGL_BACK_BUFFER, EGL_NONE};
    boot::step("eglCreateWindowSurface");
    surface_ = eglCreateWindowSurface(display_, config, &window, surface_attributes);
    if (!egl_step(surface_ != EGL_NO_SURFACE))
        return fail("eglCreateWindowSurface failed");

    const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    boot::step("eglCreateContext");
    context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, context_attributes);
    if (!egl_step(context_ != EGL_NO_CONTEXT))
        return fail("eglCreateContext failed");

    boot::step("eglMakeCurrent");
    if (!egl_step(eglMakeCurrent(display_, surface_, surface_, context_) == EGL_TRUE))
        return fail("eglMakeCurrent failed");

    width_ = width;
    height_ = height;
    log_limits();

    // One plain picture before the shaders: if only this one works, the compiler is at fault.
    boot::step("first picture: one colour, no shader");
    glViewport(0, 0, width, height);
    glClearColor(0.05f, 0.06f, 0.18f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!swap())
        return fail("the first picture could not be shown");
    boot::step_ok();
    (void)boot::memory("with Piglet running");
    return true;
}

bool DisplayPiglet::swap()
{
    if (display_ == EGL_NO_DISPLAY || surface_ == EGL_NO_SURFACE)
        return false;
    // The first few in full: a swap that never returns would otherwise leave no trace.
    const bool logged = swaps_ < 3;
    if (logged)
        boot::say("-> eglSwapBuffers %llu", static_cast<unsigned long long>(swaps_ + 1));
    const std::int64_t before = sys::monotonic_us();
    const bool shown = eglSwapBuffers(display_, surface_) == EGL_TRUE;
    const std::int64_t after = sys::monotonic_us();
    if (logged)
        boot::say("   %s after %.1f ms", shown ? "ok" : egl_error(eglGetError()).text,
                  static_cast<double>(after - before) / 1e3);
    ++swaps_;
    if (!shown && !swap_failed_)
    {
        swap_failed_ = true;
        boot::say("picture %llu could not be shown", static_cast<unsigned long long>(swaps_));
    }

    if (overrides_.swap_interval == 0)
    {
        // A picture that came late starts a new count instead of being made up for.
        next_frame_us_ += kFrameUs;
        if (next_frame_us_ < after || next_frame_us_ > after + kFrameUs)
            next_frame_us_ = after;
        else
            sys::sleep_us(static_cast<std::uint32_t>(next_frame_us_ - after));
    }
    return shown;
}

void DisplayPiglet::close()
{
    if (display_ != EGL_NO_DISPLAY)
    {
        boot::say("closing the display");
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context_ != EGL_NO_CONTEXT)
            eglDestroyContext(display_, context_);
        if (surface_ != EGL_NO_SURFACE)
            eglDestroySurface(display_, surface_);
        eglTerminate(display_);
    }
    display_ = EGL_NO_DISPLAY;
    surface_ = EGL_NO_SURFACE;
    context_ = EGL_NO_CONTEXT;
    width_ = height_ = 0;
    // The modules stay loaded: the program ends next, and the system takes them out.
}

} // namespace hui::ps4
