// GoldenNote - Phone Host: the server's key and certificate, and the code in the link.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "net/identity.hpp"
#include "net/address.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/types.h>

#include <openssl/bn.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#if !defined(_WIN32)
#if defined(__linux__)
#include <sys/random.h>
#elif defined(__PS4__)
#include <fcntl.h>
#include <unistd.h>
#else
#include <sys/sysctl.h>
#endif
#endif

#if defined(__x86_64__)
#include <cpuid.h>
#endif

namespace hui::net
{
#if defined(_WIN32)
int windows_random(unsigned char *out, std::size_t size) noexcept; // pc/windows/network.cpp
#endif

namespace
{
constexpr std::size_t kSample = 32;

#if defined(_WIN32)
int kernel_random(unsigned char *out, std::size_t size) noexcept
{
    return windows_random(out, size);
}
#else
int kernel_random(unsigned char *out, std::size_t size) noexcept
{
#if defined(__linux__)
    return getrandom(out, size, 0) == static_cast<ssize_t>(size) ? 0 : -1;
#elif defined(__PS4__)
    const int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0)
        return -1;
    std::size_t got = 0;
    while (got < size)
    {
        const ssize_t n = read(fd, out + got, size - got);
        if (n <= 0)
            break;
        got += static_cast<std::size_t>(n);
    }
    close(fd);
    return got == size ? 0 : -1;
#else
    // The call OpenSSL's own seeding uses on this system.
    int name[2] = {CTL_KERN, KERN_ARND};
    std::size_t length = size;
    if (sysctl(name, 2, out, &length, nullptr, 0) != 0)
        return -1;
    return length == size ? 0 : -1;
#endif
}
#endif

bool cpu_has_random() noexcept
{
#if defined(__x86_64__)
    unsigned a = 0;
    unsigned b = 0;
    unsigned c = 0;
    unsigned d = 0;
    return __get_cpuid(1, &a, &b, &c, &d) != 0 && (c & bit_RDRND) != 0;
#else
    return false;
#endif
}

bool cpu_random(unsigned char *out, std::size_t size) noexcept
{
#if defined(__x86_64__)
    for (std::size_t at = 0; at < size; at += 8)
    {
        unsigned long long value = 0;
        unsigned char good = 0;
        for (int tries = 0; tries < 16 && good == 0; ++tries)
            __asm__ volatile("rdrand %0; setc %1" : "=r"(value), "=qm"(good) : : "cc");
        if (good == 0)
            return false;
        std::memcpy(out + at, &value, 8);
    }
    return true;
#else
    (void)out;
    (void)size;
    return false;
#endif
}

// Not a test of randomness (none is possible on 64 bytes), but it catches the ways sources
// break: nothing written, all zeros or ones (some processors after sleep), the same again.
bool plausible(const unsigned char *a, const unsigned char *b) noexcept
{
    for (const unsigned char *sample : {a, b})
    {
        bool seen[256] = {};
        unsigned different = 0;
        for (std::size_t i = 0; i < kSample; ++i)
        {
            if (!seen[sample[i]])
                ++different;
            seen[sample[i]] = true;
        }
        if (different < kSample / 2)
            return false;
    }
    return std::memcmp(a, b, kSample) != 0;
}

void stir_in(const unsigned char *a, const unsigned char *b) noexcept
{
    // Counted as 0 bits: it can only add to what OpenSSL collected itself.
    RAND_add(a, kSample, 0);
    RAND_add(b, kSample, 0);
}

bool add_extension(X509 *certificate, X509V3_CTX *context, int kind, const char *value) noexcept
{
    X509_EXTENSION *extension = X509V3_EXT_conf_nid(nullptr, context, kind, value);
    if (extension == nullptr)
        return false;
    const bool added = X509_add_ext(certificate, extension, -1) == 1;
    X509_EXTENSION_free(extension);
    return added;
}

// What Apple asks of every TLS server certificate (support.apple.com/103769): SHA-2, the
// address in the alternative names, server authentication as purpose, a short life.
bool fill_certificate(X509 *certificate, EVP_PKEY *key, std::uint32_t address,
                      std::time_t now) noexcept
{
    constexpr long kBeforeSeconds = 24L * 3600; // the phone's date may lag behind ours
    constexpr int kDays = 7;

    BIGNUM *number = BN_new();
    const bool serial = number != nullptr &&
                        BN_rand(number, 127, BN_RAND_TOP_ONE, BN_RAND_BOTTOM_ANY) == 1 &&
                        BN_to_ASN1_INTEGER(number, X509_get_serialNumber(certificate)) != nullptr;
    BN_free(number);

    char text[16];
    format_address(text, address);
    // A name of our own, copied into the certificate: OpenSSL 4 no longer lets the
    // certificate's be changed in place.
    X509_NAME *name = X509_NAME_new();
    const bool named =
        name != nullptr &&
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                                   reinterpret_cast<const unsigned char *>(text), -1, -1, 0) == 1 &&
        X509_set_subject_name(certificate, name) == 1 &&
        X509_set_issuer_name(certificate, name) == 1;
    X509_NAME_free(name);
    if (!serial || !named || X509_set_version(certificate, X509_VERSION_3) != 1 ||
        X509_time_adj_ex(X509_getm_notBefore(certificate), 0, -kBeforeSeconds, &now) == nullptr ||
        X509_time_adj_ex(X509_getm_notAfter(certificate), kDays, 0, &now) == nullptr ||
        X509_set_pubkey(certificate, key) != 1)
        return false;

    char alternative[32];
    std::snprintf(alternative, sizeof(alternative), "IP:%s", text);
    X509V3_CTX context;
    X509V3_set_ctx_nodb(&context);
    X509V3_set_ctx(&context, certificate, certificate, nullptr, nullptr, 0);
    return add_extension(certificate, &context, NID_basic_constraints, "critical,CA:FALSE") &&
           add_extension(certificate, &context, NID_key_usage, "critical,digitalSignature") &&
           add_extension(certificate, &context, NID_ext_key_usage, "serverAuth") &&
           add_extension(certificate, &context, NID_subject_alt_name, alternative) &&
           add_extension(certificate, &context, NID_subject_key_identifier, "hash") &&
           X509_sign(certificate, key, EVP_sha256()) != 0;
}

// Browsers offer HTTP/2 first; this server speaks only HTTP/1.1.
int choose_protocol(SSL *, const unsigned char **out, unsigned char *out_size,
                    const unsigned char *in, unsigned in_size, void *) noexcept
{
    static constexpr unsigned char kHttp11[] = "\x08http/1.1";
    unsigned char *chosen = nullptr;
    if (SSL_select_next_proto(&chosen, out_size, kHttp11, sizeof(kHttp11) - 1, in, in_size) !=
        OPENSSL_NPN_NEGOTIATED)
        return SSL_TLSEXT_ERR_ALERT_FATAL;
    *out = chosen;
    return SSL_TLSEXT_ERR_OK;
}
} // namespace

RandomCheck prepare_random() noexcept
{
    RandomCheck check;
    // Share the process defaults with curl and the video player.
    if (OPENSSL_init_ssl(0, nullptr) != 1)
        return check;
    unsigned char a[kSample] = {};
    unsigned char b[kSample] = {};
    check.kernel_result = kernel_random(a, kSample);
    if (check.kernel_result == 0)
        check.kernel_result = kernel_random(b, kSample);
    if (check.kernel_result != 0)
        check.kernel_errno = errno;
    check.kernel_ok = check.kernel_result == 0 && plausible(a, b);
    if (check.kernel_ok)
        stir_in(a, b);

    check.cpu_present = cpu_has_random();
    check.cpu_ok =
        check.cpu_present && cpu_random(a, kSample) && cpu_random(b, kSample) && plausible(a, b);
    if (check.cpu_ok)
        stir_in(a, b);

    check.openssl_status = RAND_status();
    const bool generator = check.openssl_status == 1 && RAND_priv_bytes(a, kSample) == 1 &&
                           RAND_priv_bytes(b, kSample) == 1 && plausible(a, b);
    OPENSSL_cleanse(a, sizeof(a));
    OPENSSL_cleanse(b, sizeof(b));
    check.ok = generator && (check.kernel_ok || check.cpu_ok);
    return check;
}

bool make_code(char (&code)[kCodeLength + 1]) noexcept
{
    unsigned char random[kCodeLength];
    if (RAND_bytes(random, sizeof(random)) != 1)
        return false;
    for (std::size_t i = 0; i < kCodeLength; ++i)
        code[i] = kCodeLetters[random[i] & 31];
    code[kCodeLength] = '\0';
    return true;
}

bool same_code(const char (&a)[kCodeLength + 1], const char (&b)[kCodeLength + 1]) noexcept
{
    return CRYPTO_memcmp(a, b, kCodeLength) == 0;
}

Identity::~Identity()
{
    SSL_CTX_free(context_);
    EVP_PKEY_free(key_);
}

bool Identity::make_key() noexcept
{
    ERR_clear_error();
    EVP_PKEY_free(key_);
    key_ = EVP_EC_gen("P-256");
    return key_ != nullptr;
}

bool Identity::make_certificate(std::uint32_t address, std::time_t now) noexcept
{
    ERR_clear_error();
    SSL_CTX_free(context_);
    context_ = nullptr;
    if (key_ == nullptr)
        return false;
    X509 *certificate = X509_new();
    SSL_CTX *context = SSL_CTX_new(TLS_server_method());
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned digest_size = 0;
    const bool good =
        certificate != nullptr && context != nullptr &&
        fill_certificate(certificate, key_, address, now) &&
        X509_digest(certificate, EVP_sha256(), digest, &digest_size) == 1 && digest_size >= 4 &&
        SSL_CTX_set_min_proto_version(context, TLS1_2_VERSION) == 1 &&
        SSL_CTX_set_cipher_list(context, "ECDHE-ECDSA-AES128-GCM-SHA256:"
                                         "ECDHE-ECDSA-AES256-GCM-SHA384:"
                                         "ECDHE-ECDSA-CHACHA20-POLY1305") == 1 &&
        SSL_CTX_set1_groups_list(context, "X25519:P-256") == 1 &&
        SSL_CTX_use_certificate(context, certificate) == 1 &&
        SSL_CTX_use_PrivateKey(context, key_) == 1 && SSL_CTX_check_private_key(context) == 1;
    X509_free(certificate);
    if (!good)
    {
        SSL_CTX_free(context);
        return false;
    }
    fingerprint_ = static_cast<std::uint32_t>(digest[0]) << 24 |
                   static_cast<std::uint32_t>(digest[1]) << 16 |
                   static_cast<std::uint32_t>(digest[2]) << 8 | digest[3];
    // Nothing is kept between connections: no tickets, no session cache.
    SSL_CTX_set_options(context, SSL_OP_NO_TICKET | SSL_OP_NO_RENEGOTIATION |
                                     SSL_OP_NO_COMPRESSION | SSL_OP_IGNORE_UNEXPECTED_EOF);
    SSL_CTX_set_session_cache_mode(context, SSL_SESS_CACHE_OFF);
    (void)SSL_CTX_set_num_tickets(context, 0);
    (void)SSL_CTX_set_mode(context, SSL_MODE_ENABLE_PARTIAL_WRITE |
                                        SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER |
                                        SSL_MODE_RELEASE_BUFFERS);
    SSL_CTX_set_alpn_select_cb(context, choose_protocol, nullptr);
    context_ = context;
    return true;
}

void openssl_error(char *out, std::size_t size) noexcept
{
    const unsigned long code = ERR_get_error();
    if (code == 0)
        std::snprintf(out, size, "no OpenSSL error");
    else
        ERR_error_string_n(code, out, size);
}
} // namespace hui::net
