// GoldenNote - Files on Windows: names in all languages, long paths, replacing in one step.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#if defined(_WIN32)
#include "files.hpp"
#include "core/save_file.hpp"
#include "karaoke/file_system.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <set>

namespace hui::windows
{
namespace
{
constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

struct Handle
{
    HANDLE value;
    explicit Handle(HANDLE handle) : value(handle)
    {
    }
    ~Handle()
    {
        close();
    }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    explicit operator bool() const
    {
        return value != INVALID_HANDLE_VALUE;
    }
    bool close()
    {
        const bool closed = value == INVALID_HANDLE_VALUE || CloseHandle(value) != 0;
        value = INVALID_HANDLE_VALUE;
        return closed;
    }
};

// Files whose new content still waits in "<path>.new". Nearly always empty, and then the
// counter alone answers: thousands of charts are read during a scan.
std::mutex waiting_mutex;
std::set<std::wstring> waiting;
std::atomic<std::size_t> waiting_count{0};

void set_waiting(const std::wstring &path, bool waits)
{
    const std::lock_guard lock(waiting_mutex);
    if (waits)
        waiting.insert(path);
    else
        waiting.erase(path);
    waiting_count = waiting.size();
}

bool is_waiting(const std::wstring &path)
{
    if (waiting_count == 0)
        return false;
    const std::lock_guard lock(waiting_mutex);
    return waiting.count(path) != 0;
}

// Virus scanners, backup programs and the search index open a new file for a moment.
bool is_held(DWORD error)
{
    return error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED ||
           error == ERROR_LOCK_VIOLATION || error == ERROR_USER_MAPPED_FILE ||
           error == ERROR_DELETE_PENDING;
}

// 75 ms at most: settings are saved on the frame thread.
template <typename Try> DWORD retry(Try attempt)
{
    DWORD error = attempt();
    for (const DWORD pause : {5, 10, 20, 40})
    {
        if (!is_held(error))
            break;
        Sleep(pause);
        error = attempt();
    }
    return error;
}

// Windows' newer way to rename works while other programs read the old file, if they allowed
// that when they opened it (scanners and the search index do).
bool move_over_readers(const std::wstring &from, const std::wstring &to)
{
    const Handle file(CreateFileW(from.c_str(), GENERIC_WRITE | DELETE | SYNCHRONIZE, kShareAll,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
        return false;
    const std::size_t bytes = to.size() * sizeof(wchar_t);
    std::vector<std::uint64_t> memory((sizeof(FILE_RENAME_INFO) + bytes) / 8 + 1);
    auto *info = reinterpret_cast<FILE_RENAME_INFO *>(memory.data());
    info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
    info->FileNameLength = static_cast<DWORD>(bytes);
    std::copy(to.begin(), to.end(), info->FileName);
    if (SetFileInformationByHandle(file.value, FileRenameInfoEx, info,
                                   static_cast<DWORD>(memory.size() * 8)) == 0)
        return false;
    (void)FlushFileBuffers(file.value);
    return true;
}

DWORD move_over(const std::wstring &from, const std::wstring &to)
{
    // FAT and network drives only know the old way.
    if (move_over_readers(from, to))
        return ERROR_SUCCESS;
    return MoveFileExW(from.c_str(), to.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0
               ? ERROR_SUCCESS
               : GetLastError();
}

// Removes a file even while a scanner or search index holds it open with FILE_SHARE_DELETE.
DWORD delete_over_readers(const std::wstring &path)
{
    const Handle file(CreateFileW(path.c_str(), DELETE | SYNCHRONIZE, kShareAll, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
        return GetLastError();
    FILE_DISPOSITION_INFO_EX info{};
    info.Flags = FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS;
    if (SetFileInformationByHandle(file.value, FileDispositionInfoEx, &info, sizeof(info)) != 0)
        return ERROR_SUCCESS;
    return DeleteFileW(path.c_str()) != 0 ? ERROR_SUCCESS : GetLastError();
}

std::string failed(const char *operation, DWORD error)
{
    return std::string(operation) + ": Windows error " + std::to_string(error);
}

DWORD write_all(const std::wstring &path, std::string_view data)
{
    Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                            nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
        return GetLastError();
    while (!data.empty())
    {
        DWORD written = 0;
        const auto part = static_cast<DWORD>(std::min<std::size_t>(data.size(), 1u << 20));
        if (WriteFile(file.value, data.data(), part, &written, nullptr) == 0)
            return GetLastError();
        if (written == 0)
            return ERROR_WRITE_FAULT;
        data.remove_prefix(written);
    }
    if (FlushFileBuffers(file.value) == 0 || !file.close())
        return GetLastError();
    return ERROR_SUCCESS;
}
} // namespace

std::wstring wide(std::string_view text)
{
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0)
        return {};
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string utf8(std::wstring_view text)
{
    const int size =
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0)
        return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size,
                        nullptr, nullptr);
    return out;
}

std::wstring long_path(const std::string &path)
{
    std::wstring name = wide(path);
    if (name.empty() || name.find(L'\0') != std::wstring::npos)
        return {};
    std::replace(name.begin(), name.end(), L'/', L'\\');
    if (name.starts_with(L"\\\\?\\"))
        return name;
    // GetFullPathNameW drops a dot or space at the end of a name, and song folders have those.
    // So it only gets what is rare: "..", doubled slashes, "C:name", other computers.
    const bool drive = name.size() > 2 && name[1] == L':' && name[2] == L'\\';
    const bool relative = name[0] != L'\\' && (name.size() < 2 || name[1] != L':');
    if (relative)
    {
        wchar_t current[MAX_PATH + 1];
        const DWORD length = GetCurrentDirectoryW(MAX_PATH, current);
        if (length > 2 && length < MAX_PATH && current[1] == L':')
            name = std::wstring(current) + (current[length - 1] == L'\\' ? L"" : L"\\") + name;
    }
    for (std::size_t at; (at = name.find(L"\\.\\")) != std::wstring::npos;)
        name.erase(at, 2);
    if ((drive || relative) && (name + L'\\').find(L"\\..\\") == std::wstring::npos &&
        name.find(L"\\\\") == std::wstring::npos && !name.ends_with(L"\\."))
        return L"\\\\?\\" + name;
    const DWORD size = GetFullPathNameW(name.c_str(), 0, nullptr, nullptr);
    if (size == 0)
        return {};
    std::wstring full(size, L'\0');
    full.resize(GetFullPathNameW(name.c_str(), size, full.data(), nullptr));
    if (full.starts_with(L"\\\\"))
        return L"\\\\?\\UNC\\" + full.substr(2);
    return L"\\\\?\\" + full;
}

std::string replace_file(const std::string &path, std::string_view data)
{
    const std::wstring target = long_path(path);
    if (target.empty())
        return "path: not valid";
    const std::wstring temporary = target + L".tmp", waits = target + L".new";
    DWORD error = retry([&] { return write_all(temporary, data); });
    if (error != ERROR_SUCCESS)
    {
        DeleteFileW(temporary.c_str());
        return failed("write", error);
    }
    if (is_waiting(target))
    {
        // Through ".new", so that a crash in between can't bring back what waited there.
        error = move_over(temporary, waits);
        if (error == ERROR_SUCCESS)
        {
            if (move_over(waits, target) == ERROR_SUCCESS)
                set_waiting(target, false);
            return {};
        }
        DeleteFileW(temporary.c_str());
        return failed("replace", error);
    }
    error = retry([&] { return move_over(temporary, target); });
    if (error == ERROR_SUCCESS)
        return {};
    // Somebody keeps the old file open. The new content is safe on the disk: keep it.
    const DWORD attributes = GetFileAttributesW(target.c_str());
    const bool is_file =
        attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    if (is_file && is_held(error) && move_over(temporary, waits) == ERROR_SUCCESS)
    {
        set_waiting(target, true);
        return {};
    }
    DeleteFileW(temporary.c_str());
    return failed("replace", error);
}

bool delete_file(const std::string &path)
{
    const std::wstring target = long_path(path);
    if (target.empty())
        return false;
    set_waiting(target, false);
    (void)retry([&] { return delete_over_readers(target + L".new"); });
    (void)retry([&] { return delete_over_readers(target + L".tmp"); });
    const DWORD error = retry([&] { return delete_over_readers(target); });
    return error == ERROR_SUCCESS || error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

void finish_replacing(const std::string &directory)
{
    const std::wstring folder = long_path(directory);
    if (folder.empty())
        return;
    WIN32_FIND_DATAW found;
    const HANDLE search = FindFirstFileW((folder + L"\\*.new").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
            continue;
        const std::wstring waits = folder + L"\\" + found.cFileName;
        const std::wstring target = waits.substr(0, waits.size() - 4);
        set_waiting(target, retry([&] { return move_over(waits, target); }) != ERROR_SUCCESS);
    } while (FindNextFileW(search, &found) != 0);
    FindClose(search);
}

bool read_file(const std::string &path, std::size_t max_bytes, std::string &data)
{
    std::wstring name = long_path(path);
    if (name.empty())
        return false;
    if (is_waiting(name))
    {
        if (move_over(name + L".new", name) == ERROR_SUCCESS)
            set_waiting(name, false);
        else
            name += L".new";
    }
    HANDLE opened = INVALID_HANDLE_VALUE;
    (void)retry(
        [&]
        {
            opened = CreateFileW(name.c_str(), GENERIC_READ, kShareAll, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (opened != INVALID_HANDLE_VALUE)
                return DWORD{ERROR_SUCCESS};
            const DWORD error = GetLastError();
            // "Access denied" is also the answer for a folder: no use in asking again.
            return error == ERROR_ACCESS_DENIED ? DWORD{ERROR_FILE_NOT_FOUND} : error;
        });
    const Handle file(opened);
    LARGE_INTEGER size{};
    if (!file || GetFileType(file.value) != FILE_TYPE_DISK ||
        GetFileSizeEx(file.value, &size) == 0 ||
        static_cast<std::uint64_t>(size.QuadPart) > max_bytes)
        return false;
    std::string buffer;
    buffer.reserve(static_cast<std::size_t>(size.QuadPart));
    char chunk[16384];
    for (;;)
    {
        DWORD got = 0;
        if (ReadFile(file.value, chunk, sizeof(chunk), &got, nullptr) == 0)
            return false;
        if (got == 0)
            break;
        buffer.append(chunk, got);
        if (buffer.size() > max_bytes) // the file grew while we read it
            return false;
    }
    data = std::move(buffer);
    return true;
}

bool make_directory(const std::string &path)
{
    const std::wstring name = long_path(path);
    if (name.empty())
        return false;
    if (CreateDirectoryW(name.c_str(), nullptr) != 0)
        return true;
    const DWORD attributes = GetFileAttributesW(name.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool make_directories(const std::string &path)
{
    if (make_directory(path))
        return true;
    const std::size_t slash = path.find_last_of("/\\");
    return slash != std::string::npos && slash != 0 && make_directories(path.substr(0, slash)) &&
           make_directory(path);
}
} // namespace hui::windows

// ---------------------------------------------------------------------------------------------
// What src/core/save_file.cpp does with POSIX calls

namespace hui::save
{
std::string write_atomic(const std::string &path, std::string_view data)
{
    return windows::replace_file(path, data);
}

bool read_file(const std::string &path, std::string *data, std::size_t max_bytes)
{
    return windows::read_file(path, max_bytes, *data);
}

bool ensure_directory(const std::string &path)
{
    return windows::make_directory(path);
}
} // namespace hui::save

// ---------------------------------------------------------------------------------------------
// What src/karaoke/file_system.cpp does with POSIX calls

namespace karaoke
{
namespace
{
using hui::windows::long_path;

void fill_info(DWORD attributes, FILETIME time, DWORD size_high, DWORD size_low, FileInfo &info)
{
    info.is_dir = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    info.size = info.is_dir ? 0 : (std::uint64_t{size_high} << 32) | size_low;
    // From steps of 100 ns since 1601 to ns since 1970.
    const std::int64_t ticks =
        static_cast<std::int64_t>((std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime);
    info.mtime_ns = (ticks - 116444736000000000) * 100;
    info.node_id = 0;
}

// Follows links, as stat() does.
bool ask(const std::wstring &path, FileInfo &info)
{
    const HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION found;
    const bool good =
        GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &found) != 0;
    CloseHandle(file);
    if (!good)
        return false;
    fill_info(found.dwFileAttributes, found.ftLastWriteTime, found.nFileSizeHigh,
              found.nFileSizeLow, info);
    std::uint64_t id = (std::uint64_t{found.nFileIndexHigh} << 32) | found.nFileIndexLow;
    id *= 0x9e3779b97f4a7c15ull;
    id ^= found.dwVolumeSerialNumber + 0x632be59bd9b4e019ull + (id << 6) + (id >> 2);
    info.node_id = id == 0 ? 1 : id;
    return true;
}
} // namespace

bool PosixFileSystem::stat(const std::string &path, FileInfo &info)
{
    const std::wstring name = long_path(path);
    return !name.empty() && ask(name, info);
}

bool PosixFileSystem::list_directory(const std::string &path, std::vector<DirEntry> &entries)
{
    entries.clear();
    std::wstring folder = long_path(path);
    if (folder.empty())
        return false;
    if (folder.back() != L'\\')
        folder.push_back(L'\\');
    WIN32_FIND_DATAW found;
    const HANDLE search =
        FindFirstFileExW((folder + L'*').c_str(), FindExInfoBasic, &found, FindExSearchNameMatch,
                         nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (search == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND; // the root of an empty drive
    do
    {
        const std::wstring_view name = found.cFileName;
        if (name == L"." || name == L"..")
            continue;
        DirEntry out;
        out.name = hui::windows::utf8(name);
        if (out.name.empty())
            continue;
        // The listing has all that a scan needs, so charts are not opened one by one. Links
        // must be followed (a dangling one is left out), and a folder's identity ends loops.
        const bool link = (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
                          IsReparseTagNameSurrogate(found.dwReserved0);
        if (link || (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        {
            if (!ask(folder + found.cFileName, out.info))
            {
                if (link)
                    continue;
                // A folder we may not look into: the scan reports it when it can't list it.
                fill_info(found.dwFileAttributes, found.ftLastWriteTime, 0, 0, out.info);
            }
        }
        else
            fill_info(found.dwFileAttributes, found.ftLastWriteTime, found.nFileSizeHigh,
                      found.nFileSizeLow, out.info);
        entries.push_back(std::move(out));
    } while (FindNextFileW(search, &found) != 0);
    const bool complete = GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(search);
    return complete;
}

bool PosixFileSystem::read_file(const std::string &path, std::size_t max_bytes, std::string &data)
{
    data.clear();
    return hui::windows::read_file(path, max_bytes, data);
}

bool PosixFileSystem::remove_file(const std::string &path)
{
    return hui::windows::delete_file(path);
}

bool PosixFileSystem::write_file_atomic(const std::string &path, std::string_view data)
{
    return hui::windows::replace_file(path, data).empty();
}

bool PosixFileSystem::make_directory(const std::string &path)
{
    return hui::windows::make_directory(path);
}
} // namespace karaoke
#endif
