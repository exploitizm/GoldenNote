// GoldenNote - Phone Host: how much one address may ask of the server.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace hui::net
{
// Allows `burst` at once and `per_second` in the long run.
class TokenBucket
{
  public:
    TokenBucket() = default;
    TokenBucket(unsigned per_second, unsigned burst) noexcept
        : per_second_{per_second}, burst_{burst}, tokens_{burst}
    {
    }

    bool take(std::int64_t now_ns) noexcept
    {
        const std::int64_t step_ns = 1'000'000'000 / (per_second_ != 0 ? per_second_ : 1);
        const std::int64_t earned = (now_ns - last_ns_) / step_ns;
        if (earned > 0)
        {
            tokens_ = earned >= static_cast<std::int64_t>(burst_ - tokens_)
                          ? burst_
                          : tokens_ + static_cast<unsigned>(earned);
            last_ns_ = tokens_ == burst_ ? now_ns : last_ns_ + earned * step_ns;
        }
        if (tokens_ == 0)
            return false;
        --tokens_;
        return true;
    }

  private:
    unsigned per_second_ = 1;
    unsigned burst_ = 1;
    unsigned tokens_ = 1;
    std::int64_t last_ns_ = 0;
};

// The last addresses seen. Somebody who changes address all the time is still held by the
// server's limit on new connections; with 40 random bits in the code that is enough.
class Guests
{
  public:
    static constexpr unsigned kWrongCodes = 5;
    static constexpr std::int64_t kWrongCodeNs = 60'000'000'000;

    struct Guest
    {
        std::uint32_t address = 0;
        std::int64_t seen_ns = 0;
        TokenBucket connections{10, 30};
        TokenBucket requests{40, 120};
        unsigned wrong_codes = 0;
        std::int64_t wrong_since_ns = 0;

        // After five wrong codes within a minute no code is looked at until the minute is over.
        [[nodiscard]] bool may_try_code(std::int64_t now_ns) noexcept
        {
            if (now_ns - wrong_since_ns >= kWrongCodeNs)
                wrong_codes = 0;
            return wrong_codes < kWrongCodes;
        }
        void wrong_code(std::int64_t now_ns) noexcept
        {
            if (wrong_codes++ == 0)
                wrong_since_ns = now_ns;
        }
    };

    Guest &get(std::uint32_t address, std::int64_t now_ns) noexcept
    {
        Guest *oldest = &guests_[0];
        for (Guest &guest : guests_)
        {
            if (guest.seen_ns != 0 && guest.address == address)
            {
                guest.seen_ns = now_ns;
                return guest;
            }
            if (guest.seen_ns < oldest->seen_ns)
                oldest = &guest;
        }
        *oldest = {};
        oldest->address = address;
        oldest->seen_ns = now_ns;
        return *oldest;
    }

  private:
    std::array<Guest, 64> guests_{};
};
} // namespace hui::net
