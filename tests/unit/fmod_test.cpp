// GoldenNote - The console's own fmod() against the PC's, bit by bit.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The console build links src/runtime/fmod.c instead of libm's. Here the same file is
// compiled under another name, and the PC's fmod() says what is right: the function is
// exact, so there is only one correct answer for every pair.

#include <gtest/gtest.h>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <utility>

namespace console
{
#define fmod console_fmod
#include "runtime/fmod.c"
#undef fmod
} // namespace console

namespace
{

constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
constexpr double kSmallest = std::numeric_limits<double>::denorm_min();

std::uint64_t bits_of(double value)
{
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

double from_bits(std::uint64_t bits)
{
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

// Through pointers the compiler can't see through, or it works the answer out itself.
double pc_fmod(double x, double y)
{
    static double (*volatile const function)(double, double) = &std::fmod;
    return function(x, y);
}

double our_fmod(double x, double y)
{
    static double (*volatile const function)(double, double) = &console::console_fmod;
    return function(x, y);
}

::testing::AssertionResult same_as_the_pc(double x, double y)
{
    const std::uint64_t ours = bits_of(our_fmod(x, y));
    const std::uint64_t pc = bits_of(pc_fmod(x, y));
    bool same = ours == pc;
#ifndef __GLIBC__
    // Which NaN it is, the C standard leaves open; on Windows only that it is one counts.
    same = same || (std::isnan(from_bits(ours)) && std::isnan(from_bits(pc)));
#endif
    if (same)
        return ::testing::AssertionSuccess();
    return ::testing::AssertionFailure()
           << std::hex << "fmod(0x" << bits_of(x) << ", 0x" << bits_of(y) << ") gave 0x" << ours
           << ", the PC says 0x" << pc;
}

TEST(ConsoleFmod, AnswersWorkedOutByHand)
{
    const struct
    {
        double x, y, result;
    } cases[] = {
        {5.0, 3.0, 2.0},
        {-5.0, 3.0, -2.0}, // the sign of x, whatever y has
        {5.0, -3.0, 2.0},
        {-5.0, -3.0, -2.0},
        {5.5, 1.25, 0.5},
        {27.0, 12.0, 3.0}, // the way scoring folds octaves
        {1.0, 3.0, 1.0},   // already below y
        {3.0, 3.0, 0.0},
        {-3.0, 3.0, -0.0}, // a zero has the sign of x too
        {0.0, 3.0, 0.0},
        {-0.0, 3.0, -0.0},
        {7.0, kInfinity, 7.0},
        {-7.0, -kInfinity, -7.0},
        {0x1p1000, 3.0, 1.0}, // 2^even = 1 modulo 3
        {0x1p1001, 3.0, 2.0},
        {0x1p1023, 3.0 * 0x1p-977, 0x1p-977}, // a quotient of about 2^2000, exponent even
        {0x1p1023, 3.0 * 0x1p-976, 0x1p-975}, // and odd
        {7 * kSmallest, 4 * kSmallest, 3 * kSmallest},
        {0x1p-1022, 3 * kSmallest, kSmallest},   // 2^52 = 1 modulo 3
        {1.5 * 0x1p-1022, 0x1p-1022, 0x1p-1023}, // normal numbers with a subnormal rest
        {DBL_MAX, kSmallest, 0.0},
        {-DBL_MAX, kSmallest, -0.0},
        {DBL_MAX, DBL_MAX, 0.0},
    };
    for (const auto &one : cases)
    {
        EXPECT_EQ(bits_of(our_fmod(one.x, one.y)), bits_of(one.result))
            << "fmod(" << one.x << ", " << one.y << ")";
        EXPECT_TRUE(same_as_the_pc(one.x, one.y));
    }
    for (const auto &[x, y] : {std::pair{kInfinity, 1.0},
                               {-kInfinity, kInfinity},
                               {1.0, 0.0},
                               {1.0, -0.0},
                               {0.0, 0.0},
                               {kNan, 1.0},
                               {1.0, kNan}})
        EXPECT_TRUE(std::isnan(our_fmod(x, y))) << "fmod(" << x << ", " << y << ")";
}

TEST(ConsoleFmod, EverySpecialNumberWithEveryOther)
{
    const double positive[] = {
        0.0,
        kSmallest,
        3 * kSmallest,
        std::nextafter(DBL_MIN, 0.0), // the largest subnormal number
        DBL_MIN,
        std::nextafter(DBL_MIN, 1.0),
        0.1,
        std::nextafter(1.0, 0.0),
        1.0,
        std::nextafter(1.0, 2.0),
        3.0,
        12.0,
        3600.0,
        0x1p52,
        0x1p53 - 1,
        0x1p53,
        0x1p63,
        std::nextafter(DBL_MAX, 0.0),
        DBL_MAX,
        kInfinity,
        kNan,
        from_bits(0x7ff8000000012345), // NaN that carries a number
        from_bits(0x7ff0000000000001), // signalling NaN
    };
    for (const double x : positive)
    {
        for (const double y : positive)
        {
            EXPECT_TRUE(same_as_the_pc(x, y));
            EXPECT_TRUE(same_as_the_pc(-x, y));
            EXPECT_TRUE(same_as_the_pc(x, -y));
            EXPECT_TRUE(same_as_the_pc(-x, -y));
        }
    }
}

TEST(ConsoleFmod, EveryExponentOfXAndOfY)
{
    // All 2047 exponents of finite numbers on either side (0 is the subnormal ones), each with
    // the whole range of the other's: quotients from below 1 up to 2^2098.
    std::mt19937_64 random(56);
    const std::uint64_t other_bits = ~(std::uint64_t{0x7ff} << 52); // sign and fraction
    for (std::uint64_t exponent = 0; exponent < 2047; ++exponent)
    {
        for (int round = 0; round < 500; ++round)
        {
            const double one = from_bits((random() & other_bits) | (exponent << 52));
            const double other = from_bits((random() & other_bits) | ((random() % 2047) << 52));
            ASSERT_TRUE(same_as_the_pc(one, other));
            ASSERT_TRUE(same_as_the_pc(other, one));
        }
    }
}

TEST(ConsoleFmod, PairsThatRandomNumbersDontMake)
{
    // Few digits (rests of zero, whole quotients), subnormal numbers of every length, and
    // exponents close together, which is what the game and FFmpeg use.
    std::mt19937_64 random(1993);
    const std::uint64_t fraction = (std::uint64_t{1} << 52) - 1;
    for (int round = 0; round < 1000000; ++round)
    {
        const std::uint64_t choice = random();
        const std::uint64_t sparse = random() & random() & random() & random() & fraction;
        const std::uint64_t exponent = 1 + choice % 2046;
        const double x = from_bits(sparse | (exponent << 52) | (choice & (std::uint64_t{1} << 63)));
        const std::uint64_t below = std::min<std::uint64_t>(exponent, (choice >> 20) % 80);
        const double close =
            from_bits((random() & random() & fraction) | ((exponent - below) << 52));
        const double subnormal = from_bits((random() & fraction) >> ((choice >> 30) % 52));
        ASSERT_TRUE(same_as_the_pc(x, close));
        ASSERT_TRUE(same_as_the_pc(x, subnormal));
        ASSERT_TRUE(same_as_the_pc(subnormal, close));
        // A multiple of y, as long as it is exact: the rest is a zero with the sign of x.
        const double y = static_cast<double>(1 + (choice >> 40) % 100000);
        const double multiple = -y * static_cast<double>(1 + random() % 1000000000);
        ASSERT_EQ(bits_of(our_fmod(multiple, y)), bits_of(-0.0)) << multiple << " " << y;
    }
}

TEST(ConsoleFmod, TheLongestDivisionEndsQuickly)
{
    // The largest number by the divisors that take every round. A second is thousands of times
    // more than it needs, also with the sanitizers: this only catches a loop over the quotient.
    const auto start = std::chrono::steady_clock::now();
    for (std::uint64_t divisor = 3; divisor < 2003; divisor += 2)
        ASSERT_TRUE(same_as_the_pc(DBL_MAX, from_bits(divisor)));
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(1));
}

} // namespace
