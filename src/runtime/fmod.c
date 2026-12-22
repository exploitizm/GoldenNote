// GoldenNote - fmod() for the console, so that the one in libm isn't linked.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// OpenLibm's fmod for this processor is under the old BSD licence with the advertising
// clause, which doesn't fit the GPL. An object file comes before the libraries, so this
// one serves the game and FFmpeg alike; tools/licences.py stops a build that takes the
// other ("refused" in licences/components.json).
//
// Written from what C11 says (7.12.10.1, F.10.7.1): the result is x - n*y for the whole
// number n that gives it the sign of x and a magnitude below that of y, and it is exact.
// A finite double is a whole number times a power of two, so this is a remainder of whole
// numbers and nothing is ever rounded.
//
// tests/unit/fmod_test.cpp compiles this file too, as C++ and under another name.

#include <stdint.h>
#include <string.h>

double fmod(double x, double y);

double fmod(double x, double y)
{
    const uint64_t sign_bit = UINT64_C(1) << 63;
    const uint64_t hidden_bit = UINT64_C(1) << 52; // the leading one a normal number doesn't store
    const uint64_t infinity = UINT64_C(0x7ff) << 52;

    uint64_t x_bits;
    uint64_t y_bits;
    memcpy(&x_bits, &x, sizeof(x_bits));
    memcpy(&y_bits, &y, sizeof(y_bits));
    const uint64_t sign = x_bits & sign_bit;
    x_bits &= ~sign_bit;
    y_bits &= ~sign_bit;

    // Adding a NaN to itself keeps it, and makes a signalling one quiet.
    if (x_bits > infinity)
        return x + x;
    if (y_bits > infinity)
        return y + y;
    // No result exists: NaN, and the "invalid" flag that comes with making one.
    if (x_bits == infinity)
        return x - x;
    if (y_bits == 0)
        return y / y;
    // Without their signs, doubles sort like the whole numbers with the same bits.
    if (x_bits < y_bits)
        return x;

    // x = remainder * 2^(x_exponent - 1075), y = divisor * 2^(exponent - 1075). Subnormal
    // numbers have the exponent of the smallest normal ones and no hidden bit.
    int x_exponent = (int)(x_bits >> 52);
    int exponent = (int)(y_bits >> 52);
    uint64_t remainder = x_bits & (hidden_bit - 1);
    uint64_t divisor = y_bits & (hidden_bit - 1);
    if (x_exponent != 0)
        remainder |= hidden_bit;
    else
        x_exponent = 1;
    if (exponent != 0)
        divisor |= hidden_bit;
    else
        exponent = 1;

    // Long division, 11 binary digits at a time: a remainder is below 2^53, so 11 more still
    // fit into 64 bits. The exponents are at most 2045 apart, which makes 186 rounds.
    remainder %= divisor;
    for (int digits = x_exponent - exponent; digits > 0 && remainder != 0;)
    {
        const int step = digits < 11 ? digits : 11;
        remainder = (remainder << step) % divisor;
        digits -= step;
    }

    uint64_t bits = sign; // a zero keeps the sign of x
    if (remainder != 0)
    {
        // Back into a double: the hidden bit in its place again, as far as the exponent allows.
        int shift = __builtin_clzll(remainder) - 11;
        if (shift > exponent - 1)
            shift = exponent - 1;
        remainder <<= shift;
        exponent -= shift;
        bits |= remainder & (hidden_bit - 1);
        if ((remainder & hidden_bit) != 0)
            bits |= (uint64_t)exponent << 52;
    }
    double result;
    memcpy(&result, &bits, sizeof(result));
    return result;
}
