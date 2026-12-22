// GoldenNote - POSIX sockets for src/net/server.cpp, on top of Windows' own.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The functions live in the server's namespace, where its calls find them before Windows'
// functions of the same names. They take and return int and report errors in errno.

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#undef interface

#include <cstddef>
#include <sys/types.h>

#define SHUT_WR SD_SEND
// No signals, and every socket here is non-blocking anyway.
#define MSG_NOSIGNAL 0
#define MSG_DONTWAIT 0

namespace hui::net
{
using nfds_t = unsigned long;
struct pollfd
{
    int fd;
    short events, revents;
};

int socket(int family, int type, int protocol) noexcept;
int setsockopt(int socket, int level, int option, const void *value, socklen_t size) noexcept;
int make_nonblocking(int socket) noexcept;
int bind(int socket, const sockaddr *address, socklen_t size) noexcept;
int listen(int socket, int backlog) noexcept;
int accept(int socket, sockaddr *address, socklen_t *size) noexcept;
int shutdown(int socket, int how) noexcept;
int close(int socket) noexcept;
ssize_t send(int socket, const void *data, std::size_t size, int flags) noexcept;
ssize_t recv(int socket, void *data, std::size_t size, int flags) noexcept;
int poll(pollfd *sockets, nfds_t count, int timeout_ms) noexcept;
} // namespace hui::net
