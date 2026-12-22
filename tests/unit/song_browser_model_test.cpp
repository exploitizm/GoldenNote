// GoldenNote - Tests: the song browser's list (query, focus across a new Library, states).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_browser_model.hpp"

#include "karaoke/file_system.hpp"
#include "karaoke/library.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace
{

using hui::app::BrowserState;
using hui::app::SongBrowserModel;
using karaoke::SortOrder;

struct Song
{
    std::string folder;
    std::string title;
    std::string artist;
    std::string language;
    int year;
    bool duet;
};

std::string chart_text(const Song &song, int number)
{
    char video[16];
    std::snprintf(video, sizeof(video), "PKmodel%04d", number);
    std::string text = "#TITLE:" + song.title + "\n#ARTIST:" + song.artist +
                       "\n#LANGUAGE:" + song.language + "\n#YEAR:" + std::to_string(song.year) +
                       "\n#BPM:240\n#GAP:0\n#VIDEO:v=" + video + "\n";
    if (song.duet)
        text += "#P1:One\n#P2:Two\nP1\n: 0 4 60 la\n- 6\nP2\n: 8 4 62 la\nE\n";
    else
        text += ": 0 4 60 la\n: 4 4 62 la\nE\n";
    return text;
}

std::shared_ptr<const karaoke::Library> build(const std::vector<Song> &songs)
{
    karaoke::MemoryFileSystem fs;
    fs.add_directory("/songs");
    int number = 0;
    for (const Song &song : songs)
        fs.add_file("/songs/" + song.folder + "/song.txt", chart_text(song, number++));
    std::atomic<bool> cancel{false};
    std::optional<karaoke::Library> library =
        karaoke::scan(fs, {"/songs"}, {}, nullptr, {}, cancel);
    EXPECT_TRUE(library.has_value());
    return std::make_shared<const karaoke::Library>(std::move(*library));
}

const std::vector<Song> kSongs = {
    {"b", "Bravo Night", "Zed Lane", "English", 2001, false},
    {"a", "alpha Song", "Mira Okafor", "German", 1999, false},
    {"c", "Charlie", "able Band", "english", 2010, true},
    {"d", "Delta Dawn", "Mira Okafor", "Spanish", 1985, false},
    {"g", "Αγάπη μου", "Ήλιος", "Greek", 2005, false},
    {"r", "Звезда", "Ночной Город", "Russian", 2015, true},
};

std::vector<std::string> titles(const SongBrowserModel &model)
{
    std::vector<std::string> out;
    for (std::size_t i = 0; i < model.shown(); ++i)
        out.push_back(model.song_at(i).title);
    return out;
}

std::string focused_title(const SongBrowserModel &model)
{
    const karaoke::SongInfo *song = model.focused();
    return song != nullptr ? song->title : std::string();
}

TEST(SongBrowserModel, StartsEmptyAndLooking)
{
    SongBrowserModel model(4, 2);
    EXPECT_EQ(model.total(), 0u);
    EXPECT_EQ(model.shown(), 0u);
    EXPECT_EQ(model.focused(), nullptr);
    EXPECT_EQ(model.state(false, true), BrowserState::looking);
    EXPECT_EQ(model.state(false, false), BrowserState::looking); // nothing delivered yet
    // A delivered Library without songs: empty, unless a scan is still looking.
    EXPECT_EQ(model.state(true, false), BrowserState::empty);
    EXPECT_EQ(model.state(true, true), BrowserState::looking);
}

TEST(SongBrowserModel, SearchesFiltersAndSortsThroughTheLibrary)
{
    SongBrowserModel model(4, 2);
    model.set_library(build(kSongs), nullptr);
    EXPECT_EQ(model.state(true, false), BrowserState::songs);
    EXPECT_EQ(titles(model), (std::vector<std::string>{"alpha Song", "Bravo Night", "Charlie",
                                                       "Delta Dawn", "Αγάπη μου", "Звезда"}));
    model.set_sort(SortOrder::Artist);
    EXPECT_EQ(model.song_at(0).title, "Charlie"); // "able Band"
    model.set_sort(SortOrder::Year);
    EXPECT_EQ(model.song_at(0).title, "Delta Dawn"); // 1985

    // Greek and Cyrillic searches ignore case and accents (D-023).
    model.set_sort(SortOrder::Title);
    model.set_text("ΑΓΑΠΗ");
    EXPECT_EQ(titles(model), (std::vector<std::string>{"Αγάπη μου"}));
    model.set_text("звезда");
    EXPECT_EQ(titles(model), (std::vector<std::string>{"Звезда"}));
    model.set_text("mira");
    EXPECT_EQ(titles(model), (std::vector<std::string>{"alpha Song", "Delta Dawn"}));

    model.set_text("");
    model.set_duets_only(true);
    EXPECT_EQ(titles(model), (std::vector<std::string>{"Charlie", "Звезда"}));
    model.set_duets_only(false);

    // Languages come from the Library, with their counts, "English" once for both spellings.
    const std::vector<karaoke::LanguageCount> &languages = model.library().languages();
    ASSERT_EQ(languages.size(), 5u);
    model.next_language();
    EXPECT_EQ(model.language(), "English");
    EXPECT_EQ(model.language_songs(), 2);
    EXPECT_EQ(titles(model), (std::vector<std::string>{"Bravo Night", "Charlie"}));
    for (std::size_t i = 1; i < languages.size(); ++i)
        model.next_language();
    EXPECT_EQ(model.language(), languages.back().name);
    model.next_language();
    EXPECT_EQ(model.language(), ""); // back to All
    EXPECT_EQ(model.language_songs(), 0);
    EXPECT_EQ(model.shown(), kSongs.size());
}

TEST(SongBrowserModel, NoMatchesState)
{
    SongBrowserModel model(4, 2);
    model.set_library(build(kSongs), nullptr);
    model.set_text("nothing like this");
    EXPECT_EQ(model.shown(), 0u);
    EXPECT_EQ(model.focused(), nullptr);
    EXPECT_EQ(model.state(true, false), BrowserState::no_matches);
    EXPECT_EQ(model.state(true, true), BrowserState::no_matches); // songs exist: not "looking"
    model.set_text("");
    EXPECT_EQ(model.state(true, false), BrowserState::songs);
}

TEST(SongBrowserModel, RecentlyAddedUsesLocalChartTimes)
{
    karaoke::MemoryFileSystem fs;
    fs.add_file("/songs/a.txt", chart_text(kSongs[0], 0), 200);
    fs.add_file("/songs/b.txt", chart_text(kSongs[1], 1), 100);
    std::atomic<bool> cancel{false};
    auto library = karaoke::scan(fs, {"/songs"}, {}, nullptr, {}, cancel);
    ASSERT_TRUE(library);
    SongBrowserModel model(4, 2);
    model.set_library(std::make_shared<const karaoke::Library>(std::move(*library)), nullptr);
    model.set_sort(SortOrder::RecentlyAdded);
    EXPECT_EQ(model.song_at(0).title, kSongs[0].title);
    EXPECT_EQ(model.song_at(1).title, kSongs[1].title);
}

TEST(SongBrowserModel, RecentlyPlayedSortFollowsThePlayedTimes)
{
    SongBrowserModel model(4, 2);
    const std::shared_ptr<const karaoke::Library> library = build(kSongs);
    karaoke::PlayedMap played;
    model.set_library(library, &played);
    model.set_sort(SortOrder::RecentlyPlayed);
    EXPECT_EQ(model.song_at(0).title, "alpha Song"); // nothing played: by title
    played[library->songs()[3].id] = 100;            // "d": Delta Dawn
    played[library->songs()[1].id] = 200;            // "b": Bravo Night
    model.played_changed();
    EXPECT_EQ(model.song_at(0).title, "Bravo Night");
    EXPECT_EQ(model.song_at(1).title, "Delta Dawn");
    EXPECT_EQ(model.song_at(2).title, "alpha Song");
}

TEST(SongBrowserModel, FocusFollowsTheSameSongAcrossANewLibrary)
{
    SongBrowserModel model(4, 2);
    model.set_library(build(kSongs), nullptr);
    model.grid().set_focus(3);
    ASSERT_EQ(focused_title(model), "Delta Dawn");
    model.set_text("a"); // every title or artist with an "a"
    model.set_duets_only(false);
    ASSERT_EQ(focused_title(model), "Delta Dawn");
    const std::string text = model.text();

    // A rescan found songs sorting before it: same song, new position.
    std::vector<Song> more = kSongs;
    more.push_back({"aa", "Aardvark Anthem", "Ana", "English", 2020, false});
    more.push_back({"ab", "Abacus", "Ada", "English", 2021, false});
    const std::uint64_t revision = model.revision();
    model.set_library(build(more), nullptr);
    EXPECT_GT(model.revision(), revision);
    EXPECT_EQ(focused_title(model), "Delta Dawn");
    EXPECT_EQ(model.grid().focus(), 5);
    EXPECT_EQ(model.text(), text); // the search stays
    EXPECT_EQ(model.total(), more.size());
}

TEST(SongBrowserModel, FocusStaysNearWhenTheSongIsGone)
{
    SongBrowserModel model(4, 2);
    model.set_library(build(kSongs), nullptr);
    model.grid().set_focus(2);
    ASSERT_EQ(focused_title(model), "Charlie");
    std::vector<Song> fewer;
    for (const Song &song : kSongs)
        if (song.folder != "c")
            fewer.push_back(song);
    model.set_library(build(fewer), nullptr);
    EXPECT_EQ(model.grid().focus(), 2); // the same place: now the next song
    EXPECT_EQ(focused_title(model), "Delta Dawn");

    // The last song focused, and the list shrinks below it: clamped to the new end.
    model.grid().set_focus(static_cast<int>(model.shown()) - 1);
    model.set_library(build({kSongs[0], kSongs[1]}), nullptr);
    EXPECT_EQ(model.grid().focus(), 1);
    // Everything gone: nothing focused, and the empty state.
    model.set_library(build({}), nullptr);
    EXPECT_EQ(model.focused(), nullptr);
    EXPECT_EQ(model.state(true, false), BrowserState::empty);
}

TEST(SongBrowserModel, FiltersSurviveANewLibrary)
{
    SongBrowserModel model(4, 2);
    model.set_library(build(kSongs), nullptr);
    model.set_language("Greek");
    model.set_duets_only(false);
    model.set_sort(SortOrder::Year);
    ASSERT_EQ(titles(model), (std::vector<std::string>{"Αγάπη μου"}));
    model.set_library(build(kSongs), nullptr);
    EXPECT_EQ(model.language(), "Greek");
    EXPECT_EQ(model.sort(), SortOrder::Year);
    EXPECT_EQ(titles(model), (std::vector<std::string>{"Αγάπη μου"}));
    // The language is gone from the new Library: back to All, not an empty list.
    model.set_library(build({kSongs[0], kSongs[1]}), nullptr);
    EXPECT_EQ(model.language(), "");
    EXPECT_EQ(model.shown(), 2u);
}

TEST(SongBrowserModel, LabelsTagsAndCovers)
{
    using hui::app::next_sort;
    using hui::app::sort_label;
    EXPECT_STREQ(sort_label(SortOrder::Title), "Title");
    EXPECT_STREQ(sort_label(SortOrder::Artist), "Artist");
    EXPECT_STREQ(sort_label(SortOrder::Year), "Year");
    EXPECT_STREQ(sort_label(SortOrder::RecentlyPlayed), "Recently played");
    EXPECT_EQ(next_sort(SortOrder::Title), SortOrder::Artist);
    EXPECT_EQ(next_sort(SortOrder::Artist), SortOrder::Year);
    EXPECT_EQ(next_sort(SortOrder::Year), SortOrder::RecentlyPlayed);
    EXPECT_EQ(next_sort(SortOrder::RecentlyPlayed), SortOrder::RecentlyAdded);
    EXPECT_EQ(next_sort(SortOrder::RecentlyAdded), SortOrder::TitleDesc);
    EXPECT_EQ(next_sort(SortOrder::Longest), SortOrder::Title);
    EXPECT_STREQ(sort_label(SortOrder::RecentlyAdded), "Recently added");

    using hui::app::language_tag;
    EXPECT_EQ(language_tag("English"), "EN");
    EXPECT_EQ(language_tag("german"), "DE");
    EXPECT_EQ(language_tag("Deutsch"), "DE");
    EXPECT_EQ(language_tag("Español"), "ES");
    EXPECT_EQ(language_tag("Greek"), "EL");
    EXPECT_EQ(language_tag("Ελληνικά"), "EL");
    EXPECT_EQ(language_tag("Русский"), "RU");
    EXPECT_EQ(language_tag("Klingon"), "KL");
    EXPECT_EQ(language_tag("Тувинский"), "Ту"); // no ASCII letter: the first two characters
    EXPECT_EQ(language_tag(""), "");

    EXPECT_EQ(hui::app::cover_url("PKfake00001"),
              "https://i.ytimg.com/vi/PKfake00001/hqdefault.jpg");
    EXPECT_EQ(hui::app::cover_url(""), "");
}

// Not a pass/fail check: the time a query takes over 10 000 songs, printed for the report.
TEST(SongBrowserModel, TenThousandSongsQueryTime)
{
    std::vector<Song> songs;
    const char *languages[] = {"English", "German", "Spanish", "French", "Greek", "Russian"};
    for (int i = 0; i < 10000; ++i)
    {
        char folder[32];
        std::snprintf(folder, sizeof(folder), "artist%03d/song%05d", i % 700, i);
        songs.push_back({folder, "Made Up Title " + std::to_string(i * 7919 % 10007),
                         "Band " + std::to_string(i % 700), languages[i % 6], 1960 + i % 60,
                         i % 9 == 0});
    }
    const auto build_start = std::chrono::steady_clock::now();
    const std::shared_ptr<const karaoke::Library> library = build(songs);
    const double build_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - build_start)
            .count();
    ASSERT_EQ(library->songs().size(), 10000u);
    SongBrowserModel model(4, 2);
    const auto time_ms = [](auto &&step)
    {
        const auto start = std::chrono::steady_clock::now();
        step();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    };
    const double swap = time_ms([&] { model.set_library(library, nullptr); });
    const double search = time_ms([&] { model.set_text("title 12"); });
    const double clear = time_ms([&] { model.set_text(""); });
    const double language = time_ms([&] { model.set_language("Greek"); });
    const double duets = time_ms([&] { model.set_duets_only(true); });
    model.set_language("");
    model.set_duets_only(false);
    const double artist = time_ms([&] { model.set_sort(SortOrder::Artist); });
    const double year = time_ms([&] { model.set_sort(SortOrder::Year); });
    std::printf("[ 10k      ] scan %.1f ms; set_library %.2f, search %.2f, clear %.2f, language "
                "%.2f, duets %.2f, sort artist %.2f, sort year %.2f ms (sanitizer build)\n",
                build_ms, swap, search, clear, language, duets, artist, year);
    EXPECT_EQ(model.shown(), 10000u);
}

} // namespace

TEST(SongBrowserModel, Discovery)
{
    SongBrowserModel m(4, 2);
    EXPECT_FALSE(m.surprise());
    karaoke::PlayedMap history;
    m.set_library(build(kSongs), &history);
    karaoke::Favourites saved;
    for (size_t i = 0; i < m.shown(); ++i)
        saved.insert(m.song_at(i).id);
    std::unordered_set<std::string> round;
    for (size_t i = 0; i < m.shown(); ++i)
    {
        auto old = m.focused()->id;
        ASSERT_TRUE(m.surprise());
        EXPECT_NE(m.focused()->id, old);
        EXPECT_TRUE(round.insert(m.focused()->id).second);
    }
    auto old = m.focused()->id;
    m.surprise();
    EXPECT_NE(m.focused()->id, old);
    auto q = m.query();
    q.favourites = &saved;
    q.favourites_only = true;
    q.language = "ENGLISH";
    q.duets_only = true;
    q.year = 2010;
    q.decade = 2010;
    q.never = true;
    m.apply(q);
    ASSERT_EQ(m.shown(), 1u);
    EXPECT_TRUE(m.surprise());
    EXPECT_EQ(focused_title(m), "Charlie");
    history[m.focused()->id] = 5;
    m.played_changed();
    EXPECT_FALSE(m.surprise());
    q = {};
    q.favourites = &saved;
    q.favourites_only = true;
    m.apply(q);
    m.grid().set_focus(5);
    saved.erase(m.focused()->id);
    m.favourites_changed();
    EXPECT_EQ(m.grid().focus(), 4);
    saved.clear();
    m.favourites_changed();
    EXPECT_FALSE(m.focused());
    m.apply({});
    m.set_sort(SortOrder::Newest);
    EXPECT_EQ(m.song_at(0).year, 2015);
    m.set_sort(SortOrder::TitleDesc);
    auto titles_desc = titles(m);
    m.set_sort(SortOrder::Title);
    auto asc = titles(m);
    std::reverse(asc.begin(), asc.end());
    EXPECT_EQ(titles_desc, asc);
    m.set_library(build({kSongs[0]}), nullptr);
    EXPECT_TRUE(m.surprise());
    EXPECT_EQ(focused_title(m), "Bravo Night");
}

TEST(SongBrowserModel, Metadata)
{
    karaoke::MemoryFileSystem fs;
    fs.add_file("/personal/song.txt",
                "#GENRE:Jazz\n#ALLKARAOKE_DURATION:253\n" + chart_text(kSongs[0], 0), 400);
    fs.add_file("/community/song.txt", chart_text(kSongs[0], 0));
    fs.add_file("/community/other.txt", chart_text(kSongs[1], 1), 100);
    std::atomic<bool> cancel{false};
    auto lib = karaoke::scan(fs, {"/personal", "/community"}, {}, nullptr, {}, cancel);
    ASSERT_TRUE(lib);
    lib = karaoke::decode_cache(karaoke::encode_cache(*lib));
    ASSERT_TRUE(lib);
    karaoke::SongQuery q;
    q.community_root = 1;
    q.source = 1;
    q.genre = "Jazz";
    q.duration = 3;
    q.added_since_ns = 300;
    ASSERT_EQ(lib->songs().size(), 2u);
    EXPECT_EQ(lib->query(q).size(), 1u);
    q.source = 2;
    EXPECT_TRUE(lib->query(q).empty());
    q = {};
    q.sort = SortOrder::Shortest;
    EXPECT_EQ(lib->songs()[lib->query(q)[0]].root, 1);
    q.sort = SortOrder::Longest;
    EXPECT_EQ(lib->songs()[lib->query(q)[0]].root, 0);
}
