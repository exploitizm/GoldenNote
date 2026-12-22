// GoldenNote - Small file-system interface for the song library, with POSIX and in-memory versions.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The library scans folders on the console and on the PC; tests scan an in-memory tree. This
// interface is all the library needs. It deliberately avoids std::filesystem, which nothing in
// the tree uses and which the console's libc++ may not provide. No call throws.

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace karaoke
{

struct FileInfo
{
    bool is_dir = false;
    std::uint64_t size = 0;
    // Modification time in nanoseconds since the epoch (as precise as the file system keeps it).
    std::int64_t mtime_ns = 0;
    // Identifies the directory or file itself (device + inode on POSIX), so a walk can notice
    // that it has been here before through a link. 0 = unknown.
    std::uint64_t node_id = 0;
};

struct DirEntry
{
    std::string name; // the entry's own name, no '/'
    FileInfo info;    // of the target, when the entry is a link
};

class FileSystem
{
  public:
    virtual ~FileSystem() = default;

    // Fills `info` for `path` (following links). False if it does not exist or cannot be read.
    virtual bool stat(const std::string &path, FileInfo &info) = 0;
    // The entries of a directory, without "." and "..", in no particular order.
    virtual bool list_directory(const std::string &path, std::vector<DirEntry> &entries) = 0;
    // Reads a whole file. Fails (and leaves `data` empty) if it is larger than `max_bytes`.
    virtual bool read_file(const std::string &path, std::size_t max_bytes, std::string &data) = 0;
    // Writes a temporary file next to `path`, then renames it over `path`, so a reader sees
    // either the old or the new contents, never a torn file.
    virtual bool write_file_atomic(const std::string &path, std::string_view data) = 0;
    // Optional for read-only hosts. Never remove directories.
    virtual bool remove_file(const std::string &)
    {
        return false;
    }
    // Creates one directory. Succeeds if it already exists.
    virtual bool make_directory(const std::string &path) = 0;
};

// open/opendir/readdir/stat/rename; works on the host and on the console.
class PosixFileSystem final : public FileSystem
{
  public:
    bool stat(const std::string &path, FileInfo &info) override;
    bool list_directory(const std::string &path, std::vector<DirEntry> &entries) override;
    bool read_file(const std::string &path, std::size_t max_bytes, std::string &data) override;
    bool write_file_atomic(const std::string &path, std::string_view data) override;
    bool make_directory(const std::string &path) override;
    bool remove_file(const std::string &path) override;
};

// A tree held in memory, for tests. Paths are absolute, '/'-separated, without a trailing '/'.
// Parent directories are created on demand. Not thread-safe.
class MemoryFileSystem final : public FileSystem
{
  public:
    MemoryFileSystem();

    void add_file(const std::string &path, std::string data, std::int64_t mtime_ns = 1);
    void add_directory(const std::string &path);
    // A directory entry at `path` that shows the directory `target` (a symlink to a folder).
    void add_directory_link(const std::string &path, const std::string &target);
    void set_mtime(const std::string &path, std::int64_t mtime_ns);
    void remove(const std::string &path); // a file, or a directory with everything in it
    bool exists(const std::string &path) const;
    std::string contents(const std::string &path) const;

    // How often read_file() was called, to check that a cached rescan does not parse.
    std::size_t read_count() const
    {
        return reads_;
    }

    bool stat(const std::string &path, FileInfo &info) override;
    bool list_directory(const std::string &path, std::vector<DirEntry> &entries) override;
    bool read_file(const std::string &path, std::size_t max_bytes, std::string &data) override;
    bool write_file_atomic(const std::string &path, std::string_view data) override;
    bool make_directory(const std::string &path) override;
    bool remove_file(const std::string &path) override;

  private:
    struct Node
    {
        bool is_dir = false;
        std::string data;
        std::int64_t mtime_ns = 1;
        std::uint64_t id = 0;
        std::string link; // non-empty: this entry is a link to that directory
    };

    // Follows links in every component; returns the real path or "" if missing.
    std::string resolve(const std::string &path) const;
    void ensure_parents(const std::string &path);

    std::map<std::string, Node> nodes_;
    std::uint64_t next_id_ = 1;
    std::size_t reads_ = 0;
};

// The names in one buffer of raw directory records as the console's kernel returns them
// (FreeBSD 11 layout: u32 inode, u16 record length, u8 type, u8 name length, then the name,
// NUL-terminated), without "." and "..". False if a record is malformed. Exposed for tests.
bool parse_directory_records(std::string_view records, std::vector<std::string> &names);

// "a" + "b" -> "a/b"; tolerates a trailing '/' on `dir` and an empty `name`.
std::string join_path(std::string_view dir, std::string_view name);

} // namespace karaoke
