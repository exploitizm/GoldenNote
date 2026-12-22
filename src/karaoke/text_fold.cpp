// GoldenNote - Case and accent folding for song search and sorting.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/text_fold.hpp"

#include <cstddef>
#include <cstdint>

namespace karaoke
{

namespace
{

// Consecutive code points that fold to the same ASCII text.
struct FoldRange
{
    std::uint32_t first;
    std::uint32_t last;
    const char *folded;
};

// Sorted by code point; gaps (× U+00D7, ÷ U+00F7) are copied unchanged.
constexpr FoldRange kRanges[] = {
    // Latin-1 Supplement
    {0x00C0, 0x00C5, "a"},  // À Á Â Ã Ä Å
    {0x00C6, 0x00C6, "ae"}, // Æ
    {0x00C7, 0x00C7, "c"},  // Ç
    {0x00C8, 0x00CB, "e"},  // È É Ê Ë
    {0x00CC, 0x00CF, "i"},  // Ì Í Î Ï
    {0x00D0, 0x00D0, "d"},  // Ð
    {0x00D1, 0x00D1, "n"},  // Ñ
    {0x00D2, 0x00D6, "o"},  // Ò Ó Ô Õ Ö
    {0x00D8, 0x00D8, "o"},  // Ø
    {0x00D9, 0x00DC, "u"},  // Ù Ú Û Ü
    {0x00DD, 0x00DD, "y"},  // Ý
    {0x00DE, 0x00DE, "th"}, // Þ
    {0x00DF, 0x00DF, "ss"}, // ß
    {0x00E0, 0x00E5, "a"},
    {0x00E6, 0x00E6, "ae"},
    {0x00E7, 0x00E7, "c"},
    {0x00E8, 0x00EB, "e"},
    {0x00EC, 0x00EF, "i"},
    {0x00F0, 0x00F0, "d"}, // ð
    {0x00F1, 0x00F1, "n"},
    {0x00F2, 0x00F6, "o"},
    {0x00F8, 0x00F8, "o"},
    {0x00F9, 0x00FC, "u"},
    {0x00FD, 0x00FD, "y"},
    {0x00FE, 0x00FE, "th"},
    {0x00FF, 0x00FF, "y"}, // ÿ
    // Latin Extended-A
    {0x0100, 0x0105, "a"},  // Ā ā Ă ă Ą ą
    {0x0106, 0x010D, "c"},  // Ć ć Ĉ ĉ Ċ ċ Č č
    {0x010E, 0x0111, "d"},  // Ď ď Đ đ
    {0x0112, 0x011B, "e"},  // Ē ē Ĕ ĕ Ė ė Ę ę Ě ě
    {0x011C, 0x0123, "g"},  // Ĝ ĝ Ğ ğ Ġ ġ Ģ ģ
    {0x0124, 0x0127, "h"},  // Ĥ ĥ Ħ ħ
    {0x0128, 0x0131, "i"},  // Ĩ ĩ Ī ī Ĭ ĭ Į į İ ı
    {0x0132, 0x0133, "ij"}, // Ĳ ĳ
    {0x0134, 0x0135, "j"},  // Ĵ ĵ
    {0x0136, 0x0138, "k"},  // Ķ ķ ĸ
    {0x0139, 0x0142, "l"},  // Ĺ ĺ Ļ ļ Ľ ľ Ŀ ŀ Ł ł
    {0x0143, 0x014B, "n"},  // Ń ń Ņ ņ Ň ň ŉ Ŋ ŋ
    {0x014C, 0x0151, "o"},  // Ō ō Ŏ ŏ Ő ő
    {0x0152, 0x0153, "oe"}, // Œ œ
    {0x0154, 0x0159, "r"},  // Ŕ ŕ Ŗ ŗ Ř ř
    {0x015A, 0x0161, "s"},  // Ś ś Ŝ ŝ Ş ş Š š
    {0x0162, 0x0167, "t"},  // Ţ ţ Ť ť Ŧ ŧ
    {0x0168, 0x0173, "u"},  // Ũ ũ Ū ū Ŭ ŭ Ů ů Ű ű Ų ų
    {0x0174, 0x0175, "w"},  // Ŵ ŵ
    {0x0176, 0x0178, "y"},  // Ŷ ŷ Ÿ
    {0x0179, 0x017E, "z"},  // Ź ź Ż ż Ž ž
    {0x017F, 0x017F, "s"},  // ſ
    // Latin Extended-B: Romanian comma-below letters
    {0x0218, 0x0219, "s"}, // Ș ș
    {0x021A, 0x021B, "t"}, // Ț ț
    // General Punctuation: typographic quotes
    {0x2018, 0x2019, "'"},
    {0x201C, 0x201D, "\""},
};

const char *fold_code_point(std::uint32_t cp)
{
    std::size_t lo = 0;
    std::size_t hi = sizeof(kRanges) / sizeof(kRanges[0]);
    while (lo < hi)
    {
        const std::size_t mid = (lo + hi) / 2;
        if (cp < kRanges[mid].first)
            hi = mid;
        else if (cp > kRanges[mid].last)
            lo = mid + 1;
        else
            return kRanges[mid].folded;
    }
    return nullptr;
}

// Greek and Cyrillic: lower case, and Greek loses its accents (tonos, dialytika). Returns the
// folded code point, or 0 when `cp` is not one of these letters (it is then copied as it is).
std::uint32_t fold_greek_cyrillic(std::uint32_t cp)
{
    // Greek with tonos or dialytika -> the plain lower-case letter.
    struct Pair
    {
        std::uint32_t from;
        std::uint32_t to;
    };
    static constexpr Pair kGreekAccented[] = {
        {0x0386, 0x03B1}, // Ά -> α
        {0x0388, 0x03B5}, // Έ -> ε
        {0x0389, 0x03B7}, // Ή -> η
        {0x038A, 0x03B9}, // Ί -> ι
        {0x038C, 0x03BF}, // Ό -> ο
        {0x038E, 0x03C5}, // Ύ -> υ
        {0x038F, 0x03C9}, // Ώ -> ω
        {0x0390, 0x03B9}, // ΐ -> ι
        {0x03AA, 0x03B9}, // Ϊ -> ι
        {0x03AB, 0x03C5}, // Ϋ -> υ
        {0x03AC, 0x03B1}, // ά -> α
        {0x03AD, 0x03B5}, // έ -> ε
        {0x03AE, 0x03B7}, // ή -> η
        {0x03AF, 0x03B9}, // ί -> ι
        {0x03B0, 0x03C5}, // ΰ -> υ
        {0x03C2, 0x03C3}, // final ς -> σ
        {0x03CA, 0x03B9}, // ϊ -> ι
        {0x03CB, 0x03C5}, // ϋ -> υ
        {0x03CC, 0x03BF}, // ό -> ο
        {0x03CD, 0x03C5}, // ύ -> υ
        {0x03CE, 0x03C9}, // ώ -> ω
    };
    if (cp >= 0x0391 && cp <= 0x03A9 && cp != 0x03A2) // Α..Ω (U+03A2 is unassigned)
        return cp + 0x20;
    for (const Pair &pair : kGreekAccented)
    {
        if (pair.from == cp)
            return pair.to;
    }
    if (cp == 0x0401 || cp == 0x0451) // Ё ё -> е
        return 0x0435;
    if (cp >= 0x0400 && cp <= 0x040F) // Ѐ..Џ -> ѐ..џ
        return cp + 0x50;
    if (cp >= 0x0410 && cp <= 0x042F) // А..Я -> а..я
        return cp + 0x20;
    // U+0460-U+04FF: capitals with the small letter one code point up
    // (Ґ -> ґ, Ғ -> ғ, Қ -> қ, Ң -> ң, Ү -> ү, Һ -> һ, Ә -> ә, Ө -> ө, ...). The
    // capitals sit on even code points except in U+04C1-U+04CE; U+0482-U+0489
    // are signs, and the palochka Ӏ pairs with ӏ at U+04CF.
    if (cp == 0x04C0)
        return 0x04CF;
    const bool odd_capitals = cp >= 0x04C1 && cp <= 0x04CE;
    const bool even_capitals = (cp >= 0x0460 && cp <= 0x0481) || (cp >= 0x048A && cp <= 0x04BF) ||
                               (cp >= 0x04D0 && cp <= 0x04FF);
    if ((odd_capitals && cp % 2 == 1) || (even_capitals && cp % 2 == 0))
        return cp + 1;
    return 0;
}

// Appends a code point below U+0800 (all fold_greek_cyrillic returns) as two UTF-8 bytes.
void append_two_byte(std::string &out, std::uint32_t cp)
{
    out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
}

// Decodes one UTF-8 sequence at `pos`. Returns its length, or 0 if the bytes there are not a
// valid, shortest-form sequence.
std::size_t decode_utf8(std::string_view text, std::size_t pos, std::uint32_t &cp)
{
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[pos + i]); };
    const unsigned char lead = byte(0);
    std::size_t length = 0;
    if (lead >= 0xC2 && lead <= 0xDF)
    {
        length = 2;
        cp = lead & 0x1Fu;
    }
    else if (lead >= 0xE0 && lead <= 0xEF)
    {
        length = 3;
        cp = lead & 0x0Fu;
    }
    else if (lead >= 0xF0 && lead <= 0xF4)
    {
        length = 4;
        cp = lead & 0x07u;
    }
    else
        return 0;
    if (pos + length > text.size())
        return 0;
    for (std::size_t i = 1; i < length; ++i)
    {
        if ((byte(i) & 0xC0u) != 0x80u)
            return 0;
        cp = (cp << 6) | (byte(i) & 0x3Fu);
    }
    if ((length == 3 && cp < 0x800) || (length == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
        (cp >= 0xD800 && cp <= 0xDFFF))
        return 0;
    return length;
}

} // namespace

std::string fold_text(std::string_view utf8)
{
    std::string out;
    out.reserve(utf8.size());
    std::size_t pos = 0;
    while (pos < utf8.size())
    {
        const unsigned char c = static_cast<unsigned char>(utf8[pos]);
        if (c < 0x80)
        {
            out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a')
                                               : static_cast<char>(c));
            ++pos;
            continue;
        }
        std::uint32_t cp = 0;
        const std::size_t length = decode_utf8(utf8, pos, cp);
        if (length == 0)
        {
            out.push_back(static_cast<char>(c)); // not UTF-8: keep the byte
            ++pos;
            continue;
        }
        if (const char *folded = fold_code_point(cp))
            out.append(folded);
        else if (const std::uint32_t lower = fold_greek_cyrillic(cp); lower != 0)
            append_two_byte(out, lower);
        else
            out.append(utf8.substr(pos, length));
        pos += length;
    }
    return out;
}

std::vector<std::string_view> split_words(std::string_view text)
{
    std::vector<std::string_view> words;
    std::size_t pos = 0;
    const auto is_space = [](char c)
    { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; };
    while (pos < text.size())
    {
        while (pos < text.size() && is_space(text[pos]))
            ++pos;
        const std::size_t start = pos;
        while (pos < text.size() && !is_space(text[pos]))
            ++pos;
        if (pos > start)
            words.push_back(text.substr(start, pos - start));
    }
    return words;
}

} // namespace karaoke
