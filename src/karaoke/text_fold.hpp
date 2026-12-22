// GoldenNote - Case and accent folding for song search and sorting.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// fold_text() turns UTF-8 into a key that compares the same for "Café", "CAFE" and "cafe":
//
// - ASCII letters become lower case.
// - Latin-1 Supplement (U+00C0-U+00FF), Latin Extended-A (U+0100-U+017F) and the Romanian
//   S/T with comma below (U+0218-U+021B) lose their accents and case: e.g. é/É -> e,
//   ä -> a, ñ -> n, ç -> c, ø -> o, ł -> l, đ/ð -> d. A few letters become two: ß -> ss,
//   æ -> ae, œ -> oe, þ -> th, ĳ -> ij. (German "ä" folds to "a", not "ae": searching
//   "mueller" does not find "Müller", but "muller" does.)
// - Greek (D-023): capitals become lower case (Α-Ω -> α-ω), final sigma ς becomes σ, and the
//   vowels with tonos or dialytika lose them (ά έ ή ί ό ύ ώ, ϊ ϋ ΐ ΰ and their capitals ->
//   α ε η ι ο υ ω). Other Greek letters (archaic, Coptic, polytonic) are copied unchanged.
// - Cyrillic (D-023): capitals become lower case (А-Я -> а-я, Ѐ-Џ -> ѐ-џ), and ё/Ё become е,
//   as Russian is usually typed. й stays й. In U+0460-U+04FF every capital with a lower-case
//   partner one code point up becomes that letter (Ukrainian Ґ -> ґ, Kazakh Қ -> қ, Ә -> ә,
//   ...), and the palochka Ӏ becomes ӏ. Other Cyrillic is copied.
// - Curly quotes fold to straight ones (’ -> ', “ ” -> ").
// - Every other code point, and any byte that is not valid UTF-8, is copied unchanged.
//
// No locale is consulted, so the result is the same on every machine. Comparing two folded
// strings byte by byte gives a stable, locale-independent order.

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace karaoke
{

std::string fold_text(std::string_view utf8);

// Splits on ASCII white space; empty pieces are dropped.
std::vector<std::string_view> split_words(std::string_view text);

} // namespace karaoke
