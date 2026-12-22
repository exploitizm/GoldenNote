// GoldenNote - Real input-driven desktop application self-play driver (Linux & native Windows).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Compiled ONLY under PC_TEST (never included in production packages).
// Drives the real SDL3 GoldenNote application strictly via SDL_PushEvent user actions,
// real FakeMic audio grains -> PitchDetector -> KaraokeScorer -> Referee -> Host::on_song_finished,
// and real party.dat persistence / cold process restarts. Never forces screens, never injects
// scores, never assigns winners, and never calls finish_act() or apply_result() directly.

#pragma once

#include "app/app.hpp"
#include "app/championship.hpp"
#include "app/championship_host.hpp"
#include "app/game_host.hpp"
#include "app/party_controller.hpp"
#include "app/screens.hpp"
#include "app/song_library.hpp"
#include "audio/mic_set.hpp"
#include "fake_mic.hpp"
#include "fake_song_video.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace hui::app
{
// Read-only observer for asserting application state without mutating progression or scores.
struct SelfPlayObserver
{
    static std::size_t screen(const App &a)
    {
        return a.current_;
    }
    static const party::State &party_state(const App &a)
    {
        return a.context_.party.state;
    }
    static party::Page party_page(const App &a)
    {
        return a.context_.party.page;
    }
    static bool party_recovering(const App &a)
    {
        return a.context_.party.recover;
    }
    static champ::Page champ_page(const App &a)
    {
        return a.context_.party.championships.page;
    }
    static game::Page game_page(const App &a)
    {
        return a.context_.party.games.page;
    }
    static const champ::Draft &champ_draft(const App &a)
    {
        return a.context_.party.championships.draft;
    }
    static bool has_active_game(const App &a)
    {
        return a.context_.party.state.game.active();
    }
    static bool flush_party(App &a)
    {
        return a.context_.party.flush();
    }
    static void open_party(App &a)
    {
        if (a.song_fs_ && !a.data_root_.empty())
        {
            a.context_.party.open(*a.song_fs_, a.data_root_, "");
            if (a.context_.party.recover)
            {
                a.context_.party.page = party::Page::recovery;
                a.show(kPartyScreen);
            }
        }
    }
    static void connect_companion(App &a)
    {
        auto &cfg = a.context_.phone_config;
        cfg.find_address = []
        {
            net::AddressSearch search{};
            search.found = true;
            search.count = 1;
            search.route_address = 0x7f000001;
            search.chosen = search.interfaces[0] = {"test", 0x7f000001, 0xff000000};
            return search;
        };
        a.voice_.start_phones(cfg);
        auto &settings = a.context_.party.state.audience.settings;
        settings.enabled = settings.auto_polls = settings.song_choice = true;
        settings.poll_duration_s = 20;
    }
    static const char *link(const App &a)
    {
        return a.voice_.phones().link;
    }
    static void seed_test_setup(App &a, int singers, bool enable_audience)
    {
        // Only used before starting navigation to create isolated test profiles/party
        // when not cold-restarting from an existing party.dat.
        auto &ctl = a.context_.party;
        auto &s = ctl.state;
        if (s.live || !s.people.empty())
            return;
        s.begin();
        s.options.name = "SelfPlay Night";
        for (int i = 0; i < singers; ++i)
        {
            const auto id = s.create("Singer" + std::to_string(i + 1), false);
            if (auto *p = s.player(id))
            {
                p->here = true;
                p->color = i % 4;
                p->icon = i % 6;
                p->level = 1;
            }
        }
        if (enable_audience)
        {
            s.audience.settings.enabled = true;
            s.audience.settings.song_choice = true;
            s.audience.settings.challenges = true;
            const auto sp = s.create("Spectator1", true);
            if (auto *p = s.player(sp))
            {
                p->here = true;
                p->spectator = true;
            }
        }
        ctl.dirty = true;
    }
};
} // namespace hui::app

namespace hui::pc
{

// Deterministic 48 kHz PCM sine source synchronized to the self-play video clock (no drift).
class SelfPlaySyncedMic final : public audio::MicSource
{
  public:
    explicit SelfPlaySyncedMic(int grains_per_poll = 15, double frequency = 261.63)
        : grains_per_poll_(std::clamp(grains_per_poll, 3, 60)), frequency_(frequency)
    {
    }
    void set_frequency(double frequency)
    {
        frequency_ = frequency;
    }
    bool read(audio::MicGrain &out) override
    {
        if (left_ == 0)
        {
            left_ = grains_per_poll_;
            return false;
        }
        --left_;
        ++serial_;
        out.serial = serial_;
        out.arrived_us = now_us();
        out.silent = 0;
        out.frames = audio::kMicGrainFrames;
        out.channels = 1;
        for (std::int16_t &sample : out.samples)
        {
            phase_ += 2.0 * 3.14159265358979 * std::max(0.0, frequency_) / audio::kMicSampleRate;
            const double v =
                frequency_ > 0 ? 0.16 * std::sin(phase_) + 0.08 * std::sin(2.0 * phase_) : 0.0;
            sample = static_cast<std::int16_t>(v * 32767.0);
        }
        return true;
    }
    std::int64_t now_us() const override
    {
        return static_cast<std::int64_t>(serial_ * audio::kMicGrainFrames * 1000000 /
                                         audio::kMicSampleRate);
    }
    double poll_seconds() const
    {
        return double(grains_per_poll_) * double(audio::kMicGrainFrames) /
               double(audio::kMicSampleRate);
    }

  private:
    int grains_per_poll_ = 15;
    double frequency_ = 261.63;
    std::uint64_t serial_ = 0;
    int left_ = 15;
    double phase_ = 0.0;
};

// Deterministic 1..4 microphone set producing real PCM grains for PitchDetector & KaraokeScorer.
class SelfPlayMicSet final : public audio::MicSource, public audio::MicSet
{
  public:
    explicit SelfPlayMicSet(int count, int grains_per_poll = 30) : count_(std::clamp(count, 1, 4))
    {
        for (int i = 0; i < 4; ++i)
        {
            mics_[std::size_t(i)] = std::make_unique<SelfPlaySyncedMic>(grains_per_poll, 261.63);
            if (i < count_)
            {
                audio::MicDevice dev;
                dev.id = std::uint32_t(i + 1);
                dev.name = "SelfPlay Mic " + std::to_string(i + 1);
                dev.channels = 1;
                dev.standard = (i == 0);
                devices_.push_back(dev);

                auto &sl = slots_[std::size_t(i)];
                sl.used = true;
                sl.chosen = true;
                sl.device = dev.id;
                sl.name = dev.name;
                sl.source = mics_[std::size_t(i)].get();
            }
        }
    }

    double poll_seconds() const
    {
        return mics_[0]->poll_seconds();
    }

    void set_slot_frequency(int slot, double hz)
    {
        if (slot >= 0 && slot < 4 && mics_[std::size_t(slot)])
            mics_[std::size_t(slot)]->set_frequency(hz);
    }

    bool read(audio::MicGrain &out) override
    {
        return mics_[0]->read(out);
    }
    std::int64_t now_us() const override
    {
        return mics_[0]->now_us();
    }
    audio::MicSet *set() override
    {
        return this;
    }
    unsigned revision() const override
    {
        return 1;
    }
    const audio::MicSlot &slot(std::size_t index) const override
    {
        return slots_[std::min<std::size_t>(index, 3)];
    }
    std::span<const audio::MicDevice> devices() const override
    {
        return devices_;
    }
    bool refused() const override
    {
        return false;
    }

  private:
    int count_ = 1;
    std::array<std::unique_ptr<SelfPlaySyncedMic>, 4> mics_;
    std::array<audio::MicSlot, 4> slots_{};
    std::vector<audio::MicDevice> devices_;
};

struct SelfPlayConfig
{
    bool active = false;
    std::string scenario;
    std::string report_file;
    int mics = 2;
    bool resume_phase = false;   // Second process in cold-restart recovery scenario
    bool stop_mid_round = false; // First process in cold-restart recovery scenario
};

class SelfPlayDriver
{
  public:
    SelfPlayConfig cfg;
    host::FakeSongVideo video;
    std::unique_ptr<SelfPlayMicSet> mics;
    bool finished = false;
    bool failed = false;
    std::string failure_reason;
    std::string final_screen_name;
    std::string winner_name;
    int songs_played = 0;
    int acts_observed = 0;
    int frames = 0;
    int max_frames = 8000;
    std::size_t last_logged_scr = 999;
    int last_logged_sub = -1;

    explicit SelfPlayDriver(SelfPlayConfig c) : cfg(std::move(c))
    {
        mics = std::make_unique<SelfPlayMicSet>(cfg.mics);
    }

    void setup(app::App &game)
    {
        game.set_online_server("");
        game.set_load_covers(false);
        game.set_song_video(&video);
        game.set_mic(mics.get());
        app::SelfPlayObserver::open_party(game);
        game.song_library().start();
    }

    bool step(app::App &game, float dt, SDL_Window *window)
    {
        using namespace app;
        (void)dt;
        ++frames;
        if (frames > max_frames)
        {
            fail("Timeout after " + std::to_string(frames) + " frames on screen " +
                 std::to_string(SelfPlayObserver::screen(game)));
            return false;
        }
        if (!game.song_library().scanned())
            return true;

        // Seed isolated test party on frame 1 when NOT cold-restarting from saved party.dat.
        if (!seeded_)
        {
            seeded_ = true;
            if (!cfg.resume_phase)
            {
                const int n_singers = scenario_singers(cfg.scenario);
                SelfPlayObserver::seed_test_setup(game, n_singers,
                                                  cfg.scenario == "audience_evening");
            }
        }

        // Synchronize with real browser guests. Never inject their votes or finish an act.
        if (cfg.scenario == "connected_cup")
        {
            if (!companion_started_)
            {
                SelfPlayObserver::connect_companion(game);
                companion_started_ = true;
            }
            const auto &state = SelfPlayObserver::party_state(game);
            const auto &aud = state.audience;
            const auto &prediction = aud.active_prediction;
            if (!link_written_ && *SelfPlayObserver::link(game))
            {
                std::ofstream(cfg.report_file + ".link") << SelfPlayObserver::link(game);
                link_written_ = true;
            }
            if (state.people.size() < 6 ||
                (prediction.state == audience::PredictionState::open && !picked_))
            {
                if (prediction.picks.size() >= 2)
                    picked_ = true;
                SDL_Delay(30);
                return true;
            }
            if (SelfPlayObserver::screen(game) == kKaraokeScreen)
            {
                if (!reacted_)
                {
                    SDL_Delay(60);
                    reacted_ = aud.recent_reactor_count > 0;
                }
                if (!voted_song_.empty() && state.game.round() &&
                    state.game.round()->song == voted_song_ && aud.pending_song_id.empty())
                    played_vote_ = true;
            }
            if (!played_vote_ && aud.active_poll.active())
            {
                SDL_Delay(25);
                return true;
            }
            if (voted_song_.empty() && aud.last_settled_poll.total_votes() == 2)
                voted_song_ = aud.pending_song_id;
            // Leave the results on screen until the spectator has seen the winning ballot.
            if (!voted_song_.empty() && !ballot_seen_)
            {
                ballot_seen_ = std::ifstream(cfg.report_file + ".seen").good();
                SDL_Delay(25);
                return true;
            }
        }

        // Advance FakeSongVideo clock during live Karaoke playback (real scoring & transitions).
        const auto scr = SelfPlayObserver::screen(game);
        if (scr == kKaraokeScreen && video.opened)
        {
            video.state = Playback::ready;
            if (video.paused)
            {
                // Dismiss Mystery Song intro gate or Show Over prompt with real Confirm input
                if (frames - last_key_frame_ >= 8)
                {
                    last_key_frame_ = frames;
                    tap(SDLK_RETURN);
                }
                return true;
            }
            video.clock_s += mics->poll_seconds();
            // Drive distinct deterministic frequencies per mic slot so singers get distinct
            // real PitchDetector + KaraokeScorer scores (C4=261.63Hz on-pitch vs off-pitch).
            const auto &st = SelfPlayObserver::party_state(game);
            if (st.game.mode == app::game::Mode::harmony)
                sang_harmony_ = true;
            if (const auto *r = st.game.round())
            {
                const int ai = r->act_index();
                for (const auto &ca : r->cast)
                {
                    if (ca.act == ai)
                    {
                        // Cooperative World Tour scenarios sing on-pitch C4 (261.63Hz) across all
                        // singers so cooperative venues pass; competitive scenarios vary pitch by
                        // singer ID so winners are deterministic without injecting scores!
                        const bool coop_scen =
                            (cfg.scenario == "world_tour_4p_1m" || cfg.scenario == "harmony_4p_4m");
                        const double hz =
                            (coop_scen || (cfg.scenario == "bo5_cup_tie_2p_1m" && tie_songs_ < 1))
                                ? 261.63
                                : ((ca.id % 2 == 1) ? 261.63 : 293.66);
                        mics->set_slot_frequency(ca.slot, hz);
                    }
                }
            }
            else
            {
                mics->set_slot_frequency(0, 261.63);
            }
            if (!was_karaoke_)
            {
                was_karaoke_ = true;
                ++acts_observed;
            }
            return true;
        }
        if (was_karaoke_ && scr != kKaraokeScreen)
        {
            was_karaoke_ = false;
            ++songs_played;
            if (cfg.scenario == "bo5_cup_tie_2p_1m")
                ++tie_songs_;
        }

        // Throttle synthetic keypresses to 1 action every 4 frames so UI layout & transitions run.
        if (frames - last_key_frame_ < 4)
            return true;
        last_key_frame_ = frames;

        const auto &ps = SelfPlayObserver::party_state(game);
        const auto ppage = SelfPlayObserver::party_page(game);
        const auto cpage = SelfPlayObserver::champ_page(game);
        const auto gpage = SelfPlayObserver::game_page(game);
        const int sub = (scr == kPartyScreen)          ? int(ppage)
                        : (scr == kChampionshipScreen) ? int(cpage)
                        : (scr == kGamesScreen)        ? int(gpage)
                                                       : 0;
        if (scr != last_logged_scr || sub != last_logged_sub)
        {
            std::printf("[selfplay f=%d] scr=%zu sub=%d champ_stage=%d game_stage=%d venue=%d "
                        "retries=%d coop_mode=%d pass=%d energy=%d hscore=%d rscore=%d songs=%d "
                        "acts=%d\n",
                        frames, scr, sub, int(ps.championship.stage), int(ps.game.stage),
                        ps.championship.active_venue, ps.championship.total_retries,
                        int(ps.coop.mode), int(ps.coop.primary_passed), ps.coop.crowd_energy_pm,
                        ps.coop.harmony_score, ps.coop.relay_score, songs_played, acts_observed);
            std::fflush(stdout);
            last_logged_scr = scr;
            last_logged_sub = sub;
            last_key_frame_ = frames + 4; // Let on_enter() & layout settle before next keypress
            home_step_ = 0;
            dash_step_ = 0;
            intro_step_ = 0;
            preview_step_ = 0;
            summary_step_ = 0;
            browser_step_ = 0;
            return true;
        }

        // Cold-restart Part 1: once an act finishes and more acts remain, save party.dat and quit!
        if (cfg.stop_mid_round && scr == kGamesScreen && gpage == game::Page::intro &&
            ps.game.round() && ps.game.round()->act_index() >= 1)
        {
            SelfPlayObserver::flush_party(game);
            final_screen_name = "SavedMidRound";
            winner_name = "PendingResume";
            finished = true;
            push_quit();
            return false;
        }

        // Navigate strictly with real SDL key events based on observed screen/page!
        if (scr == kHomeScreen)
        {
            if (standalone_phase_)
            {
                // Enter Sing -> SongBrowser for standalone karaoke after championship
                tap(SDLK_RETURN);
                return true;
            }
            // On Home: Sing=0, Online=1, Mics=2, Settings=3, Party=4
            if (home_step_ < 4)
            {
                tap(SDLK_DOWN);
                ++home_step_;
            }
            else
            {
                tap(SDLK_RETURN);
                home_step_ = 0;
            }
            return true;
        }

        if (scr == kPartyScreen)
        {
            if (SelfPlayObserver::party_recovering(game))
            {
                // Party recovery page: item 0 is "Resume"
                tap(SDLK_RETURN);
                return true;
            }
            if (ppage == party::Page::dashboard)
            {
                if (returned_to_dashboard_)
                {
                    if (cfg.scenario == "standalone_after_4p_2m" && !standalone_done_)
                    {
                        standalone_phase_ = true;
                        tap(SDLK_ESCAPE); // Back to Home -> Sing
                        return true;
                    }
                    if (cfg.scenario == "connected_cup" &&
                        (!picked_ || !reacted_ || !played_vote_ ||
                         ps.audience.spectator_scores.size() < 2 ||
                         ps.audience.settled_prediction_keys.empty()))
                    {
                        fail("Connected Cup did not settle two picks, reaction and voted song");
                        return false;
                    }
                    final_screen_name = "PartyDashboard";
                    finished = true;
                    push_quit();
                    return false;
                }
                // On Party dashboard: if paused after cold-restart recovery, unpause first so
                // item 0 is "Party games" and item 1 is "Championships" / "Resume ...".
                if (ps.paused)
                {
                    tap(SDLK_RETURN);
                    dash_step_ = 0;
                    return true;
                }
                if (dash_step_ == 0)
                {
                    tap(SDLK_DOWN);
                    dash_step_ = 1;
                }
                else
                {
                    tap(SDLK_RETURN);
                    dash_step_ = 0;
                }
                return true;
            }
            tap(SDLK_RETURN);
            return true;
        }

        if (scr == kChampionshipScreen)
        {
            if (cpage == champ::Page::recovery)
            {
                // Real UI Resume Championship button (item 0)!
                tap(SDLK_RETURN);
                return true;
            }
            if (cpage == champ::Page::hub)
            {
                const int target_card = scenario_format_card(cfg.scenario);
                if (hub_cursor_ < target_card)
                {
                    tap(SDLK_RIGHT);
                    ++hub_cursor_;
                }
                else
                {
                    tap(SDLK_RETURN);
                    hub_cursor_ = 0;
                }
                return true;
            }
            if (cpage == champ::Page::setup)
            {
                // Configure scenario-specific options via real arrow/return inputs, then Start!
                return step_champ_setup(game);
            }
            if (cpage == champ::Page::custom_editor)
            {
                return step_custom_editor(game);
            }
            if (cpage == champ::Page::preview || cpage == champ::Page::bracket ||
                cpage == champ::Page::standings || cpage == champ::Page::tour_map ||
                cpage == champ::Page::venue_intro || cpage == champ::Page::round_intro ||
                cpage == champ::Page::finale_intro || cpage == champ::Page::round_results ||
                cpage == champ::Page::tiebreak || cpage == champ::Page::podium)
            {
                // Primary action button is focused by default or last item; press Right/Down/Return
                if (cpage == champ::Page::podium)
                {
                    const auto &event = ps.championship;
                    if (int(event.config.format) != scenario_format_card(cfg.scenario) ||
                        int(event.members.size()) != scenario_singers(cfg.scenario) ||
                        (cfg.scenario == "harmony_4p_4m" && !sang_harmony_) ||
                        (cfg.scenario == "twenty_round_4p_2m" &&
                         event.completed_rounds.size() != 20) ||
                        (cfg.scenario == "custom_6p_2m" && event.completed_rounds.size() != 3))
                    {
                        fail("Unexpected championship format, lineup or completed rounds");
                        return false;
                    }
                    // Record winner before leaving podium!
                    if (!ps.championship.winners.empty())
                        winner_name = ps.name(ps.championship.winners.front());
                    else if (ps.championship.config.cooperative)
                        winner_name = coop::rating_name(ps.championship.tour_rating);
                    tap(SDLK_RETURN);
                    return true;
                }
                if (cpage == champ::Page::round_intro || cpage == champ::Page::finale_intro ||
                    cpage == champ::Page::venue_intro || cpage == champ::Page::preview ||
                    cpage == champ::Page::bracket || cpage == champ::Page::standings ||
                    cpage == champ::Page::tour_map)
                {
                    // Primary action button is the last item on each of these pages (Up wraps to
                    // it!)
                    if (intro_step_ == 0)
                    {
                        tap(SDLK_UP);
                        intro_step_ = 1;
                    }
                    else
                    {
                        tap(SDLK_RETURN);
                        intro_step_ = 0;
                    }
                    return true;
                }
                tap(SDLK_RETURN);
                return true;
            }
            if (cpage == champ::Page::summary)
            {
                if (winner_name.empty())
                {
                    if (!ps.championship.winners.empty())
                        winner_name = ps.name(ps.championship.winners.front());
                    else if (ps.championship.config.cooperative)
                        winner_name = coop::rating_name(ps.championship.tour_rating);
                }
                if (cfg.scenario == "rematch_4p_2m" && !rematch_done_)
                {
                    // Item 0 on summary is "Rematch"!
                    rematch_done_ = true;
                    tap(SDLK_RETURN);
                    return true;
                }
                // Item 2 on summary is "Return to Party" (Right, Right, Return)
                if (summary_step_ < 2)
                {
                    tap(SDLK_RIGHT);
                    ++summary_step_;
                }
                else
                {
                    returned_to_dashboard_ = true;
                    tap(SDLK_RETURN);
                    summary_step_ = 0;
                }
                return true;
            }
        }

        if (scr == kGamesScreen)
        {
            if (gpage == game::Page::song || gpage == game::Page::intro ||
                gpage == game::Page::interrupted || gpage == game::Page::results)
            {
                tap(SDLK_RETURN);
                return true;
            }
            tap(SDLK_RETURN);
            return true;
        }

        if (scr == kSongBrowserScreen)
        {
            // Click real song tiles across the 4-column grid (280, 624, 968, 1312)
            const int col = (browser_step_++) % 4;
            click(window, 280.0f + float(col) * 344.0f, 326.0f);
            return true;
        }

        if (scr == kSongSetupScreen)
        {
            tap(SDLK_RETURN);
            return true;
        }

        if (scr == kResultsScreen)
        {
            standalone_done_ = true;
            final_screen_name = "StandaloneResults";
            finished = true;
            push_quit();
            return false;
        }

        return true;
    }

    void write_report() const
    {
        if (cfg.report_file.empty())
            return;
        std::ofstream out(cfg.report_file);
        out << "{\n"
            << "  \"scenario\": \"" << cfg.scenario << "\",\n"
            << "  \"mics\": " << cfg.mics << ",\n"
            << "  \"passed\": " << (finished && !failed ? "true" : "false") << ",\n"
            << "  \"final_screen\": \"" << final_screen_name << "\",\n"
            << "  \"winner\": \"" << winner_name << "\",\n"
            << "  \"songs_played\": " << songs_played << ",\n"
            << "  \"acts_observed\": " << acts_observed << ",\n"
            << "  \"frames\": " << frames << ",\n"
            << "  \"error\": \"" << failure_reason << "\"\n"
            << "}\n";
    }

  private:
    bool companion_started_ = false, link_written_ = false, picked_ = false, reacted_ = false,
         played_vote_ = false;
    std::string voted_song_;
    bool ballot_seen_ = false;
    bool sang_harmony_ = false;
    bool seeded_ = false;
    bool was_karaoke_ = false;
    bool rematch_done_ = false;
    bool returned_to_dashboard_ = false;
    bool standalone_phase_ = false;
    bool standalone_done_ = false;
    int last_key_frame_ = -10;
    int home_step_ = 0;
    int dash_step_ = 0;
    int hub_cursor_ = 0;
    int intro_step_ = 0;
    int preview_step_ = 0;
    int summary_step_ = 0;
    int setup_step_ = 0;
    int custom_step_ = 0;
    int browser_step_ = 0;
    int tie_songs_ = 0;

    void fail(const std::string &why)
    {
        failed = true;
        failure_reason = why;
        push_quit();
    }

    static void tap(SDL_Keycode key)
    {
        SDL_Event ev{};
        ev.type = SDL_EVENT_KEY_DOWN;
        ev.key.key = key;
        ev.key.down = true;
        SDL_PushEvent(&ev);
        ev.type = SDL_EVENT_KEY_UP;
        ev.key.down = false;
        SDL_PushEvent(&ev);
    }

    static void click(SDL_Window *window, float x, float y)
    {
        int w = 0, h = 0;
        if (!window || !SDL_GetWindowSize(window, &w, &h))
            return;
        const float scale = std::min(w / 1920.0f, h / 1080.0f);
        SDL_Event e{};
        e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        e.button.x = w * 0.5f + (x - 960.0f) * scale;
        e.button.y = h * 0.5f + (y - 540.0f) * scale;
        e.button.down = true;
        e.button.button = SDL_BUTTON_LEFT;
        SDL_PushEvent(&e);
        e.type = SDL_EVENT_MOUSE_BUTTON_UP;
        e.button.down = false;
        SDL_PushEvent(&e);
    }

    static void push_quit()
    {
        SDL_Event q{};
        q.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&q);
    }

    static int scenario_singers(const std::string &s)
    {
        if (s == "seq_cup_2p_1m" || s == "bo5_cup_tie_2p_1m")
            return 2;
        if (s == "custom_6p_2m")
            return 6;
        if (s == "multi_act_league_8p_2m" || s == "decathlon_8p_2m" || s == "recovery_8p_2m")
            return 8;
        if (s == "large_league_16p_4m")
            return 16;
        return 4;
    }

    static int scenario_format_card(const std::string &s)
    {
        // Hub card indices: 0=Cup, 1=League, 2=Decathlon, 3=WorldTour, 4=Custom
        if (s == "seq_cup_2p_1m" || s == "sim_cup_4p_2m" || s == "bo3_cup_4p_2m" ||
            s == "bo5_cup_tie_2p_1m" || s == "rematch_4p_2m" || s == "standalone_after_4p_2m")
            return 0;
        if (s == "multi_act_league_8p_2m" || s == "large_league_16p_4m" || s == "recovery_8p_2m" ||
            s == "audience_evening")
            return 1;
        if (s == "decathlon_8p_2m" || s == "chaos_4p_2m")
            return 2;
        if (s == "world_tour_4p_1m" || s == "harmony_4p_4m")
            return 3;
        if (s == "custom_6p_2m" || s == "twenty_round_4p_2m")
            return 4;
        return 0;
    }

    bool step_champ_setup(app::App &game)
    {
        // Navigate setup rows to configure format options, then press Start Championship!
        const auto &d = app::SelfPlayObserver::champ_draft(game);
        if (cfg.scenario == "connected_cup" && setup_step_ < 5)
        {
            if (setup_step_ < 4)
            {
                tap(SDLK_DOWN);
                ++setup_step_;
            }
            else if (d.config.song_policy != app::champ::SongPolicy::random_eligible)
                tap(SDLK_RIGHT);
            else
            {
                tap(SDLK_DOWN);
                setup_step_ = 5;
            }
            return true;
        }
        if (cfg.scenario == "connected_cup" && setup_step_ < 7)
        {
            tap(SDLK_DOWN);
            ++setup_step_;
            return true;
        }
        // If Cup Bo3/Bo5: row 1 is Match Format
        if ((cfg.scenario == "bo3_cup_4p_2m" &&
             d.config.cup_format != app::champ::CupMatchFormat::best_of_3) ||
            (cfg.scenario == "bo5_cup_tie_2p_1m" &&
             d.config.cup_format != app::champ::CupMatchFormat::best_of_5))
        {
            if (setup_step_ == 0)
            {
                tap(SDLK_DOWN);
                setup_step_ = 1;
            }
            else
            {
                tap(SDLK_RIGHT);
            }
            return true;
        }
        // If Chaos Championship: row 1 is Event Preset -> cycle to Chaos Championship (4)
        if (cfg.scenario == "chaos_4p_2m" &&
            d.config.decathlon_preset != app::champ::DecathlonPreset::chaos_championship)
        {
            if (setup_step_ == 0)
            {
                tap(SDLK_DOWN);
                setup_step_ = 1;
            }
            else
            {
                tap(SDLK_RIGHT);
            }
            return true;
        }
        // Return to item 0 if we stepped down, then Up wraps straight to "Start Championship"!
        if (setup_step_ == 1)
        {
            tap(SDLK_UP); // Back to row 0
            setup_step_ = 2;
        }
        else if (setup_step_ == 0 || setup_step_ == 2)
        {
            tap(SDLK_UP); // Wraps to last item ("Start Championship")
            setup_step_ = 3;
        }
        else
        {
            tap(SDLK_RETURN);
            setup_step_ = 0;
        }
        return true;
    }

    bool step_custom_editor(app::App &game)
    {
        const auto &d = app::SelfPlayObserver::champ_draft(game);
        const std::size_t want_rounds = (cfg.scenario == "twenty_round_4p_2m") ? 20u : 3u;
        if (d.config.custom_rounds.size() < want_rounds)
        {
            // "Add Round" is 7 items from the end; while rounds < 7, adding a round shifts its
            // index down by 1 so step Down once after Return until rounds >= 7!
            if (custom_step_ < 7)
            {
                tap(SDLK_UP);
                ++custom_step_;
            }
            else if (custom_step_ == 7)
            {
                tap(SDLK_RETURN);
                if (d.config.custom_rounds.size() < 7)
                    custom_step_ = 8;
            }
            else
            {
                tap(SDLK_DOWN);
                custom_step_ = 7;
            }
            return true;
        }
        // Now move to "Start Custom Event" (last item): if we were on Add Round (7 from end),
        // Down x6 reaches last item; if we started at item 0 (custom_step_==0), Up x1 wraps to it!
        if (custom_step_ == 0)
        {
            tap(SDLK_UP);
            custom_step_ = 100;
        }
        else if (custom_step_ >= 7 && custom_step_ < 13)
        {
            tap(SDLK_DOWN);
            ++custom_step_;
        }
        else
        {
            tap(SDLK_RETURN);
            custom_step_ = 0;
        }
        return true;
    }
};

} // namespace hui::pc
