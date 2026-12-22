// GoldenNote - Loads the PS4's system modules and knows which functions are really there.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "modules_ps4.hpp"

#include "boot_ps4.hpp"
#include "graphics_plan.hpp"
#include "kernel_ps4.hpp"

#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <sys/stat.h>

namespace hui::ps4::modules
{

namespace
{

enum Guarded
{
#define PS4_GUARDED(module, function) guarded_##function,
#define PS4_CHECKED(module, function)
#include "imports.inc"
#undef PS4_GUARDED
#undef PS4_CHECKED
    kGuardedCount
};

struct Function
{
    const char *module;
    const char *name;
};
constexpr Function kGuarded[] = {
#define PS4_GUARDED(module, function) {#module, #function},
#define PS4_CHECKED(module, function)
#include "imports.inc"
#undef PS4_GUARDED
#undef PS4_CHECKED
};
constexpr Function kPiglet[] = {
#define PS4_GUARDED(module, function)
#define PS4_CHECKED(module, function) {#module, #function},
#include "imports.inc"
#undef PS4_GUARDED
#undef PS4_CHECKED
};

std::atomic<bool> g_there[kGuardedCount];
std::atomic<bool> g_refused[kGuardedCount];

struct SystemModule
{
    const char *name;
    std::uint32_t id; // 0: the system has no number for it, only a file
    const char *use;
};
// The first three are what the others talk through; nothing of ours calls them.
constexpr SystemModule kSystem[] = {
    {"libSceSysCore", ORBIS_SYSMODULE_INTERNAL_SYSCORE, "basis of the others"},
    {"libSceMbus", 0, "basis of sound and controller"},
    {"libSceIpmi", ORBIS_SYSMODULE_INTERNAL_IPMI, "basis of the others"},
    {"libSceSystemService", ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE, "splash screen, leaving"},
    {"libSceUserService", ORBIS_SYSMODULE_INTERNAL_USER_SERVICE, "who plays"},
    {"libScePad", ORBIS_SYSMODULE_INTERNAL_PAD, "controller"},
    {"libSceAudioOut", ORBIS_SYSMODULE_INTERNAL_AUDIOOUT, "sound"},
    {"libSceAudioIn", ORBIS_SYSMODULE_INTERNAL_AUDIOIN, "headset microphone"},
    {"libSceNet", ORBIS_SYSMODULE_INTERNAL_NET, "network"},
    {"libSceVideoOut", ORBIS_SYSMODULE_INTERNAL_VIDEO_OUT, "Piglet's picture"},
};

constexpr std::size_t kMaxModules = 256;

struct Loaded
{
    OrbisKernelModule handles[kMaxModules];
    std::size_t count = 0;
};

bool read_loaded(Loaded *out)
{
    const std::int32_t error = sceKernelGetModuleList(out->handles, kMaxModules, &out->count);
    if (error == 0 && out->count <= kMaxModules)
        return true;
    out->count = 0;
    boot::say("the list of modules can't be read: %s", system_error(error).text);
    return false;
}

// "libScePad" is "libScePad.sprx", not "libScePadTracker.sprx".
bool is_named(const char *file, const char *name)
{
    const std::size_t length = std::strlen(name);
    return std::strncmp(file, name, length) == 0 && (file[length] == '\0' || file[length] == '.');
}

std::int32_t find_loaded(const char *name)
{
    Loaded loaded;
    if (!read_loaded(&loaded))
        return -1;
    for (std::size_t i = 0; i < loaded.count; ++i)
    {
        OrbisKernelModuleInfo info{};
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(loaded.handles[i], &info) == 0 && is_named(info.name, name))
            return loaded.handles[i];
    }
    return -1;
}

bool has_function(std::int32_t handle, const char *name)
{
    void *address = nullptr;
    return sceKernelDlsym(handle, name, &address) == 0 && address != nullptr;
}

// Returns whether the module is there.
bool load_one(const SystemModule &module)
{
    char details[192];
    std::int32_t by_number = 0;
    std::int32_t handle = find_loaded(module.name);
    const bool early = handle >= 0;
    if (!early && module.id != 0)
    {
        by_number = static_cast<std::int32_t>(
            sceSysmoduleLoadModuleInternal(static_cast<OrbisSysModuleInternal>(module.id)));
        handle = find_loaded(module.name);
    }
    if (handle < 0 && (module.id == 0 || by_number < 0))
    {
        const char *const word = sceKernelGetFsSandboxRandomWord();
        std::snprintf(details, sizeof(details), "/%s/common/lib/%s.sprx",
                      word != nullptr && *word != '\0' ? word : "system", module.name);
        handle = load_file(details);
    }
    const bool there = handle >= 0 || (module.id != 0 && by_number >= 0);
    std::snprintf(details, sizeof(details), "module %s (%s): %s, handle 0x%x, by number %s",
                  module.name, module.use,
                  early   ? "was there already"
                  : there ? "loaded"
                          : "MISSING",
                  static_cast<unsigned>(handle), system_error(by_number).text);
    boot::say("%s", details);
    return there;
}

} // namespace

std::int32_t load_file(const char *path)
{
    struct stat facts
    {
    };
    const bool seen = ::stat(path, &facts) == 0;
    boot::say("-> loading %s (%lld bytes)", path,
              seen ? static_cast<long long>(facts.st_size) : -1LL);
    std::int32_t result = 0;
    const std::int32_t handle = ps4_load_module(path, 0, nullptr, 0, nullptr, &result);
    if (handle >= 0)
        boot::say("   ok: handle 0x%x, start returned %d", static_cast<unsigned>(handle), result);
    else
        boot::say("   FAILED: %s", system_error(handle).text);
    return handle;
}

void load_system()
{
    for (const SystemModule &module : kSystem)
    {
        const bool there = load_one(module);
        const std::int32_t handle = there ? find_loaded(module.name) : -1;
        int wanted = 0;
        int found = 0;
        for (int i = 0; i < kGuardedCount; ++i)
        {
            if (std::strcmp(kGuarded[i].module, module.name) != 0)
                continue;
            ++wanted;
            const bool seen = handle >= 0 && has_function(handle, kGuarded[i].name);
            g_there[i].store(seen);
            found += seen ? 1 : 0;
        }
        if (wanted == 0)
            continue;
        // Not one of them found: the question itself isn't answered on this console. The
        // module is loaded, so its functions are taken to be there.
        const bool answered = found > 0;
        for (int i = 0; i < kGuardedCount; ++i)
        {
            if (std::strcmp(kGuarded[i].module, module.name) != 0)
                continue;
            if (there && !answered)
                g_there[i].store(true);
            else if (!g_there[i].load())
                boot::say("function %s is MISSING; the game goes on without it", kGuarded[i].name);
        }
        boot::say("module %s: %d of %d functions found%s", module.name, found, wanted,
                  there && !answered ? " (can't be asked, taken as there)" : "");
    }
}

bool piglet_complete(std::int32_t handle)
{
    int found = 0;
    for (const Function &function : kPiglet)
        found += has_function(handle, function.name) ? 1 : 0;
    boot::say("Piglet: %d of %d functions found%s", found, static_cast<int>(std::size(kPiglet)),
              found == 0 ? " (can't be asked, taken as there)" : "");
    if (found == 0 || found == static_cast<int>(std::size(kPiglet)))
        return true;
    for (const Function &function : kPiglet)
        if (!has_function(handle, function.name))
            boot::say("Piglet has no %s", function.name);
    return false;
}

void list_loaded()
{
    Loaded loaded;
    if (!read_loaded(&loaded))
        return;
    boot::say("%zu modules in the process:", loaded.count);
    for (std::size_t i = 0; i < loaded.count; ++i)
    {
        OrbisKernelModuleInfo info{};
        info.size = sizeof(info);
        const std::int32_t error = sceKernelGetModuleInfo(loaded.handles[i], &info);
        if (error == 0)
            boot::say("   0x%x %.64s, code at %p, %u KiB", static_cast<unsigned>(loaded.handles[i]),
                      info.name, info.segmentInfo[0].address, info.segmentInfo[0].size / 1024);
        else
            boot::say("   0x%x: %s", static_cast<unsigned>(loaded.handles[i]),
                      system_error(error).text);
    }
}

} // namespace hui::ps4::modules

// The guards. The linker sends every call of a guarded function here (--wrap). All parameters
// are whole numbers or pointers, which travel in the same six registers whatever their types
// are, so one shape fits all.
extern "C"
{
    long ps4_guard_refused(int function)
    {
        using namespace hui::ps4;
        if (!modules::g_refused[function].exchange(true))
            boot::say("refused: %s is not there", modules::kGuarded[function].name);
        return static_cast<std::int32_t>(0x8002004e); // "not there on this console"
    }

#define PS4_GUARDED(module, function)                                                              \
    long __real_##function(long, long, long, long, long, long);                                    \
    long __wrap_##function(long a, long b, long c, long d, long e, long f)                         \
    {                                                                                              \
        using namespace hui::ps4::modules;                                                         \
        return g_there[guarded_##function].load(std::memory_order_relaxed)                         \
                   ? __real_##function(a, b, c, d, e, f)                                           \
                   : ps4_guard_refused(guarded_##function);                                        \
    }
#define PS4_CHECKED(module, function)
#include "imports.inc"
#undef PS4_GUARDED
#undef PS4_CHECKED
}
