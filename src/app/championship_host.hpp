// GoldenNote - Championship host coordinator (links Session, Party, Game Host, Songs & Phones).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/championship.hpp"
#include "app/championship_store.hpp"
#include "app/game_host.hpp"
#include "karaoke/library.hpp"

namespace hui::app::party
{
struct State;
}

namespace hui::app::champ
{

enum class Page
{
    hub = 0, // Championship selection cards (Cup, League, Decathlon, World Tour, Custom, Resume)
    setup,   // Format options & difficulty
    registration,  // Participant selection
    teams,         // Team assignment
    preview,       // Event schedule / bracket preview
    bracket,       // GoldenNote Cup bracket view (scrollable/paged for 16 players)
    standings,     // League / Decathlon standings table with movement indicators
    tour_map,      // World Tour 5-venue map
    venue_intro,   // World Tour venue introduction
    round_intro,   // Round / match introduction & next singer
    round_results, // Round results & rank changes
    tiebreak,      // Tiebreak announcement
    finale_intro,  // Grand Final / Finale introduction & contenders
    podium,        // Champion reveal, podium & awards
    summary,       // Complete event summary & rematch/new/return options
    recovery,      // Interrupted championship recovery
    custom_editor, // Custom championship round editor
    saved_presets, // Saved custom championship presets manager
};

struct Draft
{
    Config config;
    vector<Id> ids;
    vector<int> teams;
    int selected_round = 0;

    void toggle(Id id);
    void move_team(Id id);
};

enum class PostSongRoute
{
    results = 0,       // ordinary karaoke results screen
    party,             // party dashboard (party queue song)
    games_next_act,    // kGamesScreen (more acts remain / handover / intro)
    games_interrupted, // kGamesScreen (interrupted act -> recovery)
    games_results,     // kGamesScreen (standalone party game results / finished)
    championship,      // kChampionshipScreen (championship round/performance settled & ingested)
};

enum class ResumeTarget
{
    none = 0,          // Blocked (invalid ownership, standalone conflict, missing media, etc.)
    championship_page, // Open/stay on kChampionshipScreen at championship_page
    games_screen,      // Open kGamesScreen at games_page (song, handover intro, or act retry)
};

struct ResumeDecision
{
    ResumeTarget target = ResumeTarget::none;
    Page championship_page = Page::hub;
    game::Page games_page = game::Page::hub;
    bool settled_pending_result = false;
    bool dirty = false;
    string message;
};

class Host
{
  public:
    Page page = Page::hub;
    Draft draft;
    PresetStore presets;
    bool picking_song = false;
    string picked_song;
    int last_ingested_round_id = -1;

    // True iff `s.game` is explicitly owned by the active championship.
    static bool owns_game(const party::State &s);

    // Populate draft participants from current party.
    void suggest(const party::State &s);

    // Start a new championship in party::State.
    bool begin(party::State &s, int available_mics, std::uint64_t seed);

    // Cleanly finalize and release a championship-owned game session without touching standalone
    // party games. Preserves completed game results and cooperative summary state for display.
    void release_owned_game(party::State &s, game::Host &games, bool clear_modifiers = true);

    // Prepare the underlying game::Host for the active championship round or cup match.
    bool launch_active_round(party::State &s, game::Host &games, int available_mics);

    // Select an eligible song automatically according to s.championship.config.song_policy,
    // respecting played_songs, duet needs, duration, and balance metadata.
    string pick_song_for_policy(party::State &s, const ::karaoke::Library &library,
                                const ::karaoke::Favourites &hearts) const;

    string choose_for_policy(party::State &s, game::Host &games, const ::karaoke::Library &library,
                             const ::karaoke::Favourites &hearts,
                             const game::Host::Read &read) const;

    // Ingest completed results from a championship-owned s.game / s.coop idempotently and release
    // the owned game session cleanly.
    bool ingest_game_result(party::State &s, game::Host &games, int duration_s);
    bool ingest_game_result(party::State &s, int duration_s);

    // Centralized post-song completion routing shared by KaraokeScreen and automated tests.
    PostSongRoute on_song_finished(party::State &s, game::Host &games, bool online_mode,
                                   bool gaming, bool party_song, int duration_s);

    // Centralized resume decision used by the UI and cold-restart recovery flows.
    // Reopens the active championship-owned game (song/handover/retry), settles a pending
    // unapplied result once, or restores the appropriate championship screen without ever
    // clobbering a standalone party game, replaying an applied result, or auto-starting singing.
    ResumeDecision resume_session(party::State &s, game::Host &games, int available_mics,
                                  const ::karaoke::Library *library = nullptr);

    // Record completed championship into s.championship_history (once per championship).
    void record_history(party::State &s);

    // Sync participant departures with the active championship.
    bool sync_departures(party::State &s);

    // Bounded phone companion JSON for the active/completed championship (stable participant ID).
    string phone_json(const party::State &s, Id me) const;

    // Map championship stage to the appropriate UI page.
    static Page page_for(const Session &c);
};

} // namespace hui::app::champ
