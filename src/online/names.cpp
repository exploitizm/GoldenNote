// GoldenNote - Generated singer names from two word lists plus a number (docs/ONLINE.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/names.hpp"

#include <cstdio>
#include <ctime>

namespace hui::online
{

namespace
{

// 128 friendly adjectives. Only ever append new entries at the end (room up to 1024).
constexpr std::array<std::string_view, 128> kFirstWords = {{
    "Amber",   "Apricot", "Arctic",   "Autumn",  "Azure",   "Breezy",  "Bright",  "Brisk",
    "Bronze",  "Calm",    "Cedar",    "Cheer",   "Cinder",  "Citrus",  "Clear",   "Clever",
    "Clover",  "Cobalt",  "Copper",   "Coral",   "Cozy",    "Crisp",   "Crystal", "Dapper",
    "Dawn",    "Dewy",    "Distant",  "Dusk",    "Eager",   "Early",   "Echo",    "Emerald",
    "Evening", "Fabled",  "Fair",     "Festive", "Flint",   "Floral",  "Frost",   "Gentle",
    "Gilded",  "Glacial", "Gleam",    "Golden",  "Grand",   "Harbor",  "Hazel",   "Humble",
    "Indigo",  "Ivory",   "Jade",     "Jazzy",   "Jolly",   "Jovial",  "Kind",    "Lantern",
    "Lively",  "Lofty",   "Lucky",    "Lunar",   "Lyric",   "Maple",   "Meadow",  "Mellow",
    "Melody",  "Merry",   "Midnight", "Mint",    "Misty",   "Modern",  "Morning", "Mossy",
    "Nebula",  "Neon",    "Nimble",   "Noble",   "Nordic",  "Ochre",   "Olive",   "Opal",
    "Orchid",  "Pastel",  "Pebble",   "Perky",   "Pine",    "Placid",  "Playful", "Plum",
    "Polar",   "Polite",  "Prism",    "Quartz",  "Quick",   "Quiet",   "Radiant", "Rainy",
    "Rhythm",  "River",   "Rosy",     "Ruby",    "Rustic",  "Saffron", "Sage",    "Satin",
    "Scarlet", "Serene",  "Silver",   "Sky",     "Solar",   "Sonic",   "Spark",   "Spring",
    "Starry",  "Steady",  "Still",    "Summer",  "Sunny",   "Swift",   "Teal",    "Tempo",
    "Timber",  "Topaz",   "Tropic",   "Velvet",  "Vibrant", "Violet",  "Warm",    "Willow",
}};

// 128 friendly nouns (animals, instruments, nature). Only ever append at the end (room up to 1024).
constexpr std::array<std::string_view, 128> kSecondWords = {{
    "Acorn",   "Albatross", "Alpaca",   "Antelope", "Badger",  "Ballad",  "Banjo",    "Bass",
    "Beacon",  "Bear",      "Beaver",   "Bells",    "Birch",   "Bison",   "Bluejay",  "Breeze",
    "Brook",   "Canyon",    "Cardinal", "Cello",    "Chime",   "Chorus",  "Cloud",    "Comet",
    "Condor",  "Coral",     "Crane",    "Creek",    "Cricket", "Cymbal",  "Deer",     "Dolphin",
    "Dove",    "Drummer",   "Dune",     "Eagle",    "Elk",     "Falcon",  "Fern",     "Fiddle",
    "Finch",   "Firefly",   "Fjord",    "Flamingo", "Flute",   "Forest",  "Fox",      "Gazelle",
    "Gecko",   "Glacier",   "Grove",    "Guitar",   "Gull",    "Harbor",  "Hare",     "Harp",
    "Hawk",    "Hedgehog",  "Heron",    "Hill",     "Hornet",  "Ibex",    "Island",   "Jay",
    "Kestrel", "Koala",     "Lagoon",   "Lark",     "Laurel",  "Lemur",   "Leopard",  "Linden",
    "Linnet",  "Llama",     "Loon",     "Lute",     "Lynx",    "Magpie",  "Mandolin", "Marmot",
    "Marten",  "Meadow",    "Merlin",   "Moon",     "Moose",   "Newt",    "Nightjar", "Oboe",
    "Ocelot",  "Osprey",    "Otter",    "Owl",      "Panda",   "Panther", "Parrot",   "Puffin",
    "Puma",    "Quail",     "Quokka",   "Raccoon",  "Raven",   "Reed",    "Robin",    "Salmon",
    "Sax",     "Seal",      "Sequoia",  "Skylark",  "Sparrow", "Spruce",  "Starling", "Stork",
    "Swallow", "Swan",      "Swift",    "Synth",    "Tamarin", "Tapir",   "Thrush",   "Tiger",
    "Toucan",  "Trumpet",   "Turtle",   "Viola",    "Walrus",  "Warbler", "Wombat",   "Wren",
}};

std::uint64_t next_u64(std::uint64_t *state)
{
    // SplitMix64: fast, deterministic, good bit distribution.
    std::uint64_t z = (*state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

} // namespace

std::size_t first_word_count()
{
    return kFirstWords.size();
}

std::size_t second_word_count()
{
    return kSecondWords.size();
}

std::string_view first_word(int index)
{
    if (index < 0 || static_cast<std::size_t>(index) >= kFirstWords.size())
        return {};
    return kFirstWords[static_cast<std::size_t>(index)];
}

std::string_view second_word(int index)
{
    if (index < 0 || static_cast<std::size_t>(index) >= kSecondWords.size())
        return {};
    return kSecondWords[static_cast<std::size_t>(index)];
}

std::string format_name(const SingerName &name, int fallback_place)
{
    const std::string_view w1 = first_word(name.first);
    const std::string_view w2 = second_word(name.second);
    if (w1.empty() || w2.empty() || name.number < 0 || name.number > kMaxNameNumber)
    {
        const int place = (fallback_place >= 1 && fallback_place <= 4) ? fallback_place : 1;
        return "Singer " + std::to_string(place);
    }
    char num[8];
    std::snprintf(num, sizeof(num), "%d", name.number);
    std::string out;
    out.reserve(w1.size() + 1 + w2.size() + 1 + 2);
    out.append(w1);
    out.push_back(' ');
    out.append(w2);
    out.push_back(' ');
    out.append(num);
    return out;
}

SingerName make_random_name(std::uint64_t *rng_state, const SingerName *avoid)
{
    std::uint64_t local_state = 1;
    std::uint64_t *s = rng_state != nullptr ? rng_state : &local_state;
    for (int tries = 0; tries < 8; ++tries)
    {
        SingerName n;
        n.first = static_cast<int>(next_u64(s) % kFirstWords.size());
        n.second = static_cast<int>(next_u64(s) % kSecondWords.size());
        n.number = static_cast<int>(next_u64(s) % (kMaxNameNumber + 1));
        if (avoid == nullptr || !(n == *avoid))
            return n;
    }
    SingerName n;
    n.first = static_cast<int>((avoid ? avoid->first + 1 : 0) % kFirstWords.size());
    n.second = static_cast<int>((avoid ? avoid->second + 1 : 0) % kSecondWords.size());
    n.number = (avoid ? avoid->number + 1 : 1) % (kMaxNameNumber + 1);
    return n;
}

std::uint64_t seed_name_rng()
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    timespec rt{};
    clock_gettime(CLOCK_REALTIME, &rt);
    std::uint64_t seed = static_cast<std::uint64_t>(ts.tv_nsec) ^
                         (static_cast<std::uint64_t>(ts.tv_sec) << 32) ^
                         static_cast<std::uint64_t>(rt.tv_nsec * 2654435761ull);
    return seed == 0 ? 0x123456789abcdef0ull : seed;
}

} // namespace hui::online
