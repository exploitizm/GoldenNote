// GoldenNote - A make-believe PS4 that runs the real start-up code (ps4/) on the PC.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// tests/test_ps4_start.py builds it with ps4/boot_ps4.cpp, modules_ps4.cpp, display_piglet.cpp
// and graphics_plan.cpp, says in the environment what is broken, and reads the log. A call of a
// function whose module isn't loaded ends this program as it does on the console.
//
//   FAKE_ROOT      the folder that stands for "/"
//   FAKE_LACKS     system modules that can't be loaded, e.g. "libScePad,libSceNet"
//   FAKE_CONFIGS   how many configurations fail in eglGetDisplay before one works
//   FAKE_FAILS     an EGL function that fails
//   FAKE_DLSYM     "no": the console does not answer questions about functions

#include "../ps4/boot_ps4.hpp"
#include "../ps4/display_piglet.hpp"
#include "../ps4/heap_ps4.hpp"
#include "../ps4/modules_ps4.hpp"
#include "orbis/Pigletv2VSH.h"
#include "orbis/Sysmodule.h"
#include "orbis/libkernel.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace
{

struct Module
{
    std::string name;
    std::int32_t handle;
};

std::vector<Module> &modules()
{
    static std::vector<Module> instance{{"libkernel.sprx", 1}, {"libSceLibcInternal.sprx", 2}};
    return instance;
}

bool listed(const char *variable, const std::string &name)
{
    const char *list = std::getenv(variable);
    return list != nullptr &&
           (std::string(",") + list + ",").find("," + name + ",") != std::string::npos;
}

bool loaded(const std::string &name)
{
    for (const Module &module : modules())
        if (module.name == name + ".sprx")
            return true;
    return false;
}

std::int32_t add(const std::string &file)
{
    modules().push_back({file, static_cast<std::int32_t>(modules().size()) + 16});
    return modules().back().handle;
}

// What the console does: no return, no message of the program's own.
void need(const char *module, const char *function)
{
    if (loaded(module))
        return;
    std::fprintf(stderr, "CRASH: call to unpatched function %s of %s\n", function, module);
    _exit(99);
}

EGLBoolean egl(const char *function)
{
    need("libScePigletv2VSH", function);
    return listed("FAKE_FAILS", function) ? 0 : 1;
}

std::string on_this_pc(const char *path)
{
    const char *root = std::getenv("FAKE_ROOT");
    const bool console =
        std::strncmp(path, "/data", 5) == 0 || std::strncmp(path, "/app0", 5) == 0 ||
        std::strncmp(path, "/system", 7) == 0 || std::strncmp(path, "/WORD", 5) == 0;
    return root != nullptr && console ? std::string(root) + path : std::string(path);
}

int displays_asked = 0;

} // namespace

namespace hui::ps4
{
const HeapReport &heap_report()
{
    static const HeapReport report{
        HeapKind::system, 256u << 20, {{HeapKind::system, 256u << 20, 0}}, 1};
    return report;
}
std::size_t heap_capacity_bytes()
{
    return heap_report().capacity;
}
const char *heap_kind_name(HeapKind)
{
    return "make-believe memory";
}
void *heap_space()
{
    return nullptr;
}
} // namespace hui::ps4

extern "C"
{
    // Files: the linker sends these calls here.
    int __real_open(const char *path, int flags, ...);
    int __wrap_open(const char *path, int flags, ...)
    {
        return __real_open(on_this_pc(path).c_str(), flags, 0666);
    }
    int __real_stat(const char *path, struct stat *facts);
    int __wrap_stat(const char *path, struct stat *facts)
    {
        return __real_stat(on_this_pc(path).c_str(), facts);
    }
    int __real_mkdir(const char *path, mode_t mode);
    int __wrap_mkdir(const char *path, mode_t mode)
    {
        return __real_mkdir(on_this_pc(path).c_str(), mode);
    }
    int __real_unlink(const char *path);
    int __wrap_unlink(const char *path)
    {
        return __real_unlink(on_this_pc(path).c_str());
    }
    DIR *__real_opendir(const char *path);
    DIR *__wrap_opendir(const char *path)
    {
        return __real_opendir(on_this_pc(path).c_str());
    }
    int __real_rename(const char *from, const char *to);
    int __wrap_rename(const char *from, const char *to)
    {
        return __real_rename(on_this_pc(from).c_str(), on_this_pc(to).c_str());
    }
    int __real_clock_gettime(clockid_t clock, timespec *time)
    {
        return clock_gettime(clock, time);
    }

    // The kernel.
    const char *sceKernelGetFsSandboxRandomWord()
    {
        return "WORD";
    }
    std::int32_t sceKernelGetModuleList(OrbisKernelModule *handles, std::size_t size,
                                        std::size_t *count)
    {
        *count = modules().size() < size ? modules().size() : size;
        for (std::size_t i = 0; i < *count; ++i)
            handles[i] = modules()[i].handle;
        return 0;
    }
    std::int32_t sceKernelGetModuleInfo(OrbisKernelModule handle, OrbisKernelModuleInfo *info)
    {
        for (const Module &module : modules())
            if (module.handle == handle)
            {
                std::snprintf(info->name, sizeof(info->name), "%s", module.name.c_str());
                return 0;
            }
        return static_cast<std::int32_t>(0x80020002);
    }
    std::int32_t sceKernelDlsym(std::int32_t, const char *name, void **address)
    {
        static char something;
        if (listed("FAKE_DLSYM", "no") || listed("FAKE_LACKS", name) ||
            std::strcmp(name, "fflush") == 0)
            return static_cast<std::int32_t>(0x80020002);
        *address = &something;
        return 0;
    }
    std::int32_t sceKernelLoadStartModule(const char *path, std::size_t, const void *,
                                          std::uint32_t, const void *, std::int32_t *)
    {
        const std::string file = std::string(path).substr(std::string(path).rfind('/') + 1);
        struct stat facts
        {
        };
        if (__wrap_stat(path, &facts) != 0)
            return static_cast<std::int32_t>(0x80020002);
        if (facts.st_size == 0) // a damaged copy
            return static_cast<std::int32_t>(0x8002000d);
        return add(file);
    }
    std::int32_t sceKernelStopUnloadModule(OrbisKernelModule handle, std::size_t, const void *,
                                           std::uint32_t, void *, std::int32_t *)
    {
        std::erase_if(modules(), [&](const Module &module) { return module.handle == handle; });
        return 0;
    }
    std::uint32_t sceSysmoduleLoadModuleInternal(OrbisSysModuleInternal number)
    {
        const char *name = number == ORBIS_SYSMODULE_INTERNAL_AUDIOOUT  ? "libSceAudioOut"
                           : number == ORBIS_SYSMODULE_INTERNAL_AUDIOIN ? "libSceAudioIn"
                           : number == ORBIS_SYSMODULE_INTERNAL_SYSCORE ? "libSceSysCore"
                           : number == ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE
                               ? "libSceSystemService"
                           : number == ORBIS_SYSMODULE_INTERNAL_USER_SERVICE ? "libSceUserService"
                           : number == ORBIS_SYSMODULE_INTERNAL_NET          ? "libSceNet"
                           : number == ORBIS_SYSMODULE_INTERNAL_IPMI         ? "libSceIpmi"
                           : number == ORBIS_SYSMODULE_INTERNAL_PAD          ? "libScePad"
                                                                             : "libSceVideoOut";
        if (listed("FAKE_LACKS", name))
            return 0x805a1000;
        add(std::string(name) + ".sprx");
        return 0;
    }
    std::int32_t sceKernelSendNotificationRequest(std::int32_t, OrbisNotificationRequest *request,
                                                  std::size_t, std::int32_t)
    {
        std::fprintf(stderr, "NOTIFICATION: %s\n", request->message);
        return 0;
    }
    std::int32_t sceKernelDebugOutText(std::int32_t, const char *)
    {
        return 0;
    }
    std::size_t sceKernelGetDirectMemorySize()
    {
        return std::size_t{768} << 20;
    }
    std::int32_t sceKernelAvailableDirectMemorySize(std::int64_t, std::int64_t, std::size_t,
                                                    std::int64_t *, std::size_t *size)
    {
        *size = std::size_t{768} << 20;
        return 0;
    }
    std::int32_t sceKernelAvailableFlexibleMemorySize(std::size_t *size)
    {
        *size = std::size_t{240} << 20;
        return 0;
    }
    int sceLibcMspaceMallocStatsFast(void *, void *)
    {
        return -1;
    }
    int sceKernelUsleep(unsigned int microseconds)
    {
        static unsigned long long slept = 0;
        slept += microseconds;
        if (slept > 2'000'000) // the program has parked itself
            _exit(50);
        const timespec pause{0, static_cast<long>(microseconds) * 1000};
        return nanosleep(&pause, nullptr);
    }

    // Guarded functions, behind the real guards.
    long __wrap_sceSystemServiceLoadExec(long, long, long, long, long, long);
    long __wrap_sceSystemServiceHideSplashScreen(long, long, long, long, long, long);
    long __wrap_scePadInit(long, long, long, long, long, long);
#define FAKE(module, function, result)                                                             \
    long __real_##function(long, long, long, long, long, long)                                     \
    {                                                                                              \
        need(#module, #function);                                                                  \
        return result;                                                                             \
    }
#define PS4_GUARDED(module, function)                                                              \
    FAKE(module, function,                                                                         \
         std::strcmp(#function, "sceSystemServiceLoadExec") == 0 ? (_exit(0), 0L) : 7L)
#define PS4_CHECKED(module, function)
#include "../ps4/imports.inc"
#undef PS4_GUARDED
#undef PS4_CHECKED
    // system.cpp is compiled for the PC here, where nothing is renamed by the linker.
    int sceSystemServiceLoadExec(const char *, const char **)
    {
        return static_cast<int>(__wrap_sceSystemServiceLoadExec(0, 0, 0, 0, 0, 0));
    }
    int sceSystemServiceHideSplashScreen()
    {
        return static_cast<int>(__wrap_sceSystemServiceHideSplashScreen(0, 0, 0, 0, 0, 0));
    }

    // Piglet.
    bool scePigletSetConfigurationVSH(const OrbisPglConfig *)
    {
        return egl("scePigletSetConfigurationVSH") != 0;
    }
    EGLDisplay eglGetDisplay(void *)
    {
        const char *failing = std::getenv("FAKE_CONFIGS");
        (void)egl("eglGetDisplay");
        return displays_asked++ < (failing != nullptr ? std::atoi(failing) : 0) ? nullptr
                                                                                : &modules();
    }
    EGLBoolean eglInitialize(EGLDisplay, EGLint *major, EGLint *minor)
    {
        *major = 1;
        *minor = 4;
        return egl("eglInitialize");
    }
    EGLBoolean eglBindAPI(unsigned)
    {
        return egl("eglBindAPI");
    }
    EGLBoolean eglSwapInterval(EGLDisplay, EGLint)
    {
        return egl("eglSwapInterval");
    }
    EGLBoolean eglChooseConfig(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *count)
    {
        *count = 1;
        return egl("eglChooseConfig");
    }
    EGLSurface eglCreateWindowSurface(EGLDisplay, EGLConfig, void *, const EGLint *)
    {
        return egl("eglCreateWindowSurface") != 0 ? &modules() : nullptr;
    }
    EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const EGLint *)
    {
        return egl("eglCreateContext") != 0 ? &modules() : nullptr;
    }
    EGLBoolean eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext)
    {
        return egl("eglMakeCurrent");
    }
    EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface)
    {
        return egl("eglSwapBuffers");
    }
    EGLBoolean eglDestroyContext(EGLDisplay, EGLContext)
    {
        return egl("eglDestroyContext");
    }
    EGLBoolean eglDestroySurface(EGLDisplay, EGLSurface)
    {
        return egl("eglDestroySurface");
    }
    EGLBoolean eglTerminate(EGLDisplay)
    {
        return egl("eglTerminate");
    }
    EGLint eglGetError()
    {
        return 0x3000;
    }
    const unsigned char *glGetString(GLenum)
    {
        return reinterpret_cast<const unsigned char *>("fake GL_word GL_word");
    }
    void glGetIntegerv(GLenum, GLint *value)
    {
        *value = 8;
    }
    void glViewport(int, int, int, int)
    {
    }
    void glClearColor(float, float, float, float)
    {
    }
    void glClear(unsigned)
    {
    }
    GLenum glGetError()
    {
        return 0;
    }
}

// The order of ps4/main.cpp.
int main()
{
    using namespace hui::ps4;
    boot::start();
    modules::load_system();
    boot::check_console();
    boot::say("pad: %ld", __wrap_scePadInit(0, 0, 0, 0, 0, 0));
    static DisplayPiglet display;
    if (!display.open(1920, 1080))
        boot::fail(display.last_error().c_str());
    boot::check_timed_wait();
    boot::say("PICTURE: %s", display.set_up().c_str());
    display.close();
    _exit(0);
}
