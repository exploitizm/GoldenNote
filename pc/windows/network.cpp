// GoldenNote - The phone server's sockets, random numbers and home network on Windows.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#if defined(_WIN32)
#include <sys/socket.h>
#include "files.hpp"
#include "network.hpp"
#include "net/address.hpp"
#include <bcrypt.h>
#include <iphlpapi.h>
#include <netioapi.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <vector>

namespace hui::net
{
namespace
{
int to_errno(int error)
{
    switch (error)
    {
    case WSAEWOULDBLOCK:
        return EWOULDBLOCK;
    case WSAEINTR:
        return EINTR;
    case WSAECONNABORTED:
    case WSAECONNRESET: // accept(): the guest left before we looked
        return ECONNABORTED;
    case WSAEMFILE:
        return EMFILE;
    case WSAENOBUFS:
        return ENOBUFS;
    case WSAEADDRINUSE:
        return EADDRINUSE;
    case WSAEADDRNOTAVAIL:
        return EADDRNOTAVAIL;
    case WSAEACCES:
        return EACCES;
    default:
        return error; // Windows' own number says more in the log than a guess
    }
}

template <typename Result> Result checked(Result result)
{
    if (result < 0)
        errno = to_errno(WSAGetLastError());
    return result;
}

// Windows' socket handles are small numbers: the documentation promises 32 bits for handles
// that are shared between 32- and 64-bit programs, and OpenSSL relies on the same.
SOCKET native(int socket)
{
    return static_cast<SOCKET>(socket);
}

bool ready()
{
    static const bool started = []
    {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return started;
}
} // namespace

int socket(int family, int type, int protocol) noexcept
{
    if (!ready())
    {
        errno = ENOSYS;
        return -1;
    }
    const SOCKET made = WSASocketW(family, type, protocol, nullptr, 0,
                                   WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    return checked(made == INVALID_SOCKET ? -1 : static_cast<int>(made));
}

int setsockopt(int socket, int level, int option, const void *value, socklen_t size) noexcept
{
    // On Windows SO_REUSEADDR lets a second program take over a port that is in use; that the
    // port can be opened again soon, which is what the server wants, goes without saying.
    if (level == SOL_SOCKET && option == SO_REUSEADDR)
        option = SO_EXCLUSIVEADDRUSE;
    return checked(
        ::setsockopt(native(socket), level, option, static_cast<const char *>(value), size));
}

int make_nonblocking(int socket) noexcept
{
    u_long on = 1;
    return checked(ioctlsocket(native(socket), FIONBIO, &on));
}

int bind(int socket, const sockaddr *address, socklen_t size) noexcept
{
    return checked(::bind(native(socket), address, size));
}

int listen(int socket, int backlog) noexcept
{
    return checked(::listen(native(socket), backlog));
}

int accept(int socket, sockaddr *address, socklen_t *size) noexcept
{
    const SOCKET guest = ::accept(native(socket), address, size);
    return checked(guest == INVALID_SOCKET ? -1 : static_cast<int>(guest));
}

int shutdown(int socket, int how) noexcept
{
    return checked(::shutdown(native(socket), how));
}

int close(int socket) noexcept
{
    return checked(closesocket(native(socket)));
}

ssize_t send(int socket, const void *data, std::size_t size, int flags) noexcept
{
    return checked(static_cast<ssize_t>(
        ::send(native(socket), static_cast<const char *>(data), static_cast<int>(size), flags)));
}

ssize_t recv(int socket, void *data, std::size_t size, int flags) noexcept
{
    return checked(static_cast<ssize_t>(
        ::recv(native(socket), static_cast<char *>(data), static_cast<int>(size), flags)));
}

int poll(pollfd *sockets, nfds_t count, int timeout_ms) noexcept
{
    // WSAPoll() refuses an empty list.
    if (count == 0)
    {
        Sleep(static_cast<DWORD>(std::max(timeout_ms, 0)));
        return 0;
    }
    constexpr nfds_t kMost = 64;
    WSAPOLLFD list[kMost];
    if (count > kMost)
    {
        errno = EINVAL;
        return -1;
    }
    for (nfds_t i = 0; i < count; ++i)
        list[i] = {native(sockets[i].fd), sockets[i].events, 0};
    const int result = WSAPoll(list, count, timeout_ms);
    for (nfds_t i = 0; i < count; ++i)
        sockets[i].revents = result < 0 ? short{0} : list[i].revents;
    return checked(result);
}

int windows_random(unsigned char *out, std::size_t size) noexcept
{
    return BCryptGenRandom(nullptr, out, static_cast<ULONG>(size),
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0
               ? 0
               : -1;
}

void ask_windows(AddressSearch &search) noexcept
{
    std::vector<unsigned char> memory(16 * 1024);
    const auto list = [&] { return reinterpret_cast<IP_ADAPTER_ADDRESSES *>(memory.data()); };
    ULONG error = ERROR_BUFFER_OVERFLOW;
    for (int tries = 0; tries < 4 && error == ERROR_BUFFER_OVERFLOW; ++tries)
    {
        ULONG size = static_cast<ULONG>(memory.size());
        error = GetAdaptersAddresses(AF_INET,
                                     GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST |
                                         GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                     nullptr, list(), &size);
        if (error == ERROR_BUFFER_OVERFLOW)
            memory.resize(size + 4096);
    }
    if (error != ERROR_SUCCESS)
    {
        search.list_error = error == ERROR_NO_DATA ? 0 : static_cast<int>(error);
        return;
    }

    // The adapter Windows would reach a far address through; it decides between equals.
    DWORD route = 0;
    search.route_error = static_cast<int>(GetBestInterface(htonl(0xc0000201), &route));

    struct Found
    {
        int rank;
        bool routed;
        ULONG metric;
        Interface address;
    };
    std::vector<Found> found;
    for (const auto *adapter = list(); adapter != nullptr; adapter = adapter->Next)
    {
        if (adapter->OperStatus != IfOperStatusUp)
            continue;
        MIB_IF_ROW2 row{};
        row.InterfaceLuid = adapter->Luid;
        windows::Adapter facts;
        facts.type = adapter->IfType;
        facts.hardware =
            GetIfEntry2(&row) == NO_ERROR && row.InterfaceAndOperStatusFlags.HardwareInterface;
        facts.gateway = adapter->FirstGatewayAddress != nullptr;
        facts.hyper_v = std::wstring_view(adapter->Description).starts_with(L"Hyper-V Virtual");
        const int rank = windows::adapter_rank(facts);
        if (rank == windows::kNotHome)
            continue;
        for (const auto *at = adapter->FirstUnicastAddress; at != nullptr; at = at->Next)
        {
            if (at->Address.lpSockaddr->sa_family != AF_INET || at->OnLinkPrefixLength > 32)
                continue;
            sockaddr_in address;
            std::memcpy(&address, at->Address.lpSockaddr, sizeof(address));
            Interface entry;
            entry.address = ntohl(address.sin_addr.s_addr);
            entry.mask = at->OnLinkPrefixLength == 0
                             ? 0
                             : 0xffffffffu << (32 - static_cast<unsigned>(at->OnLinkPrefixLength));
            if (!is_home_address(entry.address))
                continue;
            std::string name = windows::utf8(adapter->FriendlyName);
            std::size_t size = std::min(name.size(), sizeof(entry.name) - 1);
            while (size > 0 && size < name.size() && (name[size] & 0xc0) == 0x80)
                --size; // not in the middle of a letter
            std::memcpy(entry.name, name.data(), size);
            found.push_back({rank, adapter->IfIndex == route, adapter->Ipv4Metric, entry});
        }
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const Found &a, const Found &b)
                     {
                         if (a.rank != b.rank)
                             return a.rank < b.rank;
                         return a.routed != b.routed ? a.routed : a.metric < b.metric;
                     });
    for (const Found &entry : found)
        if (search.count < kMaxInterfaces)
            search.interfaces[search.count++] = entry.address;
    if (search.count > 0)
        search.route_address = search.interfaces[0].address;
}
} // namespace hui::net
#endif
