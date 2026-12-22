// GoldenNote - Small file-system interface for the song library, with POSIX and in-memory versions.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/file_system.hpp"

#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

#if defined(__PROSPERO__) || defined(__PS4__)
extern "C" int sceKernelGetdents(int fd, char *buffer, int size);
#endif

namespace karaoke
{

std::string join_path(std::string_view dir, std::string_view name)
{
    std::string out(dir);
    while (out.size() > 1 && out.back() == '/')
        out.pop_back();
    if (name.empty())
        return out;
    if (out.empty() || out.back() != '/')
        out.push_back('/');
    out.append(name);
    return out;
}

// ---------------------------------------------------------------------------------------------
// POSIX; pc/windows/files.cpp has the same class for Windows

#if !defined(_WIN32)
namespace
{

bool fill_info(const struct stat &st, FileInfo &info)
{
    info.is_dir = S_ISDIR(st.st_mode);
    info.size = st.st_size > 0 ? static_cast<std::uint64_t>(st.st_size) : 0;
    info.mtime_ns = static_cast<std::int64_t>(st.st_mtim.tv_sec) * 1000000000 +
                    static_cast<std::int64_t>(st.st_mtim.tv_nsec);
    // Mix device and inode into one number; collisions only weaken the loop guard, and the
    // depth limit still ends the walk.
    std::uint64_t id = static_cast<std::uint64_t>(st.st_ino) * 0x9e3779b97f4a7c15ull;
    id ^= static_cast<std::uint64_t>(st.st_dev) + 0x632be59bd9b4e019ull + (id << 6) + (id >> 2);
    info.node_id = id == 0 ? 1 : id;
    return S_ISDIR(st.st_mode) || S_ISREG(st.st_mode);
}

#if defined(__PROSPERO__) || defined(__PS4__)
// /data refuses directory reads smaller than its 64 KiB block. The console libc's readdir()
// uses a small buffer and reports the refusal as the end of the folder, so every folder
// looked empty: the records are read from the kernel instead, with a large enough buffer.
// The PS4 has the same call and the same records, and its readdir() asks for 2 KiB only.
constexpr std::size_t kDirectoryBuffer = 65536;

bool read_names(const std::string &path, std::vector<std::string> &names)
{
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return false;
    std::string buffer(kDirectoryBuffer, '\0'); // on the heap: the scan runs on a small stack
    for (;;)
    {
        const int got = sceKernelGetdents(fd, buffer.data(), static_cast<int>(buffer.size()));
        if (got == 0)
            break;
        if (got < 0 || static_cast<std::size_t>(got) > buffer.size() ||
            !parse_directory_records({buffer.data(), static_cast<std::size_t>(got)}, names))
        {
            ::close(fd);
            errno = EIO;
            return false;
        }
    }
    ::close(fd);
    return true;
}
#else
bool read_names(const std::string &path, std::vector<std::string> &names)
{
    DIR *dir = ::opendir(path.c_str());
    if (dir == nullptr)
        return false;
    errno = 0; // readdir() returns null for the end and for an error: errno tells them apart
    while (const dirent *entry = ::readdir(dir))
    {
        const std::string_view name = entry->d_name;
        if (name != "." && name != "..")
            names.emplace_back(name);
        errno = 0;
    }
    const int error = errno;
    ::closedir(dir);
    errno = error;
    return error == 0;
}
#endif

} // namespace
#endif

bool parse_directory_records(std::string_view records, std::vector<std::string> &names)
{
    constexpr std::size_t kLengthOffset = 4;
    constexpr std::size_t kNameOffset = 8;
    while (!records.empty())
    {
        if (records.size() <= kNameOffset)
            return false;
        std::uint16_t length = 0;
        std::memcpy(&length, records.data() + kLengthOffset, sizeof(length));
        if (length <= kNameOffset || length > records.size())
            return false;
        const std::string_view field = records.substr(kNameOffset, length - kNameOffset);
        records.remove_prefix(length);
        const std::size_t end = field.find('\0');
        if (end == std::string_view::npos)
            return false;
        const std::string_view name = field.substr(0, end);
        if (!name.empty() && name != "." && name != "..")
            names.emplace_back(name);
    }
    return true;
}

#if !defined(_WIN32)
bool PosixFileSystem::stat(const std::string &path, FileInfo &info)
{
    struct stat st
    {
    };
    if (::stat(path.c_str(), &st) != 0)
        return false;
    return fill_info(st, info);
}

bool PosixFileSystem::list_directory(const std::string &path, std::vector<DirEntry> &entries)
{
    entries.clear();
    std::vector<std::string> names;
    if (!read_names(path, names))
        return false;
    for (std::string &name : names)
    {
        DirEntry out;
        struct stat st
        {
        };
        // Dangling links, sockets and the like are left out.
        if (::stat(join_path(path, name).c_str(), &st) != 0 || !fill_info(st, out.info))
            continue;
        out.name = std::move(name);
        entries.push_back(std::move(out));
    }
    return true;
}

bool PosixFileSystem::read_file(const std::string &path, std::size_t max_bytes, std::string &data)
{
    data.clear();
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0)
        return false;
    struct stat st
    {
    };
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        static_cast<std::uint64_t>(st.st_size) > max_bytes)
    {
        ::close(fd);
        return false;
    }
    std::string buffer;
    buffer.reserve(static_cast<std::size_t>(st.st_size));
    char chunk[16384];
    for (;;)
    {
        const ssize_t got = ::read(fd, chunk, sizeof(chunk));
        if (got < 0)
        {
            if (errno == EINTR)
                continue;
            ::close(fd);
            return false;
        }
        if (got == 0)
            break;
        buffer.append(chunk, static_cast<std::size_t>(got));
        if (buffer.size() > max_bytes) // the file grew while we read it
        {
            ::close(fd);
            return false;
        }
    }
    ::close(fd);
    data = std::move(buffer);
    return true;
}

bool PosixFileSystem::remove_file(const std::string &path)
{
    return ::unlink(path.c_str()) == 0;
}

bool PosixFileSystem::write_file_atomic(const std::string &path, std::string_view data)
{
    const std::string temporary = path + ".tmp";
    const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return false;
    std::size_t written = 0;
    while (written < data.size())
    {
        const ssize_t result = ::write(fd, data.data() + written, data.size() - written);
        if (result <= 0)
        {
            if (result < 0 && errno == EINTR)
                continue;
            const int error = result == 0 ? EIO : errno;
            ::close(fd);
            ::unlink(temporary.c_str());
            errno = error;
            return false;
        }
        written += static_cast<std::size_t>(result);
    }
    const int sync = ::fsync(fd);
    const int sync_error = errno;
    const int closed = ::close(fd);
    // Never unlink the last good save to retry a failed replacement.
    if (sync != 0 || closed != 0 || ::rename(temporary.c_str(), path.c_str()) != 0)
    {
        const int error = sync != 0 ? sync_error : errno;
        ::unlink(temporary.c_str());
        errno = error;
        return false;
    }
    return true;
}

bool PosixFileSystem::make_directory(const std::string &path)
{
    if (::mkdir(path.c_str(), 0755) != 0 && errno != EEXIST)
        return false;
    struct stat st
    {
    };
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
#endif

// ---------------------------------------------------------------------------------------------
// In memory

namespace
{

std::string parent_of(const std::string &path)
{
    const std::size_t slash = path.rfind('/');
    if (slash == std::string::npos || slash == 0)
        return "/";
    return path.substr(0, slash);
}

std::string normalise(const std::string &path)
{
    std::string out = path.empty() || path.front() != '/' ? "/" + path : path;
    while (out.size() > 1 && out.back() == '/')
        out.pop_back();
    return out;
}

} // namespace

MemoryFileSystem::MemoryFileSystem()
{
    Node root;
    root.is_dir = true;
    root.id = next_id_++;
    nodes_["/"] = root;
}

void MemoryFileSystem::ensure_parents(const std::string &path)
{
    const std::string parent = parent_of(path);
    if (nodes_.count(parent) != 0)
        return;
    ensure_parents(parent);
    Node dir;
    dir.is_dir = true;
    dir.id = next_id_++;
    nodes_[parent] = dir;
}

void MemoryFileSystem::add_file(const std::string &path, std::string data, std::int64_t mtime_ns)
{
    const std::string key = normalise(path);
    ensure_parents(key);
    Node &node = nodes_[key];
    node.is_dir = false;
    node.data = std::move(data);
    node.mtime_ns = mtime_ns;
    node.link.clear();
    if (node.id == 0)
        node.id = next_id_++;
}

void MemoryFileSystem::add_directory(const std::string &path)
{
    const std::string key = normalise(path);
    ensure_parents(key);
    Node &node = nodes_[key];
    node.is_dir = true;
    if (node.id == 0)
        node.id = next_id_++;
}

void MemoryFileSystem::add_directory_link(const std::string &path, const std::string &target)
{
    const std::string key = normalise(path);
    ensure_parents(key);
    Node &node = nodes_[key];
    node.is_dir = true;
    node.link = normalise(target);
    node.id = next_id_++;
}

void MemoryFileSystem::set_mtime(const std::string &path, std::int64_t mtime_ns)
{
    const auto it = nodes_.find(normalise(path));
    if (it != nodes_.end())
        it->second.mtime_ns = mtime_ns;
}

void MemoryFileSystem::remove(const std::string &path)
{
    const std::string key = normalise(path);
    nodes_.erase(key);
    const std::string prefix = key + "/";
    auto it = nodes_.lower_bound(prefix);
    while (it != nodes_.end() && it->first.compare(0, prefix.size(), prefix) == 0)
        it = nodes_.erase(it);
}

bool MemoryFileSystem::exists(const std::string &path) const
{
    return !resolve(path).empty();
}

std::string MemoryFileSystem::contents(const std::string &path) const
{
    const auto it = nodes_.find(resolve(path));
    return it == nodes_.end() ? std::string() : it->second.data;
}

std::string MemoryFileSystem::resolve(const std::string &path) const
{
    std::string pending = normalise(path);
    for (int hops = 0; hops < 40; ++hops)
    {
        // Walk component by component; restart from a link's target when one is met.
        std::string current = "/";
        std::size_t pos = 1;
        bool restarted = false;
        while (pos <= pending.size())
        {
            std::size_t next = pending.find('/', pos);
            if (next == std::string::npos)
                next = pending.size();
            if (next > pos)
            {
                current = join_path(current, std::string_view(pending).substr(pos, next - pos));
                const auto it = nodes_.find(current);
                if (it == nodes_.end())
                    return {};
                if (!it->second.link.empty())
                {
                    pending = it->second.link + pending.substr(next);
                    restarted = true;
                    break;
                }
            }
            pos = next + 1;
        }
        if (!restarted)
            return current;
    }
    return {};
}

bool MemoryFileSystem::stat(const std::string &path, FileInfo &info)
{
    const auto it = nodes_.find(resolve(path));
    if (it == nodes_.end())
        return false;
    info.is_dir = it->second.is_dir;
    info.size = it->second.data.size();
    info.mtime_ns = it->second.mtime_ns;
    info.node_id = it->second.id;
    return true;
}

bool MemoryFileSystem::list_directory(const std::string &path, std::vector<DirEntry> &entries)
{
    entries.clear();
    const std::string real = resolve(path);
    const auto self = nodes_.find(real);
    if (self == nodes_.end() || !self->second.is_dir)
        return false;
    const std::string prefix = real == "/" ? "/" : real + "/";
    for (auto it = nodes_.lower_bound(prefix);
         it != nodes_.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it)
    {
        const std::string_view name = std::string_view(it->first).substr(prefix.size());
        if (name.empty() || name.find('/') != std::string_view::npos)
            continue;
        DirEntry entry;
        entry.name.assign(name);
        if (!stat(it->first, entry.info))
            continue; // dangling link
        entries.push_back(std::move(entry));
    }
    return true;
}

bool MemoryFileSystem::read_file(const std::string &path, std::size_t max_bytes, std::string &data)
{
    ++reads_;
    data.clear();
    const auto it = nodes_.find(resolve(path));
    if (it == nodes_.end() || it->second.is_dir || it->second.data.size() > max_bytes)
        return false;
    data = it->second.data;
    return true;
}

bool MemoryFileSystem::remove_file(const std::string &path)
{
    const auto it = nodes_.find(normalise(path));
    if (it == nodes_.end() || it->second.is_dir)
        return false;
    nodes_.erase(it);
    return true;
}

bool MemoryFileSystem::write_file_atomic(const std::string &path, std::string_view data)
{
    const std::string key = normalise(path);
    const auto parent = nodes_.find(resolve(parent_of(key)));
    if (parent == nodes_.end() || !parent->second.is_dir)
        return false;
    add_file(key, std::string(data));
    return true;
}

bool MemoryFileSystem::make_directory(const std::string &path)
{
    const std::string key = normalise(path);
    const auto it = nodes_.find(resolve(key));
    if (it != nodes_.end())
        return it->second.is_dir;
    const auto parent = nodes_.find(resolve(parent_of(key)));
    if (parent == nodes_.end() || !parent->second.is_dir)
        return false;
    add_directory(key);
    return true;
}

} // namespace karaoke
