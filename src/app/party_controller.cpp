// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/party_controller.hpp"
#include "app/context.hpp"
#include "app/song_library.hpp"
#include "ui/components/toast.hpp"
#include "yt/log.hpp"
#include <cerrno>
namespace hui::app::party
{
void Controller::open(::karaoke::FileSystem &disk, const string &root, const string &alternate)
{
    fs = &disk;
    path = ::karaoke::join_path(root, "party.dat");
    ::karaoke::FileInfo info;
    // Once we have switched, never reopen an older snapshot from the title mount.
    if (!alternate.empty())
    {
        auto other = ::karaoke::join_path(alternate, "party-ps5.dat");
        if (disk.stat(other, info))
            path = other;
        else
            fallback = alternate;
    }
    locked = disk.stat(path, info) && !state.load(disk, path);
    recover = state.live;
    if (locked)
        yt::log::line("party: unreadable snapshot, writes disabled");
}

bool Controller::flush()
{
    if (!fs || locked)
        return false;
    if (state.save(*fs, path))
        return true;
    const int error = errno;
    if (!fallback.empty())
    {
        const auto other = ::karaoke::join_path(fallback, "party-ps5.dat");
        ::karaoke::FileInfo info;
        if (fs->make_directory(fallback) && !fs->stat(other, info) && state.save(*fs, other))
        {
            path = other;
            fallback.clear();
            yt::log::line("party: title storage failed (%d), saved to PS5 data folder", error);
            return true;
        }
    }
    yt::log::line("party: write failed (%d), last storage error %d", error, errno);
    return false;
}

void Controller::save(Context &c, float dt)
{
    if (state.live && !recover)
    {
        int active_aud = 0;
        for (const auto &p : state.people)
            if (p.here)
                ++active_aud;
        const auto dt_ms = std::int64_t(dt > 0.0f ? (dt * 1000.0f + 0.5f) : 0.0f);
        const auto &aud = state.audience;
        const bool due =
            aud.active_poll.active() && aud.clock_ms + dt_ms >= aud.active_poll.closes_ms;
        if (state.audience.tick(dt_ms, active_aud, &state,
                                due && c.songs ? c.songs->library().get() : nullptr))
            dirty = true;
        if (state.audience.settings.enabled && state.audience.settings.auto_polls &&
            aud.auto_poll_opp != aud.last_auto_poll_opp && !aud.active_poll.active() &&
            !aud.active_prediction.active() && !state.paused && !performing())
        {
            const auto lib = c.songs ? c.songs->library() : nullptr;
            const auto *favs = c.songs ? &c.songs->favourites() : nullptr;
            int avail_mics = 0;
            for (std::size_t i = 0; i < kMaxSingers; ++i)
                if (c.mics.singer[i] != ui::MicState::none)
                    ++avail_mics;
            const bool mystery =
                state.modifiers.has(mods::ModifierId::mystery) ||
                (state.championship.active() &&
                 state.championship.config.song_policy == champ::SongPolicy::mystery);
            if (state.audience.maybe_open_auto_poll(state, lib.get(), favs, std::max(1, avail_mics),
                                                    performing(), mystery))
                dirty = true;
        }
    }
    if (!fs || (!dirty && retry <= 0))
        return;
    dirty = false;
    if (locked)
        return; // App::start already reported the protected file.
    const bool retrying = retry > 0;
    if (retrying && (retry -= dt) > 0)
        return;
    const bool primary = !fallback.empty();
    if (flush())
    {
        retry = 0;
        if (primary && fallback.empty())
            c.toasts.push(ui::StatusKind::info, "Party saved in /data/GoldenNote");
        else if (retrying)
            c.toasts.push(ui::StatusKind::success, "Party saved");
        return;
    }
    retry = 5;
    if (!retrying)
        c.toasts.push(ui::StatusKind::warning, "Party changes unsaved",
                      "Check free space. Retrying in 5 seconds.");
}
void Controller::select(Context &c, Id id)
{
    if (id)
        for (auto &other : local)
            if (other == id)
                other = 0;
    local[0] = id;
    c.songs->select_favourites(id);
}
void Controller::finished(Context &c, int seconds)
{
    const bool mods_active = c.modifiers.excludes_standard_records();
    std::array<int, 4> scores{-1, -1, -1, -1};
    for (auto &r : c.results.singers)
    {
        auto i = r.number - 1;
        if (!mods_active && r.heard && r.points.scorable)
            scores[i] = r.points.score;
        if (!state.current.id)
            if (auto *p = state.player(local[i]))
            {
                p->record({c.song_id, int(r.part.difficulty), int(r.part.track),
                           mods_active ? -1 : scores[i]},
                          seconds);
                dirty = true;
            }
    }
    if (state.current.id)
    {
        if (mods_active)
            state.current.unscored = true;
        dirty = state.complete(state.current.id, scores, seconds);
        c.modifiers = state.modifiers;
        position = 0;
        page = Page::results;
    }
}
} // namespace hui::app::party
