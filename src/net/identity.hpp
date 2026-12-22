// GoldenNote - Phone Host: the server's key and certificate, and the code in the link.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "net/parse.hpp"

#include <cstddef>
#include <cstdint>
#include <ctime>

typedef struct ssl_ctx_st SSL_CTX;
typedef struct evp_pkey_st EVP_PKEY;

namespace hui::net
{
// What the sources of random numbers answered. Results only: never the numbers.
struct RandomCheck
{
    int kernel_result = -1; // sysctl kern.arandom (console), getrandom (PC)
    int kernel_errno = 0;
    bool kernel_ok = false;
    bool cpu_present = false;
    bool cpu_ok = false;
    int openssl_status = 0; // RAND_status
    bool ok = false;
};
// OpenSSL seeds itself from the kernel; this asks the kernel and the processor once more,
// refuses answers that can't be random (all the same, or the same twice), and stirs both
// into OpenSSL's generator. `ok` needs a seeded OpenSSL and at least one good own source:
// without it there must be no key and no server.
RandomCheck prepare_random() noexcept;

// Letters and digits that can't be taken for one another (no I, O, V or 1), 40 random bits.
constexpr char kCodeLetters[] = "ABCDEFGHJKLMNPQRSTUWXYZ023456789";
static_assert(sizeof(kCodeLetters) == 32 + 1);
bool make_code(char (&code)[kCodeLength + 1]) noexcept;
// Takes the same time whatever differs.
bool same_code(const char (&a)[kCodeLength + 1], const char (&b)[kCodeLength + 1]) noexcept;

// The private key stays inside the EVP_PKEY, in memory; nothing here can write it out.
class Identity
{
  public:
    Identity() = default;
    ~Identity();
    Identity(const Identity &) = delete;
    Identity &operator=(const Identity &) = delete;

    // A new P-256 key. Once per start of the title.
    bool make_key() noexcept;
    // A certificate for this address, signed by its own key, and the TLS settings around
    // it. Browsers remember an accepted warning by certificate, so it is made again only
    // when the address changes.
    bool make_certificate(std::uint32_t address, std::time_t now) noexcept;

    [[nodiscard]] SSL_CTX *context() const noexcept
    {
        return context_;
    }
    // First bytes of the certificate's SHA-256: public (every phone is sent the certificate),
    // and shows in the log that each start made another one.
    [[nodiscard]] std::uint32_t fingerprint() const noexcept
    {
        return fingerprint_;
    }

  private:
    EVP_PKEY *key_ = nullptr;
    SSL_CTX *context_ = nullptr;
    std::uint32_t fingerprint_ = 0;
};

// The oldest OpenSSL error waiting on this thread, as text for the log.
void openssl_error(char *out, std::size_t size) noexcept;
} // namespace hui::net
