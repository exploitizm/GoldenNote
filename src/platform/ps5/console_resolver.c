// GoldenNote - Dual-stack name lookup for PS5 libcurl, adapted from console_curl.c.
// Copyright (C) 2026 BlackBearReloaded
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

extern int sceNetPoolCreate(const char *name, int size, int flags);
extern int sceNetPoolDestroy(int pool);
extern int sceNetResolverCreate(const char *name, int pool, int flags);
extern int sceNetResolverStartNtoa(int resolver, const char *hostname, struct in_addr *address,
                                   int timeout_us, int retries, int flags);
extern int sceNetResolverDestroy(int resolver);
extern int sceNetResolverStartNtoa6(int resolver, const char *hostname, struct in6_addr *address,
                                    int timeout_us, int retries, int flags);

void freeaddrinfo(struct addrinfo *entry)
{
    while (entry != NULL)
    {
        struct addrinfo *next = entry->ai_next;
        free(entry);
        entry = next;
    }
}

const char *gai_strerror(int code)
{
    switch (code)
    {
    case 0:
        return "no error";
    case EAI_NONAME:
        return "the name was not found";
    case EAI_FAMILY:
        return "address family not supported";
    case EAI_MEMORY:
        return "out of memory";
    default:
        return "the name lookup failed";
    }
}

struct hostent *gethostbyname(const char *name)
{
    (void)name;
    return NULL; /* libcurl uses getaddrinfo */
}

/* Keep each DNS request independent, including concurrent curl resolver threads.
 * Bound the extra AAAA wait on networks that drop those queries. */
static int lookup(const char *name, int family, void *address)
{
    const int pool = sceNetPoolCreate("console_curl_dns", 16 * 1024, 0);
    if (pool < 0)
        return EAI_MEMORY;
    int result = EAI_FAIL;
    const int resolver = sceNetResolverCreate("console_curl_dns", pool, 0);
    if (resolver >= 0)
    {
        const int code = family == AF_INET6
                             ? sceNetResolverStartNtoa6(resolver, name, address, 1000000, 1, 0)
                             : sceNetResolverStartNtoa(resolver, name, address, 5000000, 2, 0);
        result = code < 0 ? EAI_NONAME : 0;
        (void)sceNetResolverDestroy(resolver);
    }
    (void)sceNetPoolDestroy(pool);
    return result;
}

static int make_entry(const char *node, int family, int numeric, in_port_t port,
                      const struct addrinfo *hints, struct addrinfo **out)
{
    const int v6 = family == AF_INET6;
    const size_t size = v6 ? sizeof(struct sockaddr_in6) : sizeof(struct sockaddr_in);
    struct addrinfo *entry = calloc(1, sizeof(*entry) + size);
    if (!entry)
        return EAI_MEMORY;
    entry->ai_family = family;
    entry->ai_socktype = hints && hints->ai_socktype ? hints->ai_socktype : SOCK_STREAM;
    entry->ai_protocol = hints ? hints->ai_protocol : 0;
    entry->ai_addrlen = size;
    entry->ai_addr = (struct sockaddr *)(entry + 1);
    const int loopback = !node && !(hints && (hints->ai_flags & AI_PASSIVE));
    void *address;
    if (v6)
    {
        struct sockaddr_in6 *in = (struct sockaddr_in6 *)entry->ai_addr;
#ifndef GOLDENNOTE_RESOLVER_HOST_TEST
        in->sin6_len = sizeof(*in);
#endif
        in->sin6_family = family;
        in->sin6_port = port;
        if (loopback)
            in->sin6_addr.s6_addr[15] = 1;
        address = &in->sin6_addr;
    }
    else
    {
        struct sockaddr_in *in = (struct sockaddr_in *)entry->ai_addr;
#ifndef GOLDENNOTE_RESOLVER_HOST_TEST
        in->sin_len = sizeof(*in);
#endif
        in->sin_family = family;
        in->sin_port = port;
        if (loopback)
            in->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address = &in->sin_addr;
    }

    if (node)
    {
        const int error = numeric ? (inet_pton(family, node, address) == 1 ? 0 : EAI_NONAME)
                                  : lookup(node, family, address);
        if (error)
        {
            free(entry);
            return error;
        }
    }
    *out = entry;
    return 0;
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                struct addrinfo **result)
{
    *result = NULL;
    int family = hints ? hints->ai_family : AF_UNSPEC;
    if (family != AF_UNSPEC && family != AF_INET && family != AF_INET6)
        return EAI_FAMILY;

    /* Never send a numeric address to DNS, even for a mismatched family. */
    struct in6_addr literal;
    int numeric = 0;
    if (node)
    {
        if (inet_pton(AF_INET6, node, &literal) == 1)
            numeric = AF_INET6;
        else if (inet_pton(AF_INET, node, &literal) == 1)
            numeric = AF_INET;
        if (numeric)
        {
            if (family != AF_UNSPEC && family != numeric)
                return EAI_NONAME;
            family = numeric;
        }
        else if (hints && (hints->ai_flags & AI_NUMERICHOST))
            return EAI_NONAME;
    }

    const in_port_t port = htons((uint16_t)(service ? atoi(service) : 0));
    if (family != AF_UNSPEC)
        return make_entry(node, family, numeric, port, hints, result);

    /* Let curl handle connection timing. Either family alone is a usable answer. */
    const int v6 = make_entry(node, AF_INET6, 0, port, hints, result);
    struct addrinfo **tail = *result ? &(*result)->ai_next : result;
    const int v4 = make_entry(node, AF_INET, 0, port, hints, tail);
    if (*result)
        return 0;
    return v6 == EAI_MEMORY ? v6 : v4;
}

/* Numeric only: enough for libcurl's record of the connected address. */
#ifdef GOLDENNOTE_RESOLVER_HOST_TEST
typedef socklen_t name_size;
#else
typedef size_t name_size;
#endif
int getnameinfo(const struct sockaddr *address, socklen_t length, char *host, name_size host_size,
                char *service, name_size service_size, int flags)
{
    (void)flags;
    if (!address || length < sizeof(struct sockaddr))
        return EAI_FAMILY;
    const void *ip;
    in_port_t port;
    if (address->sa_family == AF_INET6 && length >= sizeof(struct sockaddr_in6))
    {
        const struct sockaddr_in6 *in = (const struct sockaddr_in6 *)address;
        ip = &in->sin6_addr;
        port = in->sin6_port;
    }
    else if (address->sa_family == AF_INET && length >= sizeof(struct sockaddr_in))
    {
        const struct sockaddr_in *in = (const struct sockaddr_in *)address;
        ip = &in->sin_addr;
        port = in->sin_port;
    }
    else
        return EAI_FAMILY;
    if (host && host_size && !inet_ntop(address->sa_family, ip, host, (socklen_t)host_size))
        return EAI_FAIL;
    if (service && service_size)
        snprintf(service, service_size, "%u", (unsigned)ntohs(port));
    return 0;
}
