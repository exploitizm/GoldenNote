// GoldenNote - Host tests for search/sort text folding.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "karaoke/text_fold.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace
{

using karaoke::fold_text;

TEST(TextFold, LowersAsciiOnly)
{
    EXPECT_EQ(fold_text("Hello World 123 !?"), "hello world 123 !?");
    EXPECT_EQ(fold_text(""), "");
}

TEST(TextFold, StripsLatin1Accents)
{
    EXPECT_EQ(fold_text("Café"), "cafe");
    EXPECT_EQ(fold_text("ÉCOLE"), "ecole");
    EXPECT_EQ(fold_text("Ñandú Ça Ölçü"), "nandu ca olcu");
    EXPECT_EQ(fold_text("ÀÁÂÃÄÅàáâãäå"), "aaaaaaaaaaaa");
    EXPECT_EQ(fold_text("ÌÍÎÏìíîïÒÓÔÕÖØòóôõöøÙÚÛÜùúûüÝýÿ"),
              std::string(8, 'i') + std::string(12, 'o') + std::string(8, 'u') + "yyy");
    EXPECT_EQ(fold_text("Ðð"), "dd");
}

TEST(TextFold, ExpandsLigaturesAndSharpS)
{
    EXPECT_EQ(fold_text("Straße"), "strasse");
    EXPECT_EQ(fold_text("Æsir æon"), "aesir aeon");
    EXPECT_EQ(fold_text("Œuvre cœur"), "oeuvre coeur");
    EXPECT_EQ(fold_text("Þór"), "thor");
    EXPECT_EQ(fold_text("Ĳssel"), "ijssel");
}

TEST(TextFold, StripsLatinExtendedA)
{
    EXPECT_EQ(fold_text("Łódź"), "lodz");
    EXPECT_EQ(fold_text("Žluťoučký kůň"), "zlutoucky kun");
    EXPECT_EQ(fold_text("Ğüneş İstanbul ı"), "gunes istanbul i");
    EXPECT_EQ(fold_text("Đorđe"), "dorde");
    EXPECT_EQ(fold_text("Őrült Ű"), "orult u");
    EXPECT_EQ(fold_text("Ŵŷŀ"), "wyl");
}

TEST(TextFold, FoldsRomanianCommaBelowAndQuotes)
{
    EXPECT_EQ(fold_text("Știință Țară"), "stiinta tara");
    EXPECT_EQ(fold_text("Don’t “stop”"), "don't \"stop\"");
}

TEST(TextFold, KeepsOtherScriptsAndSymbols)
{
    EXPECT_EQ(fold_text("日本語"), "日本語");
    EXPECT_EQ(fold_text("2×3÷1"), "2×3÷1");
    EXPECT_EQ(fold_text("A😀B"), "a😀b");
    // Cyrillic signs, the Cyrillic Supplement and archaic Greek are copied as they are.
    EXPECT_EQ(fold_text("҂҃ԀԁЀ"), "҂҃Ԁԁѐ");
    EXPECT_EQ(fold_text("ϘϙϚ"), "ϘϙϚ");
    // U+03A2 is unassigned (between Ρ and Σ): copied, not turned into a final sigma.
    EXPECT_EQ(fold_text("\xCE\xA2"), "\xCE\xA2");
}

TEST(TextFold, LowersGreek)
{
    EXPECT_EQ(fold_text("ΑΒΓΔΕΖΗΘΙΚΛΜΝΞΟΠΡΣΤΥΦΧΨΩ"), "αβγδεζηθικλμνξοπρστυφχψω");
    EXPECT_EQ(fold_text("αβγδεζηθικλμνξοπρστυφχψω"), "αβγδεζηθικλμνξοπρστυφχψω");
    // Final sigma and the accented vowels.
    EXPECT_EQ(fold_text("ΚΟΣΜΟΣ κόσμος"), "κοσμοσ κοσμοσ");
    EXPECT_EQ(fold_text("άέήίόύώ"), "αεηιουω");
    EXPECT_EQ(fold_text("ΆΈΉΊΌΎΏ"), "αεηιουω");
    EXPECT_EQ(fold_text("ϊϋΐΰΪΫ"), "ιυιυιυ");
    EXPECT_EQ(fold_text("Αγάπη μου"), "αγαπη μου");
    EXPECT_EQ(fold_text("Αγάπη"), fold_text("ΑΓΑΠΗ"));
}

TEST(TextFold, LowersCyrillic)
{
    EXPECT_EQ(fold_text("АБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ"), "абвгдежзийклмнопрстуфхцчшщъыьэюя");
    EXPECT_EQ(fold_text("абвгдежзийклмнопрстуфхцчшщъыьэюя"), "абвгдежзийклмнопрстуфхцчшщъыьэюя");
    // U+0400-U+040F (Ukrainian, Serbian, Macedonian, Belarusian letters among them).
    EXPECT_EQ(fold_text("ЀЂЃЄЅІЇЈЉЊЋЌЍЎЏ"), "ѐђѓєѕіїјљњћќѝўџ");
    // ё folds to е, so "елка" finds "Ёлка".
    EXPECT_EQ(fold_text("Ёлка ёж"), "елка еж");
    EXPECT_EQ(fold_text("Привет, Мир"), "привет, мир");
    EXPECT_EQ(fold_text("Київ"), "київ");
}

TEST(TextFold, LowersExtendedCyrillic)
{
    // Ukrainian Ghe with upturn, so "ґанок" finds "Ґанок".
    EXPECT_EQ(fold_text("Ґґ"), "ґґ");
    EXPECT_EQ(fold_text("Ґанок і Їжак"), fold_text("ґанок І їжак"));
    // Historic letters (U+0460-U+0481), even capitals.
    EXPECT_EQ(fold_text("ѠѢѤѦѨѪѬѮѰѲѴѶѸѺѼѾҀ"), "ѡѣѥѧѩѫѭѯѱѳѵѷѹѻѽѿҁ");
    // U+048A-U+04BF: Kazakh, Tatar, Bashkir, Abkhaz and other letters.
    EXPECT_EQ(fold_text("ҊҌҎҒҔҖҘҚҜҞҠҢҤҦҨҪҬҮҰҲҴҶҸҺҼҾ"), "ҋҍҏғҕҗҙқҝҟҡңҥҧҩҫҭүұҳҵҷҹһҽҿ");
    // U+04C1-U+04CE have their capitals on odd code points; the palochka pairs
    // with U+04CF.
    EXPECT_EQ(fold_text("ӁӃӅӇӉӋӍӀ"), "ӂӄӆӈӊӌӎӏ");
    // U+04D0-U+04FF.
    EXPECT_EQ(fold_text("ӐӒӔӖӘӚӜӞӠӢӤӦӨӪӬӮӰӲӴӶӸӺӼӾ"), "ӑӓӕӗәӛӝӟӡӣӥӧөӫӭӯӱӳӵӷӹӻӽӿ");
    // Small letters and the signs between the blocks stay as they are.
    EXPECT_EQ(fold_text("ґәөүқӏ҂"), "ґәөүқӏ҂");
    EXPECT_EQ(fold_text("Қазақ Әні"), "қазақ әні");
}

TEST(TextFold, KeepsInvalidUtf8BytesUnchanged)
{
    EXPECT_EQ(fold_text(std::string_view("A\xE9\x42", 3)), std::string("a\xE9\x62"));
    // Overlong encoding of '/' and a lone continuation byte: copied byte for byte.
    EXPECT_EQ(fold_text(std::string_view("\xC0\xAF\x80", 3)), std::string("\xC0\xAF\x80"));
    // Truncated three-byte sequence at the end.
    EXPECT_EQ(fold_text(std::string_view("X\xE2\x80", 3)), std::string("x\xE2\x80"));
    // Encoded surrogate.
    EXPECT_EQ(fold_text(std::string_view("\xED\xA0\x80", 3)), std::string("\xED\xA0\x80"));
}

TEST(TextFold, SameKeyForAllSpellings)
{
    EXPECT_EQ(fold_text("BJÖRK"), fold_text("björk"));
    EXPECT_EQ(fold_text("bjork"), fold_text("Björk"));
    EXPECT_LT(fold_text("Émile"), fold_text("Zoe"));
}

TEST(TextFold, SplitsWords)
{
    const std::vector<std::string_view> words = karaoke::split_words("  one\ttwo \n three  ");
    ASSERT_EQ(words.size(), 3u);
    EXPECT_EQ(words[0], "one");
    EXPECT_EQ(words[1], "two");
    EXPECT_EQ(words[2], "three");
    EXPECT_TRUE(karaoke::split_words("   ").empty());
}

} // namespace
