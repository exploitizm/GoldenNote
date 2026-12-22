// GoldenNote - The song browser's list: query, results, focus, and what to show when empty.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// No drawing and no textures, so the unit tests drive it directly. The search, the language
// and duet filters and the sort all go through ::karaoke::Library::query; this class only
// keeps the player's choices and the focus steady while the results or the Library change.

#pragma once

#include "karaoke/library.hpp"
#include "ui/components/grid_focus.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace hui::app
{

// Compact labels for the browser toolbar.
const char *sort_label(::karaoke::SortOrder sort);
// Cycle through all sort choices.
::karaoke::SortOrder next_sort(::karaoke::SortOrder sort);

// A short tag for a language name ("English" -> "EN", "German" -> "DE", "Ελληνικά" -> "EL");
// unknown names give their first two letters in capitals (the first two characters when
// the name has no ASCII letter). Empty for an empty name.
std::string language_tag(std::string_view language);

// The cover picture for a video: YouTube's own thumbnail. Empty for an empty id.
std::string cover_url(std::string_view video_id);

// What the grid area shows.
enum class BrowserState : std::uint8_t
{
    looking,    // no Library yet (no cache) and the first scan runs
    empty,      // a Library without a single song
    no_matches, // songs, but none fit the search and filters
    songs,
};

class SongBrowserModel
{
  public:
    SongBrowserModel(int columns, int page_rows);

    // Shows another Library. The search text, the duet filter and the sort stay; so does the
    // language while the new Library still has it (else All). The focus stays on the same
    // song (by id) when it is still shown, else on the nearest position. `played` may be
    // null (no song played yet); it is read again by every query and must stay valid.
    void set_library(std::shared_ptr<const ::karaoke::Library> library,
                     const ::karaoke::PlayedMap *played,
                     const ::karaoke::Favourites *saved = nullptr);
    // The played times changed: sorts again when the order depends on them.
    void played_changed();
    const ::karaoke::Library &library() const
    {
        return *library_;
    }
    const std::shared_ptr<const ::karaoke::Library> &library_ptr() const
    {
        return library_;
    }

    // ---- the player's choices; each runs the query again, keeping the focused song ----
    const std::string &text() const
    {
        return query_.text;
    }
    void set_text(std::string text);
    // The language filter: "" for every language, else a name from library().languages().
    const std::string &language() const
    {
        return query_.language;
    }
    // The chosen language's song count (0 for All).
    int language_songs() const;
    // All -> each language of library().languages() in turn -> All.
    void next_language();
    void set_language(std::string language);
    bool duets_only() const
    {
        return query_.duets_only;
    }
    void set_duets_only(bool on);
    ::karaoke::SortOrder sort() const
    {
        return query_.sort;
    }
    void set_sort(::karaoke::SortOrder sort);

    const ::karaoke::SongQuery &query() const
    {
        return query_;
    }
    void apply(::karaoke::SongQuery q)
    {
        query_ = std::move(q);
        refilter_keeping_focus();
    }
    void favourites_changed()
    {
        if (query_.favourites_only)
            refilter(focused() ? focused()->id : std::string(), grid_.focus());
    }
    bool surprise();
    // ---- the results ----
    std::size_t shown() const
    {
        return order_.size();
    }
    std::size_t total() const
    {
        return library_->songs().size();
    }
    // The song at a grid position (0 <= position < shown()).
    const ::karaoke::SongInfo &song_at(std::size_t position) const
    {
        return library_->songs()[order_[position]];
    }
    // The focused song, or nullptr when nothing is shown.
    const ::karaoke::SongInfo *focused() const;
    ui::GridFocus &grid()
    {
        return grid_;
    }
    const ui::GridFocus &grid() const
    {
        return grid_;
    }
    // Grows whenever the order changes (a query, a new Library): tiles drawn for the old
    // order are stale.
    std::uint64_t revision() const
    {
        return revision_;
    }

    // What to show, given whether the owner has delivered a Library yet and is scanning.
    BrowserState state(bool loaded, bool scanning) const;

  private:
    // Runs the query again. The focus goes to `keep_id` when it is shown, else to
    // `fallback` (clamped).
    void refilter(const std::string &keep_id, int fallback);
    void refilter_keeping_focus();

    std::shared_ptr<const ::karaoke::Library> library_;
    const ::karaoke::PlayedMap *played_ = nullptr;
    ::karaoke::SongQuery query_;
    std::vector<std::size_t> order_; // indices into library().songs(), as shown
    ui::GridFocus grid_;
    std::vector<int> bag_;
    int previous_pick_ = -1;
    std::mt19937 rng_;
    int columns_;
    int page_rows_;
    std::uint64_t revision_ = 0;
};

} // namespace hui::app
