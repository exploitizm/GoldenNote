// GoldenNote - Exercise the PS5 resolver without network or hardware.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <assert.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <string.h>

static int pools, resolvers, calls4, calls6;

int sceNetPoolCreate(const char *name, int size, int flags)
{
    assert(name && size > 0 && !flags);
    return ++pools;
}

int sceNetPoolDestroy(int pool)
{
    assert(pool == pools);
    return --pools;
}

int sceNetResolverCreate(const char *name, int pool, int flags)
{
    assert(name && pool == pools && !flags);
    return ++resolvers;
}

int sceNetResolverDestroy(int resolver)
{
    assert(resolver == resolvers);
    return --resolvers;
}

int sceNetResolverStartNtoa(int resolver, const char *name, struct in_addr *out, int timeout,
                            int retries, int flags)
{
    assert(resolver == resolvers && timeout > 0 && retries > 0 && !flags);
    ++calls4;
    out->s_addr = htonl(INADDR_LOOPBACK);
    return strcmp(name, "dual.test") && strcmp(name, "v4.test") ? -1 : 0;
}

int sceNetResolverStartNtoa6(int resolver, const char *name, struct in6_addr *out, int timeout,
                             int retries, int flags)
{
    assert(resolver == resolvers && timeout > 0 && retries > 0 && !flags);
    ++calls6;
    *out = in6addr_loopback;
    return strcmp(name, "dual.test") && strcmp(name, "v6.test") ? -1 : 0;
}

static void check(const char *name, int family, int flags, const char *first, const char *second)
{
    struct addrinfo hints = {.ai_family = family, .ai_flags = flags, .ai_protocol = IPPROTO_TCP};
    struct addrinfo *head = NULL;
    const int rc = getaddrinfo(name, "443", &hints, &head);
    assert(!pools && !resolvers);
    if (!first)
    {
        assert(rc != 0 && !head);
        return;
    }
    assert(!rc && head);
    struct addrinfo *it = head;
    for (const char *expected = first; expected; expected = second, second = NULL)
    {
        assert(it && it->ai_protocol == IPPROTO_TCP && it->ai_socktype == SOCK_STREAM);
        assert(it->ai_family == (strchr(expected, ':') ? AF_INET6 : AF_INET));
        char host[INET6_ADDRSTRLEN], port[8];
        assert(getnameinfo(it->ai_addr, it->ai_addrlen, host, sizeof(host), port, sizeof(port),
                           NI_NUMERICHOST | NI_NUMERICSERV) == 0);
        assert(!strcmp(host, expected) && !strcmp(port, "443"));
        assert(getnameinfo(it->ai_addr, 1, host, sizeof(host), NULL, 0, 0) == EAI_FAMILY);
        it = it->ai_next;
    }
    assert(!it);
    freeaddrinfo(head);
}

int main(void)
{
    check("dual.test", AF_UNSPEC, 0, "::1", "127.0.0.1");
    check("v4.test", AF_UNSPEC, 0, "127.0.0.1", NULL);
    check("v6.test", AF_UNSPEC, 0, "::1", NULL);
    check("missing.test", AF_UNSPEC, 0, NULL, NULL);
    check("dual.test", AF_INET, 0, "127.0.0.1", NULL);
    check("dual.test", AF_INET6, 0, "::1", NULL);
    check("dual.test", AF_UNSPEC, AI_NUMERICHOST, NULL, NULL);
    check("::1", AF_INET, 0, NULL, NULL);
    check("::1", AF_UNSPEC, AI_NUMERICHOST, "::1", NULL);
    check("127.0.0.1", AF_UNSPEC, 0, "127.0.0.1", NULL);
    check(NULL, AF_UNSPEC, 0, "::1", "127.0.0.1");
    check(NULL, AF_UNSPEC, AI_PASSIVE, "::", "0.0.0.0");
    assert(calls4 == 5 && calls6 == 5);
    return 0;
}
