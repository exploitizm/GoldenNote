// GoldenNote - The song browser's list: query, results, focus, and what to show when empty.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/song_browser_model.hpp"

#include "karaoke/text_fold.hpp"

#include <algorithm>
#include <utility>
#include <numeric>
#include <chrono>

namespace hui::app
{

const char *sort_label(::karaoke::SortOrder sort)
{
    switch (sort)
    {
    case ::karaoke::SortOrder::TitleDesc:
        return "Title Z–A";
    case ::karaoke::SortOrder::ArtistDesc:
        return "Artist Z–A";
    case ::karaoke::SortOrder::Newest:
        return "Newest year";
    case ::karaoke::SortOrder::Shortest:
        return "Shortest";
    case ::karaoke::SortOrder::Longest:
        return "Longest";
    case ::karaoke::SortOrder::Artist:
        return "Artist";
    case ::karaoke::SortOrder::Year:
        return "Year";
    case ::karaoke::SortOrder::RecentlyPlayed:
        return "Recently played";
    case ::karaoke::SortOrder::RecentlyAdded:
        return "Recently added";
    case ::karaoke::SortOrder::Title:
    default:
        return "Title";
    }
}

::karaoke::SortOrder next_sort(::karaoke::SortOrder sort)
{
    switch (sort)
    {
    case ::karaoke::SortOrder::Title:
        return ::karaoke::SortOrder::Artist;
    case ::karaoke::SortOrder::Artist:
        return ::karaoke::SortOrder::Year;
    case ::karaoke::SortOrder::Year:
        return ::karaoke::SortOrder::RecentlyPlayed;
    case ::karaoke::SortOrder::RecentlyPlayed:
        return ::karaoke::SortOrder::RecentlyAdded;
    case ::karaoke::SortOrder::RecentlyAdded:
        return ::karaoke::SortOrder::TitleDesc;
    case ::karaoke::SortOrder::TitleDesc:
        return ::karaoke::SortOrder::ArtistDesc;
    case ::karaoke::SortOrder::ArtistDesc:
        return ::karaoke::SortOrder::Newest;
    case ::karaoke::SortOrder::Newest:
        return ::karaoke::SortOrder::Shortest;
    case ::karaoke::SortOrder::Shortest:
        return ::karaoke::SortOrder::Longest;
    case ::karaoke::SortOrder::Longest:
    default:
        return ::karaoke::SortOrder::Title;
    }
}

std::string language_tag(std::string_view language)
{
    struct Known
    {
        const char *name; // folded
        const char *tag;
    };
    static const Known kKnown[] = {
        {"english", "EN"},   {"german", "DE"},    {"deutsch", "DE"},    {"spanish", "ES"},
        {"espanol", "ES"},   {"french", "FR"},    {"francais", "FR"},   {"italian", "IT"},
        {"polish", "PL"},    {"polski", "PL"},    {"portuguese", "PT"}, {"dutch", "NL"},
        {"swedish", "SV"},   {"japanese", "JA"},  {"korean", "KO"},     {"russian", "RU"},
        {"русский", "RU"},   {"ukrainian", "UK"}, {"українська", "UK"}, {"greek", "EL"},
        {"ελληνικα", "EL"},  {"finnish", "FI"},   {"norwegian", "NO"},  {"danish", "DA"},
        {"czech", "CS"},     {"turkish", "TR"},   {"chinese", "ZH"},    {"croatian", "HR"},
        {"hungarian", "HU"}, {"romanian", "RO"},  {"serbian", "SR"},    {"slovak", "SK"},
    };
    const std::string name = ::karaoke::fold_text(language);
    for (const Known &known : kKnown)
    {
        if (name == known.name)
            return known.tag;
    }
    std::string out;
    for (const char c : language)
    {
        if (out.size() == 2)
            return out;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
            out.push_back(c >= 'a' ? static_cast<char>(c - 'a' + 'A') : c);
    }
    if (!out.empty())
        return out;
    // No ASCII letter: the first two characters as written (the fonts carry Greek and
    // Cyrillic).
    std::size_t end = 0;
    int characters = 0;
    while (end < language.size() && characters < 2)
    {
        ++end;
        while (end < language.size() && (static_cast<unsigned char>(language[end]) & 0xC0) == 0x80)
            ++end;
        ++characters;
    }
    return std::string(language.substr(0, end));
}

std::string cover_url(std::string_view video_id)
{
    if (video_id.empty())
        return {};
    return "https://i.ytimg.com/vi/" + std::string(video_id) + "/hqdefault.jpg";
}

SongBrowserModel::SongBrowserModel(int columns, int page_rows)
    : library_(std::make_shared<const ::karaoke::Library>()),
      rng_(static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count())),
      columns_(columns), page_rows_(page_rows)
{
    refilter({}, 0);
}

void SongBrowserModel::set_library(std::shared_ptr<const ::karaoke::Library> library,
                                   const ::karaoke::PlayedMap *played,
                                   const ::karaoke::Favourites *saved)
{
    const ::karaoke::SongInfo *song = focused();
    const std::string keep = song != nullptr ? song->id : std::string();
    const int position = grid_.focus();
    library_ =
        library != nullptr ? std::move(library) : std::make_shared<const ::karaoke::Library>();
    played_ = played;
    query_.favourites = saved;
    if (!query_.language.empty())
    {
        // Still offered? Then under the new Library's spelling of it.
        const std::string folded = ::karaoke::fold_text(query_.language);
        std::string found;
        for (const ::karaoke::LanguageCount &language : library_->languages())
        {
            if (::karaoke::fold_text(language.name) == folded)
                found = language.name;
        }
        query_.language = std::move(found);
    }
    refilter(keep, position);
}

void SongBrowserModel::played_changed()
{
    if (query_.never || query_.sort == ::karaoke::SortOrder::RecentlyPlayed)
        refilter_keeping_focus();
}

void SongBrowserModel::set_text(std::string text)
{
    if (text == query_.text)
        return;
    query_.text = std::move(text);
    refilter_keeping_focus();
}

int SongBrowserModel::language_songs() const
{
    for (const ::karaoke::LanguageCount &language : library_->languages())
    {
        if (language.name == query_.language)
            return language.songs;
    }
    return 0;
}

void SongBrowserModel::next_language()
{
    const std::vector<::karaoke::LanguageCount> &languages = library_->languages();
    std::string next;
    if (query_.language.empty())
    {
        if (!languages.empty())
            next = languages.front().name;
    }
    else
    {
        const auto it =
            std::find_if(languages.begin(), languages.end(), [&](const ::karaoke::LanguageCount &l)
                         { return l.name == query_.language; });
        if (it != languages.end() && it + 1 != languages.end())
            next = (it + 1)->name;
    }
    set_language(std::move(next));
}

void SongBrowserModel::set_language(std::string language)
{
    query_.language = std::move(language);
    refilter_keeping_focus();
}

void SongBrowserModel::set_duets_only(bool on)
{
    query_.duets_only = on;
    refilter_keeping_focus();
}

void SongBrowserModel::set_sort(::karaoke::SortOrder sort)
{
    query_.sort = sort;
    refilter_keeping_focus();
}

const ::karaoke::SongInfo *SongBrowserModel::focused() const
{
    if (order_.empty())
        return nullptr;
    return &song_at(static_cast<std::size_t>(grid_.focus()));
}

void SongBrowserModel::refilter_keeping_focus()
{
    const ::karaoke::SongInfo *song = focused();
    // A song the new results drop: start at the top again.
    refilter(song != nullptr ? song->id : std::string(), 0);
}

void SongBrowserModel::refilter(const std::string &keep_id, int fallback)
{
    previous_pick_ = -1;
    bag_.clear();
    order_ = library_->query(query_, played_);
    ++revision_;
    grid_.set_layout(static_cast<int>(order_.size()), columns_, page_rows_);
    int focus = std::clamp(fallback, 0, std::max(0, static_cast<int>(order_.size()) - 1));
    if (!keep_id.empty())
    {
        // Ids are unique in a Library; find() gives its index, then its place in order_.
        if (const ::karaoke::SongInfo *song = library_->find(keep_id))
        {
            const std::size_t index = static_cast<std::size_t>(song - library_->songs().data());
            const auto it = std::find(order_.begin(), order_.end(), index);
            if (it != order_.end())
                focus = static_cast<int>(it - order_.begin());
        }
    }
    grid_.set_focus(focus);
}

bool SongBrowserModel::surprise()
{
    if (order_.empty())
        return false;
    if (bag_.empty())
    {
        bag_.resize(order_.size());
        std::iota(bag_.begin(), bag_.end(), 0);
        std::shuffle(bag_.begin(), bag_.end(), rng_);
    }
    if (bag_.back() == grid_.focus() && order_.size() > 1)
    {
        if (bag_.size() == 1)
        {
            bag_.clear();
            return surprise();
        }
        std::swap(bag_.front(), bag_.back());
    }
    // At a shuffle boundary, avoid a two-song ping-pong when a third song is available.
    if (bag_.back() == previous_pick_ && bag_.size() > 2)
    {
        auto it = std::find_if(bag_.begin(), bag_.end(),
                               [&](int i) { return i != grid_.focus() && i != previous_pick_; });
        if (it != bag_.end())
            std::swap(*it, bag_.back());
    }
    previous_pick_ = grid_.focus();
    grid_.set_focus(bag_.back());
    bag_.pop_back();
    return true;
}

BrowserState SongBrowserModel::state(bool loaded, bool scanning) const
{
    if (total() == 0)
        return !loaded || scanning ? BrowserState::looking : BrowserState::empty;
    return order_.empty() ? BrowserState::no_matches : BrowserState::songs;
}

} // namespace hui::app
