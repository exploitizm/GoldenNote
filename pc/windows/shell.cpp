// GoldenNote - The Windows side of pc/shell.hpp: folders, messages, timers.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#if defined(_WIN32)
#include "../shell.hpp"
#include "core/folders.hpp"
#include "files.hpp"
#include "karaoke/file_system.hpp"
#include "window_size.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <openssl/crypto.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>

namespace hui::windows
{
const char *load_opengl(); // opengl.cpp
}

namespace hui::pc
{
namespace
{
// With '/', as the game writes paths; "" if Windows doesn't know the folder.
std::string known_folder(const KNOWNFOLDERID &id)
{
    PWSTR path = nullptr;
    std::string out;
    // Documents can be moved (OneDrive, another drive), so it is asked for and never built.
    if (SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &path) == S_OK)
        out = windows::utf8(path);
    CoTaskMemFree(path);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

std::wstring program_folder()
{
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path.substr(0, path.find_last_of(L'\\'));
}
} // namespace

std::vector<std::string> arguments(int, char **)
{
    std::vector<std::string> out;
    int count = 0;
    LPWSTR *const list = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; list != nullptr && i < count; ++i)
        out.push_back(windows::utf8(list[i]));
    LocalFree(list);
    return out;
}

Folders default_folders()
{
    ::karaoke::PosixFileSystem fs;
    const auto resolved = folders::resolve_windows(fs, known_folder(FOLDERID_Documents),
                                                   known_folder(FOLDERID_LocalAppData));
    Folders folders;
    folders.songs = resolved.songs.primary;
    folders.song_roots = resolved.songs.roots;
    folders.data = resolved.data;
    return folders;
}

std::string absolute(const std::string &folder)
{
    const std::wstring name = windows::wide(folder);
    const DWORD size = name.empty() ? 0 : GetFullPathNameW(name.c_str(), 0, nullptr, nullptr);
    if (size == 0)
        return {};
    std::wstring full(size, L'\0');
    full.resize(GetFullPathNameW(name.c_str(), size, full.data(), nullptr));
    std::string out = windows::utf8(full);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

bool microphones_refused()
{
    // What Settings > Privacy & security > Microphone writes: for the whole PC, for this user's
    // apps, and for "desktop apps", which this is. Missing means never changed, so allowed.
    constexpr const wchar_t *kStore = L"Software\\Microsoft\\Windows\\CurrentVersion\\"
                                      L"CapabilityAccessManager\\ConsentStore\\microphone";
    const auto denied = [](HKEY root, const std::wstring &key)
    {
        wchar_t value[16] = {};
        DWORD size = sizeof(value);
        return RegGetValueW(root, key.c_str(), L"Value", RRF_RT_REG_SZ, nullptr, value, &size) ==
                   ERROR_SUCCESS &&
               std::wstring(value) == L"Deny";
    };
    return denied(HKEY_LOCAL_MACHINE, kStore) || denied(HKEY_CURRENT_USER, kStore) ||
           denied(HKEY_CURRENT_USER, std::wstring(kStore) + L"\\NonPackaged");
}

bool make_folder(const std::string &folder)
{
    return windows::make_directories(folder);
}

bool prepare(const Folders &folders)
{
    // Started from a shortcut, a terminal or another program: assets/ lies beside the .exe.
    if (SetCurrentDirectoryW(program_folder().c_str()) == 0)
        return false;
    windows::finish_replacing(folders.data);
    // Sleeping threads wake up every 15.6 ms otherwise; the microphone and the phones need 5 ms.
    // Windows 11 takes the finer timer away from programs whose window is covered, unless told.
    timeBeginPeriod(1);
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
    // OpenSSL would look for settings in a folder of the PC it was built on (C:\msys64),
    // which anybody could create on another PC.
    OPENSSL_init_crypto(OPENSSL_INIT_NO_LOAD_CONFIG, nullptr);
    return true;
}

void fail(const std::string &why)
{
    MessageBoxW(nullptr, windows::wide(why).c_str(), L"GoldenNote",
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

SDL_Point window_size()
{
    const SDL_DisplayID display = SDL_GetPrimaryDisplay();
    SDL_Rect desktop{};
    SDL_GetDisplayUsableBounds(display, &desktop);
    const auto size =
        windows::window_size(SDL_GetDisplayContentScale(display), desktop.w, desktop.h);
    return {size.width, size.height};
}

const char *load_opengl()
{
    return windows::load_opengl();
}
} // namespace hui::pc
#endif
