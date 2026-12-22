// GoldenNote - Song playback, singer lanes and performance controls.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/screens.hpp"
#include "app/championship_hud.hpp"
#include "app/cooperative_hud.hpp"
#include "app/game_hud.hpp"
#include "app/modifier_hud.hpp"
#include "app/song_browser_model.hpp"
#include "app/vocal_breaks.hpp"
#include "app/song_library.hpp"
#include "app/song_video.hpp"
#include "app/theme.hpp"
#include "app/thumbs.hpp"
#include "app/karaoke_layout.hpp"
#include "app/mic_cards.hpp"
#include "ui/components/cover_tile.hpp"
#include "core/tween.hpp"
#include "karaoke/file_system.hpp"
#include "karaoke/note_name.hpp"
#include "karaoke/timing.hpp"
#include "online/client.hpp"
#include "yt/log.hpp"
#include "yt/service.hpp"
#include <algorithm>
#include <ctime>
#include <cmath>
#include <span>

namespace hui::app
{
namespace
{
namespace k = ::karaoke;
using gfx::Color;
using gfx::DrawList;
using gfx::Rect;
const auto &palette = karaoke_palette();
namespace layout = karaoke::performance;

// Cache complete glyph runs, including fallback fonts. The renderer can replay
// them directly while only the geometry underneath moves.
struct Label
{
    DrawList list;
    std::string value;
    float shown_x = 0;
    void set(const ui::FontRef &font, std::string_view text, float x, float y, float size,
             Color color, bool outline = true)
    {
        if (value == text && shown_x == x)
            return;
        value = text;
        shown_x = x;
        list.clear();
        if (text.empty() || !font.font)
            return;
        float w = font.measure(text, size);
        if (w > layout::labelWidth)
            size *= layout::labelWidth / w;
        if (outline)
        {
            // Cache the stroke with the face, never with the advancing fill.
            float d = std::min(layout::outline, size * .065f);
            for (float dx : {-d, d})
                for (float dy : {-d, d})
                    ui::text(list, font, text, x + dx, y + dy, size, palette.background_top,
                             gfx::Align::center);
        }
        ui::text(list, font, text, x, y, size, color, gfx::Align::center);
    }
};
void draw_outlined_text(DrawList &list, const ui::FontRef &font, std::string_view text, float x,
                        float y, float size, Color color, gfx::Align align)
{
    if (text.empty() || !font.font)
        return;
    const float d = std::min(layout::outline, size * .065f);
    for (float dx : {-d, d})
        for (float dy : {-d, d})
            ui::text(list, font, text, x + dx, y + dy, size, palette.background_top, align);
    ui::text(list, font, text, x, y, size, color, align);
}

// Shape-based pitch comparison mark (never colour alone): checkmark when on pitch, upward arrow
// when flat (sing higher), downward arrow when sharp (sing lower).
void draw_pitch_relation(DrawList &list, k::PitchRelation rel, float cx, float cy, float size)
{
    if (rel == k::PitchRelation::none)
        return;
    const float half = size * 0.5f;
    const float stroke = std::max(3.0f, size * 0.16f);
    const float edge = stroke + 4.0f;
    const auto draw = [&](float width, Color ink)
    {
        if (rel == k::PitchRelation::on_pitch)
        {
            const float x0 = cx - half * 0.72f, y0 = cy + half * 0.05f;
            const float x1 = cx - half * 0.15f, y1 = cy + half * 0.62f;
            const float x2 = cx + half * 0.78f, y2 = cy - half * 0.58f;
            list.line(x0, y0, x1, y1, width, ink);
            list.line(x1, y1, x2, y2, width, ink);
            return;
        }
        const float dir = rel == k::PitchRelation::sing_higher ? -1.0f : 1.0f;
        const float tip_y = cy + dir * half * 0.80f;
        const float tail_y = cy - dir * half * 0.80f;
        const float barb_y = tip_y - dir * half * 0.62f;
        const float barb_x = half * 0.62f;
        list.line(cx, tail_y, cx, tip_y, width, ink);
        list.line(cx, tip_y, cx - barb_x, barb_y, width, ink);
        list.line(cx, tip_y, cx + barb_x, barb_y, width, ink);
    };
    draw(edge, palette.background_top);
    draw(stroke, palette.text);
}

// The others online (T-070): colours that none of the four singers here has, and a letter each,
// so that colour is never the only difference.
constexpr std::array<std::uint32_t, 7> kOtherInks = {0xff9440, 0xff8ad8, 0xc8f03c, 0x40e0e8,
                                                     0xffc0a0, 0xc8c8e0, 0xd0a070};
// Never A to G: those are the note names on the bars.
constexpr const char *kOtherLetters[] = {"H", "J", "K", "L", "M", "N", "P"};
static_assert(std::size(kOtherLetters) == kOtherInks.size());
Color other_ink(size_t mark)
{
    return Color::rgb(kOtherInks[mark % kOtherInks.size()]);
}
void draw_other_mark(DrawList &list, const ui::Fonts &fonts, size_t mark, float x, float y)
{
    const float r = layout::otherMark / 2;
    list.circle(x, y, r + layout::noteEdge, palette.background_top);
    list.circle(x, y, r, other_ink(mark));
    ui::text(list, fonts.display, kOtherLetters[mark % std::size(kOtherLetters)], x,
             y + layout::otherMarkSize * .36f, layout::otherMarkSize, palette.background_top,
             gfx::Align::center);
}

// The four singers' colours: those of the microphones, or in a party game of the people.
using Inks = std::array<Color, kMaxSingers>;
// The scores of three or four singers at the left of their track: a row each, which stays in
// its place whatever the others do. One list, drawn again only when something in it changes.
struct Board
{
    struct Row
    {
        int score = -1;
        std::string_view status;
        std::string_view note;
        k::PitchRelation relation = k::PitchRelation::none;
        bool operator==(const Row &) const = default;
    };
    DrawList list;
    std::array<Row, kMaxSingers> shown;
    void set(const ui::Fonts &fonts, std::span<const size_t> singers,
             const std::array<Row, kMaxSingers> &rows, float centre, const Inks &inks)
    {
        if (rows == shown)
            return;
        shown = rows;
        list.clear();
        for (size_t n = 0; n < singers.size(); ++n)
        {
            const float y = centre + (float(n) - float(singers.size() - 1) / 2) * layout::boardRow;
            draw_number(list, fonts, singers[n], inks[singers[n]], layout::boardBadge, y,
                        layout::badge, 30);
            draw_outlined_text(list, fonts.display,
                               rows[n].score < 0 ? "–" : std::to_string(rows[n].score),
                               layout::boardScoreRight, y + layout::boardScoreSize * .36f,
                               layout::boardScoreSize, palette.text, gfx::Align::right);
            const bool has_note = !rows[n].note.empty();
            if (has_note)
            {
                draw_outlined_text(list, fonts.display, rows[n].note, layout::boardNoteLeft,
                                   y + layout::boardNoteSize * .36f, layout::boardNoteSize,
                                   inks[singers[n]], gfx::Align::left);
                draw_pitch_relation(list, rows[n].relation, layout::boardArrowX, y,
                                    layout::boardArrowSize);
            }
            if (!rows[n].status.empty())
                draw_outlined_text(list, fonts.semibold, rows[n].status,
                                   has_note ? layout::boardStatusWithNote : layout::boardStatusLeft,
                                   y + layout::boardStatusSize * .36f, layout::boardStatusSize,
                                   palette.gold, gfx::Align::left);
        }
    }
    // A singer's number on their colour, readable over any picture.
    static void draw_number(DrawList &list, const ui::Fonts &fonts, size_t singer, Color ink,
                            float x, float y, float side, float size)
    {
        list.circle(x, y, side / 2 + layout::noteEdge, palette.background_top);
        list.circle(x, y, side / 2, ink);
        constexpr const char *numbers[] = {"1", "2", "3", "4"};
        static_assert(std::size(numbers) == kMaxSingers);
        ui::text(list, fonts.display, numbers[singer], x, y + size * .36f, size,
                 palette.background_top, gfx::Align::center);
    }
};
// One note track and its lyrics.
struct Lane
{
    size_t row = 0;
    std::vector<size_t> singers; // more than one only when three or four sing
    Board board;
    double median = 0;
    size_t line = 0;
    Label name, score, status, lyrics, next, cue;
    DrawList sung_list;
    std::string_view sung_shown_note;
    k::PitchRelation sung_shown_rel = k::PitchRelation::none;
    size_t shown = SIZE_MAX, highlight = SIZE_MAX;
    DrawList fill;
    std::string words, next_shown;
    std::string memory_preview_text;
    float memory_preview_prog = -1.0f;
    std::vector<size_t> offsets;
    std::vector<k::PlacedNoteLabel> note_labels;
    float size = 0, left = 0;
    void render(gfx::RenderBackend &r) const
    {
        for (auto *l : {&board.list, &name.list, &score.list, &status.list, &sung_list,
                        &lyrics.list, &fill, &next.list, &cue.list})
            if (!l->empty())
                r.draw(*l);
    }
    void set_sung(const ui::Fonts &fonts, Color ink, std::string_view note, k::PitchRelation rel,
                  float centre)
    {
        if (note == sung_shown_note && rel == sung_shown_rel)
            return;
        sung_shown_note = note;
        sung_shown_rel = rel;
        sung_list.clear();
        if (note.empty())
            return;
        const float cy = centre + 6.f;
        draw_outlined_text(sung_list, fonts.display, note, layout::soloNoteLeft,
                           cy + layout::soloNoteSize * .36f, layout::soloNoteSize, ink,
                           gfx::Align::left);
        draw_pitch_relation(sung_list, rel, layout::soloArrowX, cy, layout::soloArrowSize);
    }
    void prepare(const k::Scorer &scorer, const ui::FontRef &font, bool crowd_mode)
    {
        std::vector<int> pitches;
        for (auto &note : scorer.song().notes)
            pitches.push_back(note.chart_pitch);
        if (!pitches.empty())
        {
            auto mid = pitches.begin() + pitches.size() / 2;
            std::nth_element(pitches.begin(), mid, pitches.end());
            median = *mid;
        }
        prepare_note_labels(scorer, font, crowd_mode);
    }
    void prepare_note_labels(const k::Scorer &scorer, const ui::FontRef &font, bool crowd_mode)
    {
        k::NoteLabelLayout cfg;
        for (int pc = 0; pc < 12; ++pc)
        {
            const std::string_view text = k::note_name(pc, false);
            cfg.widths[static_cast<size_t>(pc)] =
                font.font ? font.measure(text, layout::noteNameSize) : float(text.size()) * 14.f;
        }
        cfg.median_pitch = median;
        cfg.pixels_per_second = layout::pixelsPerSecond;
        cfg.pitch_step = layout::pitchStep;
        cfg.track_half = crowd_mode ? layout::sharedHalf : layout::trackHalf;
        cfg.font_size = layout::noteNameSize;
        cfg.unicode_sharp = false;
        note_labels = k::plan_note_labels(scorer.song().notes, cfg);
    }
    float pitch_y(double pitch, float centre) const
    {
        double d = pitch - median;
        if (std::abs(d) > 8)
            d = std::remainder(d, 12.);
        return centre - float(d) * layout::pitchStep;
    }
    void update_lyrics(const SingSession &s, const ui::Fonts &fonts, bool two, bool duet,
                       bool crowd, bool short_cue, const Inks &inks,
                       const mods::ModifierSchedule *sched = nullptr)
    {
        const std::size_t track = s.parts[singers.front()].track;
        auto &lines = s.chart.tracks[track].lines;
        auto t = s.picture;
        while (line < lines.size() && k::line_end_s(s.chart, lines[line]) <= t)
            ++line;
        // The song only goes forward, but the lyrics timing can be moved back.
        while (line > 0 && k::line_end_s(s.chart, lines[line - 1]) > t)
            --line;
        if (line == lines.size())
        {
            shown = SIZE_MAX;
            lyrics.value.clear();
            next.value.clear();
            cue.value.clear();
            lyrics.list.clear();
            next.list.clear();
            fill.clear();
            cue.list.clear();
            words.clear();
            next_shown.clear();
            memory_preview_text.clear();
            memory_preview_prog = -1.0f;
            return;
        }
        auto &current = lines[line];
        // Words that several sing belong to nobody's colour.
        const auto ink = singers.size() > 1 ? palette.accent2 : inks[singers.front()];
        float y = !two           ? layout::soloBaseline
                  : duet && !row ? layout::upperBaseline
                                 : layout::lowerBaseline;
        auto strip_tilde = [](const k::Note &note) -> std::string_view
        {
            std::string_view part = note.text;
            if (part.starts_with('~'))
                part.remove_prefix(1);
            return part;
        };
        std::string raw_words, disp_words;
        std::vector<size_t> new_offsets;
        new_offsets.reserve(current.notes.size());
        for (std::size_t ni = 0; ni < current.notes.size(); ++ni)
        {
            const std::string_view part = strip_tilde(current.notes[ni]);
            raw_words += part;
            if (sched)
                disp_words += sched->display_syllable(track, line, ni, part, t);
            else
                disp_words += part;
            new_offsets.push_back(disp_words.size());
        }
        std::string following;
        if (line + 1 < lines.size())
        {
            const bool hide_next = sched && sched->next_line_hidden(track, line, t);
            if (!hide_next)
            {
                const auto &nnotes = lines[line + 1].notes;
                for (std::size_t ni = 0; ni < nnotes.size(); ++ni)
                {
                    const std::string_view part = strip_tilde(nnotes[ni]);
                    if (sched)
                        following += sched->display_syllable(track, line + 1, ni, part, t);
                    else
                        following += part;
                }
            }
        }
        // Memory Lane preview card for current or upcoming line.
        memory_preview_text.clear();
        memory_preview_prog = -1.0f;
        if (sched && sched->memory_active_at(t))
        {
            for (std::size_t check : {line, line + 1})
            {
                if (check < lines.size() && sched->line_in_memory_preview(track, check, t))
                {
                    for (const auto &n : lines[check].notes)
                        memory_preview_text += strip_tilde(n);
                    memory_preview_prog = float(sched->memory_preview_progress(track, check, t));
                    break;
                }
            }
        }
        if (shown != line || disp_words != words || following != next_shown)
        {
            shown = line;
            highlight = SIZE_MAX;
            words = std::move(disp_words);
            next_shown = std::move(following);
            offsets = std::move(new_offsets);
            size = two ? layout::pairSize : layout::soloSize;
            const float raw_w = fonts.display.measure(raw_words, size);
            const float disp_w = fonts.display.measure(words, size);
            const float max_w = std::max(raw_w, disp_w);
            if (max_w > layout::lyricWidth)
                size *= layout::lyricWidth / max_w;
            const float shown_w = fonts.display.measure(words, size);
            left = layout::middle - shown_w / 2;
            lyrics.set(fonts.display, words, layout::middle, y, size, palette.text);
            next.set(fonts.semibold, next_shown, layout::middle,
                     y + (two ? layout::pairNextGap : layout::soloNextGap),
                     two ? layout::pairNextSize : layout::soloNextSize,
                     gfx::mix(palette.text_muted, palette.text, .6f));
        }
        size_t count = std::upper_bound(current.notes.begin(), current.notes.end(), t,
                                        [&](double time, const k::Note &n)
                                        { return time < k::note_start_s(s.chart, n); }) -
                       current.notes.begin();
        if (count != highlight)
        {
            highlight = count;
            fill.clear();
            if (count && count <= offsets.size())
                ui::text(fill, fonts.display, std::string_view(words).substr(0, offsets[count - 1]),
                         left, y, size, gfx::mix(ink, palette.text, .15f));
        }
        double start = k::line_start_s(s.chart, current);
        double wait = start - t;
        bool count_in = short_cue && wait > 0 && wait <= 3 && line == 0;
        const std::string seconds = count_in ? std::to_string(int(std::ceil(wait))) : "";
        const float centre = row ? layout::bottomTrack : layout::topTrack;
        // The scores need the whole left side; the track is empty before the first note.
        if (crowd)
            cue.set(fonts.display, seconds, layout::sharedCueX,
                    centre + layout::sharedCueSize * .36f, layout::sharedCueSize, palette.gold);
        else
            cue.set(fonts.display, seconds, layout::scoreX, centre + layout::cueOffset,
                    layout::cueSize, palette.gold);
    }
};

class KaraokeScreen final : public Screen
{
    Context &c;
    std::unique_ptr<SingSession> song;
    VocalBreaks breaks;
    static gfx::Rect pause_row(bool online, int n)
    {
        return {605, (online ? 450.f : 396.f) + float(n) * 112, 710, 92};
    }
    std::vector<Lane> lanes; // one or two
    std::array<k::SungNoteTracker, kMaxSingers> sung_notes;
    std::array<size_t, kMaxSingers> sung_cursor{};
    std::string error, url;
    bool login = false, paused = false, loading = false;
    bool crowd = false; // three or four singers
    bool two = false;   // note tracks, or the lyrics of two
    bool duet = false;  // the tracks have different lyrics
    int choice = 0;
    // Lyrics timing: its small panel is up instead of the menu, and how long the song still
    // runs on so that one can judge it (offline; online it never stops).
    bool timing = false;
    float listen = 0, partyError = 0;
    std::unique_ptr<Screen> partyPanel;
    Inks inks{};
    // A party game's song. The referee reads the scorers; the rest of the screen is the same.
    game::Hud hud;
    mods::ModifierSession local_mods;
    // Mystery Song presentation and recovery state.
    bool mystery_active = false;
    bool mystery_gate = false; // True while showing pre-song clue/reveal overlay
    float mystery_timer = 0.0f;
    float mystery_hold = 0.0f;
    int mystery_retries = 0;
    std::vector<mods::MysteryClue> mystery_clues;
    bool modifiers_permitted() const
    {
        return !online_mode;
    }
    const mods::ModifierConfig &active_mod_config() const
    {
        static const mods::ModifierConfig kDisabled{};
        if (!modifiers_permitted())
            return kDisabled;
        return gaming ? c.party.state.modifiers : c.modifiers;
    }
    bool is_mystery_revealed() const
    {
        if (!modifiers_permitted())
            return true;
        return gaming ? c.party.games.mystery_revealed : c.mystery_revealed;
    }
    void set_mystery_revealed(bool v)
    {
        if (!modifiers_permitted())
            return;
        if (gaming)
            c.party.games.mystery_revealed = v;
        else
            c.mystery_revealed = v;
    }
    const mods::ModifierSession *active_mods() const
    {
        if (!modifiers_permitted())
            return nullptr;
        if (gaming && c.party.games.mod_session)
            return c.party.games.mod_session.get();
        return local_mods.active() ? &local_mods : nullptr;
    }
    int turn = -1; // relay: whose notes and lyrics the one track shows
    int gone = -1; // whose microphone went away, while the menu about it is up
    game::Referee *referee() const
    {
        return c.party.games.referee.get();
    }
    bool gaming = false;
    static constexpr float kListen = 8;
    ui::CoverTile cover;
    Label stage;
    DrawList panel, loading_card, online_rank_list;
    std::uint32_t cover_texture = 0;
    // Online room state (unused offline).
    bool online_mode = false;
    bool online_started = false;
    bool online_done_sent = false;
    bool online_give_up_sent = false;
    int online_round = 0;
    std::int64_t online_start_local_ms = 0;
    std::int64_t online_last_live_ms = 0;
    std::array<std::size_t, kMaxSingers> online_phrase_sent{};
    std::string online_rank_key;
    // The others' singing as lines on the notes (T-070). Two at most, chosen between phrases.
    struct Other
    {
        int seat = 0, place = 0;
        size_t mark = 0;  // colour and letter
        size_t track = 0; // their part
        const k::PreparedSong *notes = nullptr;
        online::LineDelay delay;
    };
    std::vector<Other> others;
    // Their parts' notes, once for each part and difficulty, to light their hits.
    struct OtherSong
    {
        size_t track = 0;
        k::Difficulty difficulty = k::Difficulty::Normal;
        std::unique_ptr<k::PreparedSong> notes;
    };
    std::vector<OtherSong> other_songs;
    std::array<int, 2> shown_others{-1, -1};
    size_t shown_line = SIZE_MAX;
    bool others_on = false;
    // Somebody's pitch has come: from then on "now" stands further right, reached by a glide
    // (0 to 1). Until then, and for older versions that send none, the picture is today's.
    bool others_seen = false;
    float others_shift = 0;
    // A part sung elsewhere but not here, below a single singer's track.
    const k::PreparedSong *slim = nullptr;
    size_t slim_track = 0;
    double slim_median = 0;
    void prepare_others()
    {
        others.clear();
        other_songs.clear();
        shown_others = {-1, -1};
        shown_line = SIZE_MAX;
        slim = nullptr;
        others_on = others_seen = false;
        others_shift = 0;
        if (!online_mode || !c.settings.show_others || !c.online->room().round)
            return;
        const int me = c.online->my_seat();
        for (const auto &singer : c.online->room().round->singers)
        {
            if (singer.seat == me || others.size() >= kOtherInks.size())
                continue;
            Other o;
            o.seat = singer.seat;
            o.place = singer.place;
            o.mark = others.size();
            o.track = size_t(std::max(0, singer.part - 1));
            const auto difficulty = k::Difficulty(std::clamp(singer.difficulty, 0, 2));
            if (o.track >= song->chart.tracks.size())
                continue; // a part this chart doesn't have: the ranking only
            for (const auto &known : other_songs)
                if (known.track == o.track && known.difficulty == difficulty)
                    o.notes = known.notes.get();
            if (o.notes == nullptr)
            {
                other_songs.push_back({o.track, difficulty,
                                       std::make_unique<k::PreparedSong>(
                                           k::prepare_song(song->chart, o.track, difficulty))});
                o.notes = other_songs.back().notes.get();
            }
            others.push_back(o);
        }
        others_on = !others.empty();
        // One singer here and somebody singing the other part: its notes in a slim track.
        if (!crowd && lanes.size() == 1)
            for (const auto &o : others)
                if (o.track != song->parts[lanes.front().singers.front()].track &&
                    o.notes->scorable)
                {
                    slim = o.notes;
                    slim_track = o.track;
                    std::vector<int> pitches;
                    for (const auto &note : slim->notes)
                        pitches.push_back(note.chart_pitch);
                    if (!pitches.empty())
                    {
                        auto mid = pitches.begin() + pitches.size() / 2;
                        std::nth_element(pitches.begin(), mid, pitches.end());
                        slim_median = *mid;
                    }
                    break;
                }
    }
    const online::RemoteSingerState *remote_of(const Other &o) const
    {
        for (const auto &r : c.online->remote_singers())
            if (r.seat == o.seat && r.place == o.place)
                return &r;
        return nullptr;
    }
    const Other *other_of(int seat, int place) const
    {
        for (const auto &o : others)
            if (o.seat == seat && o.place == place)
                return &o;
        return nullptr;
    }
    // Older versions send no pitch: they are in the ranking only, without a mark.
    bool sends_pitch(const online::RankingEntry &e) const
    {
        const Other *o = others_on ? other_of(e.seat, e.place) : nullptr;
        const auto *r = o != nullptr ? remote_of(*o) : nullptr;
        return r != nullptr && r->pitch.any();
    }
    void update_others(float dt, std::int64_t now_ms)
    {
        for (auto &o : others)
        {
            const auto *r = remote_of(o);
            others_seen |= r != nullptr && r->pitch.any();
            std::optional<double> lag;
            // Only while their song runs and their messages come: a pause says nothing about
            // how long the pieces take.
            if (r != nullptr && r->pitch.any() &&
                r->playback == online::LivePlaybackState::playing &&
                now_ms - r->last_heard_ms < 1500)
                lag = song->position - r->pitch.newest_ms() * .001;
            o.delay.update(dt, lag);
        }
        if (others_seen)
            others_shift = c.settings.reduced_motion
                               ? 1.f
                               : std::min(1.f, others_shift + dt / layout::othersGlide);
    }
    // The one directly above and the one directly below the singers here in the ranking, of
    // those who send their pitch; more of one side when the other has none. Chosen anew only
    // between phrases, or when somebody shown stops being there.
    void choose_others(const std::vector<online::RankingEntry> &ranked)
    {
        if (!others_on)
            return;
        const auto usable = [&](const online::RankingEntry &e)
        {
            if (e.local_index >= 0 || e.grey)
                return -1;
            const auto *o = other_of(e.seat, e.place);
            if (o == nullptr)
                return -1;
            const auto *r = remote_of(*o);
            return r != nullptr && r->pitch.any() ? int(o - others.data()) : -1;
        };
        const size_t line = lanes.empty() ? 0 : lanes.front().line;
        bool valid = true;
        for (int shown : shown_others)
            if (shown >= 0)
            {
                const auto *r = remote_of(others[size_t(shown)]);
                valid &= r != nullptr && r->pitch.any();
            }
        if (line == shown_line && valid && shown_others[0] >= 0)
            return;
        shown_line = line;
        std::array<int, 2> pick{-1, -1};
        size_t first = ranked.size(), last = 0;
        for (size_t n = 0; n < ranked.size(); ++n)
            if (ranked[n].local_index >= 0)
            {
                first = std::min(first, n);
                last = n;
            }
        if (first == ranked.size())
            first = last = 0;
        std::array<int, 2> above{-1, -1}, below{-1, -1};
        size_t a = 0, b = 0;
        for (size_t n = first; n-- > 0 && a < 2;)
            if (int u = usable(ranked[n]); u >= 0)
                above[a++] = u;
        for (size_t n = last + 1; n < ranked.size() && b < 2; ++n)
            if (int u = usable(ranked[n]); u >= 0)
                below[b++] = u;
        size_t count = 0;
        if (above[0] >= 0)
            pick[count++] = above[0];
        if (below[0] >= 0)
            pick[count++] = below[0];
        if (count < 2 && above[1] >= 0)
            pick[count++] = above[1];
        if (count < 2 && below[1] >= 0)
            pick[count++] = below[1];
        shown_others = pick;
    }
    void update_cover()
    {
        const bool hide_mystery = mystery_active && !is_mystery_revealed();
        auto texture = (!hide_mystery && c.load_covers) ? c.thumbs.texture(url) : 0;
        if (!loading_card.empty() && texture == cover_texture)
            return;
        cover_texture = texture;
        loading_card.clear();
        ui::Canvas canvas{loading_card, c.fonts, 0, 0};
        if (hide_mystery)
            cover.draw(canvas, {"Mystery Song", "???", {}, 0, {0, .125f, 1, .75f}});
        else
            cover.draw(canvas,
                       {song->chart.title, song->chart.artist, {}, texture, {0, .125f, 1, .75f}});
    }

  public:
    explicit KaraokeScreen(Context &context) : c(context)
    {
        cover.style.theme = karaoke_theme();
        cover.style.title_size = 46;
        cover.style.artist_size = 34;
        cover.set_bounds({600, 175, 720, ui::CoverTile::height_for(720, cover.style)});
    }
    const char *id() const override
    {
        return "karaoke";
    }
    const char *title() const override
    {
        return "Sing";
    }
    const char *hint() const override
    {
        return "";
    }
    void enter() override
    {
        c.voice->set_listening(true);
        c.voice->hold_places(true);
        error.clear();
        gaming = false;
        gone = -1;
        partyError = 0;
        partyPanel.reset();
        login = paused = loading = timing = false;
        listen = 0;
        choice = 0;
        auto &play = c.party.state.game;
        if (play.stage == game::Stage::playing || play.stage == game::Stage::paused)
        {
            // Back from signing in: the same act from its beginning.
            play.interrupt("The song was interrupted");
            play.retry();
            play.go(game::Stage::loading);
        }
        gaming = play.stage == game::Stage::loading;
        std::string bytes;
        if (!c.songs || c.song_id.empty() || !c.songs->read_chart(c.song_id, bytes))
        {
            fail(c.song_id.empty() ? "Choose a song first" : "Can't read this song file");
            return;
        }
        auto chart = k::parse_chart(bytes);
        if (chart.has_fatal() || chart.tracks.empty())
        {
            fail("Can't read this song file");
            return;
        }
        if (chart.youtube_id.empty())
        {
            fail("This song has no YouTube video");
            return;
        }
        if (gaming)
        {
            auto problem = c.party.games.referee_for(c.party.state, chart);
            if (!problem.empty())
            {
                fail(std::move(problem));
                return;
            }
        }
        song = std::make_unique<SingSession>(std::move(chart),
                                             gaming ? c.party.games.parts(play) : c.parts,
                                             c.settings.round_trip_ms * 1000);
        song->set_lyrics_ms(c.settings.lyrics_ms);
        prepare();
        if (lanes.empty())
        {
            fail("Choose a part to sing");
            return;
        }
        url = cover_url(song->chart.youtube_id);
        online_mode = !gaming && c.online && c.online->in_room() && c.online->has_room() &&
                      c.online->room().phase == online::RoomPhase::singing &&
                      c.online->room().round.has_value();
        if (online_mode)
            c.voice->set_listening(false);
        std::vector<bool> tracks(song->chart.tracks.size());
        for (auto &p : song->parts)
            if (p.on && p.track < tracks.size())
                tracks[p.track] = true;
        if (online_mode)
            for (auto &s : c.online->room().round->singers)
                if (s.part > 0 && size_t(s.part) <= tracks.size())
                    tracks[s.part - 1] = true;
        breaks.build(song->chart, tracks, song->position);
        online_started = false;
        online_done_sent = false;
        online_give_up_sent = false;
        online_round = online_mode ? c.online->room().round->round : 0;
        online_start_local_ms = online_mode ? c.online->local_start_time_ms() : 0;
        online_last_live_ms = 0;
        online_phrase_sent.fill(0);
        online_rank_list.clear();
        online_rank_key.clear();
        prepare_others();

        loading_card.clear();
        mystery_active =
            modifiers_permitted() && active_mod_config().has(mods::ModifierId::mystery);
        mystery_gate = false;
        mystery_timer = 0.0f;
        mystery_hold = 0.0f;
        mystery_clues.clear();
        if (mystery_active)
        {
            const auto *info = c.songs ? c.songs->library()->find(c.song_id) : nullptr;
            if (info)
                mystery_clues = mods::build_mystery_clues(*info);
            const int reveal_mode = active_mod_config().mystery.reveal;
            if (reveal_mode == int(mods::MysteryReveal::instant))
            {
                set_mystery_revealed(true);
                mystery_gate = false;
            }
            else if (reveal_mode == int(mods::MysteryReveal::blind_start))
            {
                set_mystery_revealed(false);
                mystery_gate = false;
            }
            else
            {
                // Classic / Gamble: progressive clue countdown before starting playback.
                set_mystery_revealed(false);
                mystery_gate = true;
            }
        }
        else if (modifiers_permitted())
        {
            set_mystery_revealed(true);
        }
        update_cover();
        stage.set(c.fonts.semibold, plain_loading_stage(""), 960, 840, 36, palette.accent2, false);
        if (online_mode && c.online_video_preloaded)
        {
            c.online_video_preloaded = false;
            c.song_video->pause(true);
            loading = c.song_video->state == Playback::loading;
        }
        else
        {
            c.online_video_preloaded = false;
            loading = true;
            c.song_video->open(song->chart.youtube_id, song->seek_s());
            if (online_mode || mystery_gate)
                c.song_video->pause(true);
        }
        log_start();
    }
    void prepare()
    {
        lanes.clear();
        for (auto &tracker : sung_notes)
            tracker.reset();
        sung_cursor.fill(0);
        panel.clear();
        choice = 0;
        paused = timing = false;
        listen = 0;
        gone = turn = -1;
        hud.restart();
        if (modifiers_permitted() && !gaming && song && c.modifiers.any())
        {
            std::array<bool, mods::kMaxPlayers> slots{};
            std::array<std::size_t, mods::kMaxPlayers> tracks{};
            for (std::size_t i = 0; i < mods::kMaxPlayers; ++i)
            {
                slots[i] = song->singers[i].scorer.has_value();
                tracks[i] = song->parts[i].track;
            }
            const auto seed = mods::derive_seed(c.modifiers, c.song_id, 0);
            local_mods.prepare(c.modifiers, song->chart, slots, tracks, seed);
        }
        else
        {
            local_mods.handle_event(mods::LifecycleEvent::reset);
        }
        for (size_t i = 0; i < inks.size(); ++i)
            inks[i] = singer_color(int(i) + 1);
        if (referee() && referee()->relay())
        {
            // One track for all: it goes from singer to singer.
            crowd = two = duet = false;
            lanes.emplace_back();
            const auto slot = size_t(referee()->cast()[size_t(referee()->sections()[0].cast)].slot);
            lanes.front().prepare(*song->singers[slot].scorer, c.fonts.semibold, false);
            lanes.front().singers = {slot};
            follow_turn();
            return;
        }
        if (referee())
            for (size_t i = 0; i < referee()->cast().size(); ++i)
                inks[size_t(referee()->cast()[i].slot)] =
                    hud.ink(c.party.state, c.party.games, int(i));
        const auto singing = std::count_if(song->singers.begin(), song->singers.end(),
                                           [](const Singer &s) { return s.scorer.has_value(); });
        crowd = singing > 2;
        for (size_t i = 0; i < song->singers.size(); ++i)
        {
            if (!song->singers[i].scorer)
                continue;
            // Two singers have a track each, also for the same part.
            auto lane = lanes.end();
            if (crowd)
                lane = std::find_if(
                    lanes.begin(), lanes.end(), [&](const Lane &l)
                    { return song->parts[l.singers.front()].track == song->parts[i].track; });
            if (lane == lanes.end())
            {
                lane = lanes.emplace(lanes.end());
                lane->row = lanes.size() - 1;
                lane->prepare(*song->singers[i].scorer, c.fonts.semibold, crowd);
            }
            lane->singers.push_back(i);
        }
        two = lanes.size() > 1;
        duet = two && song->parts[lanes.front().singers.front()].track !=
                          song->parts[lanes.back().singers.front()].track;
    }
    // Relay: the track, its colour and the lyrics belong to whoever sings next.
    void follow_turn()
    {
        const int now = referee()->section_at(song->picture);
        if (now == turn)
            return;
        turn = now;
        const int cast = referee()->sections()[size_t(now)].cast;
        auto &lane = lanes.front();
        lane.singers = {size_t(referee()->cast()[size_t(cast)].slot)};
        inks[lane.singers.front()] = hud.ink(c.party.state, c.party.games, cast);
        // Cached text in the colour of whoever sang before.
        lane.name.value.clear();
        lane.highlight = lane.shown = SIZE_MAX;
        lane.lyrics.value.clear();
        lane.sung_shown_note = {};
        lane.sung_list.clear();
    }
    int game_singer(size_t slot) const
    {
        return referee() ? referee()->singer_of(int(slot), song->picture) : -1;
    }
    void game_stage(game::Stage to)
    {
        if (gaming)
            c.party.state.game.go(to);
    }
    // Another connected microphone that nobody in this act uses.
    bool other_microphone(size_t slot)
    {
        auto &v = *c.voice;
        v.hold_places(false);
        bool done = false;
        for (int n = 0; n < int(audio::VoiceInput::kInputs) && !done; ++n)
        {
            const int src = n < int(audio::VoiceInput::kLocals)
                                ? audio::VoiceInput::local(size_t(n))
                                : n - int(audio::VoiceInput::kLocals);
            const int user = v.present(src) ? v.singer(src) : -1;
            if (v.present(src) && v.status(src) == audio::VoiceState::connected &&
                (user < 0 || !referee()->sings(user)))
                done = v.assign(src, int(slot));
        }
        v.settle();
        v.hold_places(true);
        return done;
    }
    void log_start() const
    {
        auto &chart = song->chart;
        yt::log::line("sing id=%s GAP=%.2f VIDEOGAP=%.3f BPM=%.3f round_trip_us=%lld lyrics_ms=%d",
                      c.song_id.c_str(), chart.gap_ms, chart.videogap_s, chart.bpm.value_or(0),
                      static_cast<long long>(song->fallback_us), c.settings.lyrics_ms);
    }
    std::span<const char *const> choices() const
    {
        static constexpr const char *offline[] = {"Resume", "Restart", "Lyrics timing",
                                                  "Quit to songs"};
        static constexpr const char *online[] = {"Resume", "Lyrics timing", "Give up"};
        static constexpr const char *partyChoices[] = {"Resume", "Restart", "Lyrics timing",
                                                       "Skip this song"};
        static constexpr const char *gameChoices[] = {"Resume", "Restart", "Lyrics timing",
                                                      "Stop this round"};
        static constexpr const char *goneChoices[] = {"Go on", "Another microphone",
                                                      "Restart the song", "Stop this round"};
        return online_mode                ? std::span<const char *const>(online)
               : gone >= 0                ? goneChoices
               : gaming                   ? gameChoices
               : c.party.state.current.id ? std::span<const char *const>(partyChoices)
                                          : offline;
    }
    int timing_choice() const
    {
        return gone >= 0 ? -1 : online_mode ? 1 : 2;
    }
    void restart_song()
    {
        song->restart();
        if (referee())
            referee()->restart();
        if (gaming && c.party.games.mod_session)
            c.party.games.mod_session->handle_event(mods::LifecycleEvent::restart);
        prepare();
        log_start();
        c.song_video->seek(song->seek_s());
        play_on(true);
        game_stage(game::Stage::playing);
    }
    void play_on(bool on)
    {
        if (!online_mode && !song->draining)
            c.song_video->pause(!on);
    }
    void change_timing(Direction to)
    {
        if (c.settings.move_lyrics(to == Direction::left ? -1 : 1))
            c.settings_changed = true;
        song->set_lyrics_ms(c.settings.lyrics_ms);
    }
    // Judged by the song itself, so it shows little and covers neither notes nor lyrics.
    void timing_panel()
    {
        panel.clear();
        panel.bordered_rect({510, 430, 900, 222}, 42, palette.panel_solid.with_alpha(.92f), 2,
                            palette.accent2.with_alpha(.55f));
        ui::text(panel, c.fonts.semibold, "Lyrics timing", 960, 486, 34, palette.text_muted,
                 gfx::Align::center);
        mics::draw_choice(panel, c, lyrics_timing_words(c.settings.lyrics_ms), 620, 1300, 558, 56,
                          palette.text, 1);
        ui::text(panel, c.fonts.semibold,
                 std::string("Left: earlier     Right: later     ") +
                     karaoke::confirm_name(c.settings) + ": done",
                 960, 620, 29, palette.accent2, gfx::Align::center);
    }
    void send_online_give_up_once()
    {
        if (online_mode && c.online && !online_done_sent && !online_give_up_sent &&
            online_round > 0)
        {
            online_give_up_sent = true;
            c.online->send_give_up(online_round);
        }
    }
    void leave() override
    {
        // Fault #3: any exit from an online song without `done` tells the room we gave up.
        if (online_mode && c.online && c.online->in_room() && c.online->has_room() &&
            c.online->room().phase == online::RoomPhase::singing)
            send_online_give_up_once();
        c.voice->set_listening(false);
        c.voice->hold_places(false);
        c.song_video->close();
        song.reset();
        c.party.games.referee.reset();
        gaming = false;
        mystery_active = false;
        mystery_gate = false;
        mystery_timer = 0.0f;
        mystery_hold = 0.0f;
        mystery_retries = 0;
        mystery_clues.clear();
        local_mods.handle_event(mods::LifecycleEvent::reset);
        panel.clear();
        online_rank_list.clear();
        online_rank_key.clear();
        online_mode = false;
        prepare_others();
    }
    void back()
    {
        send_online_give_up_once();
        c.nav.go_to = true;
        if (gaming)
        {
            c.party.games.stop(c.party.state, error.empty() ? "The host stopped this song" : error);
            c.party.games.page = game::page_for(c.party.state.game);
            c.party.position = 0;
            c.party.dirty = true;
            c.nav.screen_index = kGamesScreen;
        }
        else if (!online_mode && c.party.state.current.id)
        {
            c.party.state.current = {};
            c.party.position = 0;
            c.party.dirty = true;
            c.party.page = party::Page::up;
            c.nav.screen_index = kPartyScreen;
        }
        else
            c.nav.screen_index = online_mode ? kOnlineScreen : kSongBrowserScreen;
    }
    void fail(std::string message)
    {
        // Mystery Song failed-song recovery: automatically try another eligible song without
        // exposing the failed song's identity.
        if (modifiers_permitted() && mystery_active && !gaming && !login && mystery_retries < 3 &&
            c.songs)
        {
            auto lib = c.songs->library();
            if (lib && lib->songs().size() > 1)
            {
                if (!c.song_id.empty())
                    c.mystery_excluded.push_back(c.song_id);
                ++mystery_retries;
                ++c.mystery_roll;
                const auto *next = mods::pick_mystery_song(
                    *lib, c.songs->favourites(), c.modifiers.mystery,
                    mods::derive_seed(c.modifiers, c.song_id, c.mystery_roll), c.mystery_excluded);
                if (next && next->id != c.song_id)
                {
                    c.song_id = next->id;
                    c.mystery_song_id = next->id;
                    c.song_video->close();
                    enter();
                    return;
                }
            }
        }
        if (modifiers_permitted() && local_mods.active())
            local_mods.handle_event(mods::LifecycleEvent::playback_failed);
        if (gaming && c.party.games.mod_session)
            c.party.games.mod_session->handle_event(mods::LifecycleEvent::playback_failed);
        // Fault #3: tell the room immediately when the video fails so others do not wait.
        send_online_give_up_once();
        error = std::move(message);
        loading = false;
        menu();
    }
    void menu()
    {
        panel.clear();
        panel.rounded_rect({0, 0, 1920, 1080}, 0, palette.background_top.with_alpha(.72f));
        panel.bordered_rect({390, 210, 1140, 660}, 42, palette.panel_solid, 2,
                            palette.accent2.with_alpha(.55f));
        auto text = [&](std::string_view v, float y, float size, Color ink)
        { ui::text(panel, c.fonts.display, v, 960, y, size, ink, gfx::Align::center); };
        if (!error.empty())
        {
            // The longest reason ("... for this account") is wider than the panel at 48 px.
            float size = 48;
            if (c.fonts.display.font != nullptr)
            {
                const float wide = c.fonts.display.measure(error, size);
                if (wide > 1060)
                    size = std::max(34.0f, size * 1060 / wide);
            }
            text(error, 480, size, palette.text);
            std::string buttons =
                login ? std::string(karaoke::confirm_name(c.settings)) + " to sign in      " : "";
            text(buttons + karaoke::back_name(c.settings) +
                     (gaming                     ? " to return to the game"
                      : c.party.state.current.id ? " to skip"
                                                 : " to return to songs"),
                 615, 34, palette.accent2);
            return;
        }
        if (gone >= 0)
        {
            const auto &who = referee()->cast()[size_t(gone)];
            const bool back = c.voice->state(size_t(who.slot)) == audio::VoiceState::connected;
            const auto name = c.party.state.name(who.id);
            game::art::label(panel, c.fonts.display,
                             back ? name + " is connected again" : name + "'s microphone is gone",
                             960, 316, 50, 1040, palette.text, gfx::Align::center);
            ui::text(panel, c.fonts.regular, "What was missed counts for nobody.", 960, 366, 28,
                     palette.text_muted, gfx::Align::center);
        }
        else
            text(online_mode ? "Online song" : "Paused", 340, 68, palette.text);
        if (online_mode)
        {
            ui::text(panel, c.fonts.regular, "The song keeps playing for everyone in the room.",
                     960, 398, 28, palette.text_muted, gfx::Align::center);
        }
        if ((gaming && gone < 0) || c.party.state.current.id)
            text(std::string(ui::button_name(ui::Button::r1)) + "   Party controls", 396, 31,
                 palette.accent2);
        const auto items = choices();
        for (int n = 0; n < int(items.size()); ++n)
        {
            const auto r = pause_row(online_mode, n);
            const bool focused = n == choice;
            const bool value = n == timing_choice();
            draw_menu_button(panel, c.fonts, r,
                             value ? std::string(items[n]) + ": " +
                                         lyrics_timing_words(c.settings.lyrics_ms)
                                   : items[n],
                             focused ? 1.0f : 0.0f, 40.0f, !c.settings.reduced_motion);
            if (value && focused)
                for (float side : {-1.f, 1.f})
                {
                    const float tip = r.cx() + side * 326, back = tip - side * 14;
                    panel.line(tip, r.cy(), back, r.cy() - 16, 6, palette.on_accent);
                    panel.line(tip, r.cy(), back, r.cy() + 16, 6, palette.on_accent);
                }
        }
    }
    void update(const InputFrame &in, float dt, ui::Feedback &feedback) override
    {
        bool cancel = in.is_pressed(Action::back), accept = in.is_pressed(Action::confirm),
             options = in.is_pressed(Action::menu);
        auto &video = *c.song_video;
        // Keep the same paused video, scorer and microphone bindings while the host
        // edits later songs. This panel has no route that opens another player.
        if (partyPanel)
        {
            partyPanel->update(in, dt, feedback);
            if (c.nav.go_to || options)
            {
                c.nav.go_to = false;
                partyPanel.reset();
                menu();
            }
            return;
        }
        if (paused && !timing && gone < 0 && c.party.performing() &&
            in.is_pressed(Action::page_next))
        {
            c.party.page = party::Page::dashboard;
            partyPanel = make_party_screen(c);
            partyPanel->enter();
            return;
        }
        if (!error.empty())
        {
            if (c.party.state.current.id && c.party.state.options.automatic && !login &&
                (partyError += dt) > 5)
            {
                back();
                return;
            }
            if (cancel)
                back();
            else if (login && accept)
                c.nav.start_login = true;
            return;
        }
        if (loading && cancel)
        {
            back();
            return;
        }
        if (paused && timing)
        {
            if (in.nav == Direction::left || in.nav == Direction::right)
            {
                // No sound of ours: the song is what one listens to.
                change_timing(in.nav);
                timing_panel();
                listen = kListen;
                play_on(true);
            }
            else if (accept || cancel)
            {
                timing = false;
                listen = 0;
                play_on(false);
                menu();
                feedback.play(audio::Cue::back);
            }
            else if (options)
            {
                paused = timing = false;
                listen = 0;
                panel.clear();
                play_on(true);
            }
            else if (listen > 0 && !video.buffering)
            {
                listen -= dt;
                if (listen <= 0)
                    play_on(false);
            }
        }
        else if (paused && gone >= 0)
        {
            const auto slot = size_t(referee()->cast()[size_t(gone)].slot);
            const bool there = c.voice->state(slot) == audio::VoiceState::connected;
            const int last = int(choices().size()) - 1, old = choice;
            if (in.target >= 0 && in.target <= last)
                choice = in.target;
            if (in.nav == Direction::down || in.nav == Direction::up)
                choice = (choice + (in.nav == Direction::down ? 1 : last)) % (last + 1);
            if (choice != old)
                feedback.play(audio::Cue::select);
            menu(); // it says when the microphone is back
            if (accept && choice == 3)
            {
                back();
                return;
            }
            if (accept && choice == 2)
                restart_song();
            else if (accept && choice == 1 && !other_microphone(slot))
                c.toasts.push(ui::StatusKind::warning, "No other microphone is free");
            else if ((accept && choice <= 1) || cancel || options)
            {
                // Without the microphone the song may go on as well: its notes are left out.
                if (!there && choice == 1)
                    c.toasts.push(ui::StatusKind::success, "Another microphone takes over");
                gone = -1;
                choice = 0;
                paused = false;
                panel.clear();
                play_on(true);
                game_stage(game::Stage::playing);
            }
        }
        else if (paused)
        {
            const int last = int(choices().size()) - 1;
            if (in.target >= 0 && in.target <= last && choice != in.target)
            {
                choice = in.target;
                menu();
            }
            const bool sideways = in.nav == Direction::left || in.nav == Direction::right;
            if (choice == timing_choice() && (accept || sideways))
            {
                if (sideways)
                    change_timing(in.nav);
                timing = true;
                listen = kListen;
                timing_panel();
                play_on(true);
                accept = false;
            }
            else if (in.nav == Direction::down || in.nav == Direction::up)
            {
                choice = (choice + (in.nav == Direction::down ? 1 : last)) % (last + 1);
                menu();
                feedback.play(audio::Cue::select);
            }
            if (accept && choice == last)
            {
                send_online_give_up_once();
                back();
                return;
            }
            if (!timing && (accept || cancel || options))
            {
                if (!online_mode && accept && choice == 1)
                    restart_song();
                paused = false;
                panel.clear();
                play_on(true);
                game_stage(game::Stage::playing);
                if (modifiers_permitted() && local_mods.active())
                    local_mods.handle_event(mods::LifecycleEvent::resume);
                if (gaming && c.party.games.mod_session)
                    c.party.games.mod_session->handle_event(mods::LifecycleEvent::resume);
            }
        }
        else if (!loading && !song->draining && (options || cancel))
        {
            paused = true;
            choice = 0;
            if (!online_mode)
                video.pause(true);
            game_stage(game::Stage::paused);
            if (modifiers_permitted() && local_mods.active())
                local_mods.handle_event(mods::LifecycleEvent::pause);
            if (gaming && c.party.games.mod_session)
                c.party.games.mod_session->handle_event(mods::LifecycleEvent::pause);
            menu();
        }
        if (!song->draining)
            video.update();
        if (video.state == Playback::failed)
        {
            const VideoFailure reason = classify_video_failure(video.detail, c.service.signed_in());
            login = reason == VideoFailure::login_required;
            c.youtube_wants_sign_in = login;
            fail(video_failure_text(reason));
            return;
        }
        if (video.state == Playback::loading)
        {
            update_cover();
            stage.set(c.fonts.semibold, plain_loading_stage(video.detail), 960, 840, 36,
                      palette.accent2, false);
            return;
        }
        loading = false;
        if (video.state == Playback::ready)
            c.youtube_wants_sign_in = false;
        if (modifiers_permitted() && mystery_gate && !paused)
        {
            video.pause(true);
            const float reveal_s = float(std::max(1, active_mod_config().mystery.reveal_s));
            if (!is_mystery_revealed())
            {
                mystery_timer += dt;
                if (accept || mystery_timer >= reveal_s)
                {
                    set_mystery_revealed(true);
                    mystery_hold = 0.0f;
                    feedback.play(audio::Cue::reveal);
                }
            }
            else
            {
                mystery_hold += dt;
                if (accept || mystery_hold >= 1.4f)
                {
                    mystery_gate = false;
                    video.pause(false);
                    game_stage(game::Stage::playing);
                }
            }
            return;
        }
        if (modifiers_permitted() && mystery_active && !is_mystery_revealed() &&
            active_mod_config().mystery.reveal == int(mods::MysteryReveal::blind_start))
        {
            const double reveal_at = double(std::max(3, active_mod_config().mystery.reveal_s));
            if (song && song->position >= reveal_at)
                set_mystery_revealed(true);
        }
        if (!paused)
            game_stage(game::Stage::playing);
        if (online_mode && !online_started)
        {
            const std::int64_t now_ms = online::steady_now_ms();
            if (online_start_local_ms > 0 && now_ms < online_start_local_ms)
            {
                video.pause(true);
                const int wait_s = static_cast<int>((online_start_local_ms - now_ms + 999) / 1000);
                stage.set(c.fonts.semibold, "Starting in " + std::to_string(wait_s) + "…",
                          layout::middle, layout::bufferY, layout::bufferSize, palette.gold);
                return;
            }
            online_started = true;
            c.voice->set_listening(true);
            if (online_start_local_ms > 0 && now_ms - online_start_local_ms > 250)
                video.seek(song->seek_s() + double(now_ms - online_start_local_ms) / 1000.0);
            video.pause(false);
            stage.set(c.fonts.semibold, "", layout::middle, layout::bufferY, layout::bufferSize,
                      palette.text);
            return;
        }
        auto now = c.voice->now_us();
        std::array<VoiceBatch, kMaxSingers> batches;
        for (size_t i = 0; i < kMaxSingers; ++i)
        {
            auto src = c.voice->source(i);
            batches[i] = {c.voice->state(i), c.voice->frames(i), src, c.voice->generation(src),
                          c.voice->delay(src, c.settings.round_trip_ms)};
        }
        bool running = (online_mode || !paused || listen > 0) && !video.buffering;
        bool was_draining = song->draining;
        song->set_lyrics_ms(c.settings.lyrics_ms);
        song->update(now, video.clock_s, running, video.state == Playback::ended, batches, c.bleed);
        if (modifiers_permitted() && !gaming && local_mods.active() && running && !song->finished)
        {
            std::array<const k::Scorer *, mods::kMaxPlayers> sc{};
            std::array<double, mods::kMaxPlayers> heard{};
            for (std::size_t i = 0; i < mods::kMaxPlayers; ++i)
            {
                local_mods.set_slot_protected(i, batches[i].state == audio::VoiceState::none);
                const auto &one = song->singers[i];
                heard[i] = std::max(one.framed, one.advanced - 3.0);
                if (one.scorer)
                    sc[i] = &*one.scorer;
            }
            if (breaks.at(song->picture))
                local_mods.handle_event(mods::LifecycleEvent::instrumental_break);
            local_mods.update(sc, song->position, heard, dt);
        }
        if (gaming && !song->finished)
        {
            c.party.games.judge(*song, batches);
            hud.update(c.party.state, c.party.games, song->picture, dt, c.settings.reduced_motion,
                       feedback);
            if (referee()->relay())
                follow_turn();
            for (auto &news : referee()->news())
                if (news.event == game::Referee::Event::lost && !paused && !song->draining)
                {
                    // A cable or a battery is nobody's fault: the song waits.
                    gone = news.cast;
                    paused = true;
                    choice = 0;
                    video.pause(true);
                    game_stage(game::Stage::paused);
                    menu();
                    feedback.play(audio::Cue::notify);
                }
        }
        if (c.party.performing())
            c.party.position = int(std::clamp(song->position, 0., 86400.));
        if (song->draining && !was_draining)
            video.pause(true);
        if (online_mode && c.online)
            update_online_sync(video.buffering, dt);
        if (song->finished)
        {
            if (modifiers_permitted())
                set_mystery_revealed(true);
            c.results = collect_results(c.song_id, *song, batches);
            const bool partySong = !online_mode && c.party.state.current.id;
            const bool local_mods_active =
                !online_mode && !gaming && c.modifiers.excludes_standard_records();
            if (gaming)
            {
                // Only whole songs sung undisturbed are ordinary performances. Parts of a song
                // and broken ones never reach the records.
                const std::size_t prev_recs = c.party.state.challenge_records.size();
                const auto full = c.party.games.complete(
                    c.party.state, *song, batches, int(std::clamp(song->position, 0., 86400.)));
                if (c.party.state.modifiers.any() &&
                    c.party.state.challenge_records.size() > prev_recs)
                {
                    for (std::size_t ri = prev_recs; ri < c.party.state.challenge_records.size();
                         ++ri)
                        c.challenge_presets.record_result(c.party.state.challenge_records[ri]);
                    if (!c.data_root.empty())
                    {
                        k::PosixFileSystem fs;
                        c.challenge_presets.save(fs, c.data_root + "/challenges.dat");
                    }
                }
                std::erase_if(c.results.singers,
                              [&](auto &r)
                              {
                                  return std::none_of(full.begin(), full.end(), [&](auto &p)
                                                      { return p.slot + 1 == r.number; });
                              });
                if (!full.empty() && !c.party.state.modifiers.excludes_standard_records())
                    c.high_scores.record(c.results, std::time(nullptr));
                c.party.games.page = game::page_for(c.party.state.game);
                c.party.dirty = true;
                c.party.position = 0;
            }
            else if (local_mods_active)
            {
                std::array<const k::Scorer *, mods::kMaxPlayers> sc{};
                for (std::size_t i = 0; i < mods::kMaxPlayers; ++i)
                    if (song->singers[i].scorer)
                        sc[i] = &*song->singers[i].scorer;
                local_mods.finish(sc);
                c.results.challenge_mode = true;
                c.results.modifiers = c.modifiers;
                const std::int64_t when = std::time(nullptr);
                for (auto &r : c.results.singers)
                {
                    const std::size_t slot = std::size_t(std::clamp(r.number - 1, 0, 3));
                    const auto &mp = local_mods.player(slot);
                    if (!mp.active)
                        continue;
                    r.challenge_score =
                        int(std::min<std::int64_t>(mp.challenge_points, 1000000000LL));
                    r.challenge_accuracy = mp.challenge_accuracy();
                    r.best_combo = mp.best_combo;
                    r.perfect_notes = mp.perfect_notes;
                    r.total_eligible_notes = mp.total_eligible_notes;
                    r.fever_accuracy_pct = mp.fever_accuracy_pct();
                    r.lives_left = mp.lives;
                    r.max_lives = mp.max_lives;
                    r.survived = !mp.eliminated;

                    const int pid =
                        partySong ? c.party.state.current.slots[slot].id : c.party.local[slot];
                    if (const auto *prev = c.challenge_presets.best_for(pid, c.song_id, c.modifiers,
                                                                        int(r.part.difficulty)))
                        r.challenge_best = prev->challenge_score;
                    mods::ChallengeRecord rec;
                    rec.player_id = pid;
                    rec.song_id = c.song_id;
                    rec.config_hash = c.modifiers.config_hash();
                    rec.enabled_mask = c.modifiers.enabled_mask;
                    rec.difficulty = int(r.part.difficulty);
                    rec.scoring_version = mods::kModifierScoringVersion;
                    rec.challenge_score = r.challenge_score;
                    rec.standard_accuracy = mp.standard_accuracy();
                    rec.best_combo = mp.best_combo;
                    rec.perfect_notes = mp.perfect_notes;
                    rec.survived = !mp.eliminated;
                    rec.when = when;
                    r.challenge_pb = c.challenge_presets.record_result(rec);
                    if (partySong || c.party.state.live)
                    {
                        c.party.state.challenge_records.push_back(rec);
                        if (c.party.state.challenge_records.size() > mods::kMaxChallengeRecords)
                            c.party.state.challenge_records.erase(
                                c.party.state.challenge_records.begin());
                        c.party.dirty = true;
                    }
                }
                if (!c.data_root.empty())
                {
                    k::PosixFileSystem fs;
                    c.challenge_presets.save(fs, c.data_root + "/challenges.dat");
                }
            }
            else if (!partySong || !c.party.state.current.unscored)
                c.high_scores.record(c.results, std::time(nullptr));
            if (!online_mode && !gaming)
                c.party.finished(c, int(std::clamp(song->position, 0., 86400.)));
            if (online_mode && c.online && !online_done_sent)
            {
                online_done_sent = true;
                std::vector<std::pair<int, int>> place_scores;
                for (size_t i = 0; i < song->singers.size(); ++i)
                {
                    if (song->singers[i].scorer)
                        place_scores.push_back(
                            {static_cast<int>(i) + 1, song->singers[i].scorer->result().score});
                }
                c.online->send_done(online_round, place_scores);
                populate_online_results_fallback();
            }
            const auto route = c.party.championships.on_song_finished(
                c.party.state, c.party.games, online_mode, gaming, partySong,
                int(std::clamp(song->position, 0., 86400.)));
            if (route == champ::PostSongRoute::championship ||
                route == champ::PostSongRoute::games_next_act ||
                route == champ::PostSongRoute::games_interrupted)
                c.party.dirty = true;
            c.nav.go_to = true;
            switch (route)
            {
            case champ::PostSongRoute::championship:
                c.nav.screen_index = kChampionshipScreen;
                break;
            case champ::PostSongRoute::games_next_act:
            case champ::PostSongRoute::games_interrupted:
            case champ::PostSongRoute::games_results:
                c.nav.screen_index = kGamesScreen;
                break;
            case champ::PostSongRoute::party:
                c.nav.screen_index = kPartyScreen;
                break;
            case champ::PostSongRoute::results:
                c.nav.screen_index = kResultsScreen;
                break;
            }
            c.songs->mark_played(c.song_id);
            for (size_t i = 0; i < song->singers.size(); ++i)
            {
                auto &s = song->singers[i];
                if (!s.scorer)
                    continue;
                c.timing_reports.add(int(i) + 1, s.scorer->song(), std::move(s.sung));
                const auto &b = s.bleed;
                yt::log::line(
                    "sing singer=%zu source=%s delay_ms=%lld score=%d used=%zu dropped=%zu "
                    "late=%zu leak=%.1f learned=%d "
                    "threshold=%.1f..%.1f accepted=%u accepted_median_db=%d rejected=%u "
                    "rejected_median_db=%d spectrum_rejected=%u",
                    i + 1, audio::VoiceInput::kind(batches[i].source),
                    static_cast<long long>(s.round_trip_us / 1000), s.scorer->result().score,
                    s.used, s.dropped, s.late, b.leak, int(b.learned), b.low, b.high,
                    b.accepted.count(), b.accepted.percentile(50), b.rejected.count(),
                    b.rejected.percentile(50), b.suppressed);
            }
        }
        stage.set(c.fonts.semibold,
                  video.buffering && !paused && !song->draining ? "Buffering…" : "", layout::middle,
                  layout::bufferY, layout::bufferSize, palette.text);
        const bool hide_sung_pitch = active_mods() &&
                                     active_mods()->schedule().notes_hidden_at(song->picture) &&
                                     !active_mods()->schedule().live_trail_visible(song->picture);
        const bool show_sung =
            c.settings.note_names == NoteNames::song_and_sung && !hide_sung_pitch;
        if (show_sung)
        {
            for (size_t i = 0; i < song->singers.size(); ++i)
            {
                const auto &s = song->singers[i];
                if (!s.scorer)
                    continue;
                if (batches[i].state != audio::VoiceState::connected)
                {
                    sung_notes[i].reset();
                    sung_cursor[i] = s.used;
                    continue;
                }
                const auto &prepared = s.scorer->song();
                const auto tol = prepared.config.tolerance_for(prepared.difficulty);
                size_t start = sung_cursor[i];
                if (s.used > s.trail.size() && start < s.used - s.trail.size())
                    start = s.used - s.trail.size();
                for (size_t j = start; j < s.used; ++j)
                {
                    const auto &p = s.trail[j % s.trail.size()];
                    if (p.valid)
                    {
                        const auto *target = k::note_at(prepared.notes, p.song_s);
                        sung_notes[i].update(p.song_s, p.chart_pitch, target, tol);
                    }
                    else
                    {
                        sung_notes[i].silence(p.song_s);
                    }
                }
                sung_cursor[i] = s.used;
                sung_notes[i].silence(song->position - double(s.round_trip_us) * 1e-6);
            }
        }
        for (auto &lane : lanes)
        {
            const float y = centre(lane);
            std::array<Board::Row, kMaxSingers> rows;
            for (size_t n = 0; n < lane.singers.size(); ++n)
            {
                const auto i = lane.singers[n];
                const auto sung = show_sung ? sung_notes[i].current() : k::SungNoteDisplay{};
                const int who = game_singer(i);
                rows[n] = {c.party.state.current.unscored ? -1
                           : who >= 0                     ? referee()->points(who)
                                      : song->singers[i].scorer->running_score(),
                           status(i, batches[i]), sung.name(false), sung.relation};
            }
            if (crowd)
                lane.board.set(c.fonts, lane.singers, rows, y, inks);
            else
            {
                const auto i = lane.singers.front();
                const float sx = show_sung ? layout::soloScoreWithNoteX : layout::scoreX;
                const float score_sz =
                    show_sung ? layout::soloScoreWithNoteSize : layout::scoreSize;
                const int who = game_singer(i);
                auto pid = online_mode                ? 0
                           : who >= 0                 ? referee()->cast()[size_t(who)].id
                           : c.party.state.current.id ? c.party.state.current.slots[i].id
                                                      : c.party.local[i];
                auto *player = c.party.state.player(pid);
                auto name = player ? c.fonts.semibold.font->fit(player->name, layout::nameSize, 240)
                                   : "SINGER " + std::to_string(i + 1);
                lane.name.set(c.fonts.semibold, name, sx, y + layout::nameOffset, layout::nameSize,
                              gaming   ? inks[i]
                              : player ? singer_color(player->color + 1)
                                       : inks[i]);
                // A part of a song is worth what was right of it, not a share of 10 000.
                lane.score.set(c.fonts.display,
                               rows[0].score < 0 ? ""
                               : gaming && referee() && referee()->relay()
                                   ? std::to_string(rows[0].score / 100) + "%"
                                   : std::to_string(rows[0].score),
                               sx, y + layout::scoreOffset, score_sz, palette.text);
                lane.status.set(c.fonts.semibold, rows[0].status, sx, y + layout::statusOffset,
                                layout::statusSize, palette.gold);
                lane.set_sung(c.fonts, inks[i], rows[0].note, rows[0].relation, y);
            }
            if (!lane.row || duet)
                lane.update_lyrics(*song, c.fonts, two, duet, crowd,
                                   c.settings.countdowns && !breaks.at(song->picture) && !duet &&
                                       !online_mode && !hud.announcing(),
                                   inks, active_mods() ? &active_mods()->schedule() : nullptr);
        }
    }
    std::string_view status(size_t i, const VoiceBatch &batch) const
    {
        const auto &s = song->singers[i];
        return batch.state == audio::VoiceState::muted ? "Mic muted"
               : batch.state == audio::VoiceState::none
                   ? (batch.source >= 0 ? "Phone away" : "No mic")
               : song->position < s.word_until ? s.word
                                               : "";
    }
    static float centre(const Lane &lane)
    {
        return lane.row ? layout::bottomTrack : layout::topTrack;
    }
    void update_online_sync(bool buffering, float dt)
    {
        const std::int64_t now_ms = online::steady_now_ms();
        update_others(dt, now_ms);
        const int pos_ms = std::max(0, static_cast<int>(std::llround(song->position * 1000.0)));
        for (size_t i = 0; i < song->singers.size(); ++i)
        {
            if (song->singers[i].scorer)
                c.online->record_local_score(static_cast<int>(i) + 1, pos_ms,
                                             song->singers[i].scorer->running_score());
        }
        const std::int64_t period_ms = buffering ? 5000 : 500;
        if (!song->finished &&
            (online_last_live_ms == 0 || now_ms - online_last_live_ms >= period_ms))
        {
            online_last_live_ms = now_ms;
            std::vector<online::LiveSingerOut> out;
            // The pitch goes up to the moment that all own singers' voices have reached
            // (PitchGrid::sealed), and so does `pos`: the score holds up to there as well.
            std::int64_t sealed = PitchGrid::kNoSlot;
            for (const auto &s : song->singers)
                if (s.scorer)
                    sealed = sealed == PitchGrid::kNoSlot ? s.grid.sealed
                                                          : std::min(sealed, s.grid.sealed);
            const bool with_pitch = sealed != PitchGrid::kNoSlot && sealed >= 0;
            const int live_pos = with_pitch ? int(sealed * PitchGrid::kStepMs) : pos_ms;
            for (size_t i = 0; i < song->singers.size(); ++i)
            {
                const auto &s = song->singers[i];
                if (!s.scorer)
                    continue;
                online::LiveSingerOut ls;
                ls.place = static_cast<int>(i) + 1;
                ls.score = s.scorer->running_score();
                const auto finished = s.scorer->finished_phrases();
                for (size_t li = online_phrase_sent[i];
                     li < finished.size() && ls.phrases.size() < 4; ++li)
                {
                    ls.phrases.push_back(
                        {static_cast<int>(finished[li].phrase),
                         std::clamp(static_cast<int>(std::lround(finished[li].accuracy * 100.0)), 0,
                                    100)});
                }
                online_phrase_sent[i] = finished.size();
                // What the gate let through as the singer's own voice, every 50 ms. The client
                // sends each value once (LivePitchSender).
                if (with_pitch)
                    s.grid.recent(sealed, online::LivePitchSender::kMostKept, ls.pitch);
                out.push_back(std::move(ls));
            }
            c.online->send_live(online_round, live_pos,
                                buffering ? online::LivePlaybackState::stalled
                                          : online::LivePlaybackState::playing,
                                out);
        }
        rebuild_online_ranking(now_ms, pos_ms);
    }
    void rebuild_online_ranking(std::int64_t now_ms, int local_pos_ms)
    {
        if (!c.online || !c.online->has_room())
        {
            online_rank_list.clear();
            online_rank_key.clear();
            return;
        }
        std::array<int, online::kMaxLocalSingers> local_scores{};
        std::array<bool, online::kMaxLocalSingers> local_active{};
        std::array<std::string, online::kMaxLocalSingers> local_names{};
        const auto &od = c.online->online_data();
        for (size_t i = 0; i < kMaxSingers; ++i)
        {
            if (song->singers[i].scorer)
            {
                local_active[i] = true;
                local_scores[i] = song->singers[i].scorer->running_score();
            }
            local_names[i] = online::format_name(od.names[i], static_cast<int>(i) + 1);
        }
        const auto all_ranked =
            c.online->build_ranking(now_ms, local_pos_ms, local_scores, local_active, local_names);
        choose_others(all_ranked);
        std::vector<online::RankingEntry> remote_rows;
        for (const auto &entry : all_ranked)
        {
            if (entry.local_index < 0)
                remote_rows.push_back(entry);
        }
        if (remote_rows.size() > 7)
            remote_rows.resize(7);

        std::string key;
        for (const auto &r : remote_rows)
            key += std::to_string(r.rank) + "|" + r.name + "|" + std::to_string(r.score) + "|" +
                   (r.grey ? "1" : "0") + (sends_pitch(r) ? "p;" : ";");
        key += others_seen ? "seen" : "";
        if (key == online_rank_key)
            return;
        online_rank_key = std::move(key);
        online_rank_list.clear();
        if (remote_rows.empty())
            return;

        // Compact right-edge panel in the clear middle band (y = 379..701) so it never covers
        // lyrics, notes, local scores or messages for 1..4 singers in solos or duets, using
        // TV-readable 26-28 px text (docs/UI.md).
        constexpr float row_h = 42.0f;
        constexpr float pad = 14.0f;
        const float box_h = pad * 2.0f + float(remote_rows.size()) * row_h;
        const Rect box{1494.0f, 540.0f - box_h * 0.5f, 390.0f, box_h};
        online_rank_list.rounded_rect(box, 18.0f, palette.background_top.with_alpha(0.78f));
        online_rank_list.bordered_rect(box, 18.0f, Color{0, 0, 0, 0}, 1.5f,
                                       palette.text_muted.with_alpha(0.28f));
        for (size_t i = 0; i < remote_rows.size(); ++i)
        {
            const auto &r = remote_rows[i];
            const float y = box.y + pad + float(i) * row_h + 29.0f;
            const Color ink = r.grey ? palette.text_muted.with_alpha(0.55f) : palette.text;
            const Color num_ink =
                r.grey ? palette.text_muted.with_alpha(0.45f) : palette.text_muted;
            // Rank number, name, and score; with the others' lines on, the mark and colour of
            // each line beside its name.
            ui::text(online_rank_list, c.fonts.semibold, std::to_string(r.rank), box.x + 18.0f, y,
                     26.0f, num_ink);
            const Other *other = sends_pitch(r) ? other_of(r.seat, r.place) : nullptr;
            const float name_x = others_seen ? layout::rankNameX : 50.0f;
            const float name_w = others_seen ? layout::rankNameWidth : 224.0f;
            if (other != nullptr)
                draw_other_mark(online_rank_list, c.fonts, other->mark, box.x + layout::rankMarkX,
                                y - 9.0f);
            const std::string name =
                c.fonts.regular.font ? c.fonts.regular.font->fit(r.name, 26.0f, name_w) : r.name;
            ui::text(online_rank_list, c.fonts.regular, name, box.x + name_x, y, 26.0f, ink);
            ui::text(online_rank_list, c.fonts.semibold, std::to_string(r.score),
                     box.x + box.w - 16.0f, y, 27.0f, ink, gfx::Align::right);
        }
    }
    void populate_online_results_fallback()
    {
        c.results.online.clear();
        if (!c.online || !c.online->has_room())
            return;
        const auto &room = c.online->room();
        const int my_seat = c.online->my_seat();
        const auto &od = c.online->online_data();
        for (size_t i = 0; i < song->singers.size(); ++i)
        {
            if (!song->singers[i].scorer)
                continue;
            OnlineResultEntry row;
            row.seat = my_seat;
            row.place = static_cast<int>(i) + 1;
            row.local_index = static_cast<int>(i);
            row.name = online::format_name(od.names[i], static_cast<int>(i) + 1);
            row.score = song->singers[i].scorer->result().score;
            row.done = true;
            c.results.online.push_back(std::move(row));
        }
        const auto &remotes = c.online->remote_singers();
        // Those who sing this song, not all who are in the room.
        for (const auto &singer :
             room.round ? room.round->singers : std::vector<online::RoundSinger>{})
        {
            if (singer.seat == my_seat)
                continue;
            const auto *seat = room.find_console(singer.seat);
            OnlineResultEntry row;
            row.seat = singer.seat;
            row.place = singer.place;
            row.local_index = -1;
            row.name = "Singer " + std::to_string(singer.place);
            if (seat != nullptr)
                for (const auto &known : seat->singers)
                    if (known.place == singer.place)
                        row.name = online::format_name(known.name, known.place);
            for (const auto &rem : remotes)
                if (rem.seat == singer.seat && rem.place == singer.place)
                    row.score = rem.score;
            row.done = seat != nullptr && seat->online;
            c.results.online.push_back(std::move(row));
        }
        std::stable_sort(c.results.online.begin(), c.results.online.end(),
                         [](const OnlineResultEntry &a, const OnlineResultEntry &b)
                         {
                             if (a.score != b.score)
                                 return a.score > b.score;
                             return a.name < b.name;
                         });
        if (c.results.online.size() > 8)
            c.results.online.resize(8);
        for (size_t i = 0; i < c.results.online.size(); ++i)
        {
            if (i > 0 && c.results.online[i].score == c.results.online[i - 1].score)
                c.results.online[i].rank = c.results.online[i - 1].rank;
            else
                c.results.online[i].rank = static_cast<int>(i) + 1;
        }
        if (!c.online->in_room())
            c.results.online_note = "Connection dropped — showing last known scores";
    }
    void draw_labels(gfx::RenderBackend &r) const override
    {
        if (partyPanel || !error.empty() || mystery_gate)
            return;
        if (!loading)
        {
            for (const auto &lane : lanes)
                lane.render(r);
            if (!online_rank_list.empty())
                r.draw(online_rank_list);
        }
        if (!stage.list.empty())
            r.draw(stage.list);
    }
    void draw_lane(DrawList &list, const Lane &lane) const;
    void draw_voice(DrawList &list, const Lane &lane) const;
    void draw_voices(DrawList &list, const Lane &lane) const;
    void draw_others(DrawList &list, size_t track, float y, float left, double median,
                     float step) const;
    void draw_slim(DrawList &list) const;
    float now_x() const
    {
        const float today = crowd ? layout::sharedNowX : layout::nowX;
        if (!others_seen)
            return today;
        const float later = crowd ? layout::othersSharedNowX : layout::othersNowX;
        return today + (later - today) * float(tween::cubic_in_out(others_shift));
    }
    float x(double t) const
    {
        return now_x() + float(t - song->picture) * layout::pixelsPerSecond;
    }
    void draw(const Context &, Frame &frame) const override;
};

void KaraokeScreen::draw_lane(DrawList &list, const Lane &lane) const
{
    const auto &first = *song->singers[lane.singers.front()].scorer;
    const bool shared = lane.singers.size() > 1;
    const float y = centre(lane);
    const float left = crowd ? layout::sharedLeft : layout::trackLeft;
    const float half = crowd ? layout::sharedHalf : layout::trackHalf;
    const auto own = shared ? palette.text : inks[lane.singers.front()];
    const bool show_bar_names = c.settings.note_names != NoteNames::off;
    list.push_clip({left, y - half, layout::trackLeft + layout::trackWidth - left, 2 * half});
    auto &notes = first.song().notes;
    for (size_t n = 0; n < notes.size(); ++n)
    {
        auto &note = notes[n];
        if (note.start_s > song->picture + 3)
            break;
        if (note.end_s < song->picture - 1.4)
            continue;
        auto type = note.type;
        bool rap = type == k::NoteType::Rap || type == k::NoteType::RapGolden;
        bool free = type == k::NoteType::Freestyle;
        const bool golden =
            type == k::NoteType::Golden || type == k::NoteType::RapGolden ||
            (active_mods() && active_mods()->schedule().golden_fever_at(note.start_s));
        // Disappearing Notes: hide target note bar and name so no shadow/glow leaks pitch.
        if (active_mods() && active_mods()->schedule().notes_hidden_at(song->picture))
            continue;
        // Relay: the notes after a change already have the next singer's colour.
        const int owner = turn >= 0 && referee() ? referee()->owner(n) : -1;
        const auto ink = owner >= 0 ? hud.ink(c.party.state, c.party.games, owner) : own;
        auto color = golden ? palette.gold : ink;
        float cy = lane.pitch_y(note.chart_pitch, y);
        float start = x(note.start_s), width = std::max(4.f, x(note.end_s) - start - 4);
        Rect bar{start, cy - 10, width, 20};
        constexpr float edge = layout::noteEdge;
        auto clear = palette.background_top.with_alpha(0);
        // Dark inside when shared: the singers' colours shall stand out, not the bar.
        const auto inside = shared ? gfx::mix(palette.background_top, color, golden ? .35f : .15f)
                                         .with_alpha(free ? 0 : .62f)
                                   : color.with_alpha(free  ? 0
                                                      : rap ? .42f
                                                            : .46f);
        if (rap)
        {
            Rect cut{start, cy - 15, width, 30};
            list.chamfer_rect(cut.inset(-edge), 10 + edge, clear, edge, palette.background_top);
            list.chamfer_rect(cut, 10, inside, 3, color);
        }
        else
        {
            list.bordered_rect(bar.inset(-edge), 10 + edge, clear, edge, palette.background_top);
            list.bordered_rect(bar, 10, inside, free ? 3 : 2, color);
        }
        bool sparkle = false;
        for (size_t k = 0; k < lane.singers.size(); ++k)
        {
            const auto i = lane.singers[k];
            const float top =
                cy + (rap ? 5 : 0) + layout::stripeTop + float(k) * layout::stripePitch;
            for (auto &hit : song->singers[i].scorer->hits(n))
            {
                float a = x(hit.start_s), b = std::min(x(hit.end_s), start + width);
                if (b <= a)
                    continue;
                if (golden && !c.settings.reduced_motion && hit.start_s <= song->picture &&
                    hit.end_s >= song->picture - .12)
                    sparkle = true;
                if (!shared)
                {
                    list.rounded_rect({a, cy - 9, b - a, 18}, 9, color);
                    continue;
                }
                const Rect r{a, top, b - a, layout::stripe};
                list.rounded_rect(r.inset(-1.5f), 0, palette.background_top);
                list.rounded_rect(r, 0, inks[i]);
            }
        }
        // One glint per note, even when several singers hit it together.
        if (sparkle && !show_bar_names)
        {
            const float sx = std::min(now_x(), start + width), sy = cy - 24;
            const float points[] = {sx, sy - 14, sx + 3, sy - 3, sx + 12, sy, sx + 3, sy + 3,
                                    sx, sy + 14, sx - 3, sy + 3, sx - 12, sy, sx - 3, sy - 3};
            list.polygon(points, 8, palette.gold);
        }
        if (show_bar_names && n < lane.note_labels.size())
        {
            const auto &lbl = lane.note_labels[n];
            if (!lbl.text.empty())
                draw_outlined_text(list, c.fonts.semibold, lbl.text, start + lbl.x_offset,
                                   y + lbl.baseline_dy, layout::noteNameSize, palette.text,
                                   gfx::Align::center);
        }
    }
    const float reach = crowd ? layout::sharedNowHalf : half;
    const Rect now{now_x() - 2, y - reach, 4, 2 * reach};
    list.glow(now, 2, 15, palette.accent2);
    list.rounded_rect(now, 2, palette.text);
    // Under one's own line, which stays the clearest.
    draw_others(list, song->parts[lane.singers.front()].track, y, left, lane.median,
                layout::pitchStep);
    const bool show_trail =
        !active_mods() || active_mods()->schedule().live_trail_visible(song->picture);
    if (show_trail)
    {
        if (shared)
            draw_voices(list, lane);
        else
            draw_voice(list, lane);
    }
    list.pop_clip();
}
void KaraokeScreen::draw_voice(DrawList &list, const Lane &lane) const
{
    const auto i = lane.singers.front();
    const auto &s = song->singers[i];
    const float y = centre(lane);
    const auto ink = inks[i];
    // Draw the core last so overlapping glow caps cannot hide the trace.
    for (int pass = 0; pass < 2; ++pass)
    {
        k::LivePitch prev;
        for (size_t j = s.used - std::min(s.used, s.trail.size()); j < s.used; ++j)
        {
            auto p = s.trail[j % s.trail.size()];
            if (p.valid && prev.valid && p.song_s - prev.song_s < .025)
            {
                float a = x(prev.song_s), b = x(p.song_s);
                float ya = lane.pitch_y(prev.chart_pitch, y), yb = lane.pitch_y(p.chart_pitch, y);
                if (std::abs(ya - yb) < layout::pitchStep * layout::trailBreak)
                {
                    if (pass == 0)
                        list.line(a, ya, b, yb, 15, ink.with_alpha(.16f));
                    else
                        list.line(a, ya, b, yb, 5, palette.text);
                }
            }
            prev = p;
        }
    }
}
// Several voices on one track, each in its singer's colour on a dark edge.
void KaraokeScreen::draw_voices(DrawList &list, const Lane &lane) const
{
    struct Piece
    {
        float ax, ay, bx, by;
        std::int64_t turn;
    };
    constexpr size_t most = std::tuple_size_v<decltype(Singer::trail)>;
    std::array<std::array<Piece, most>, kMaxSingers> pieces;
    std::array<size_t, kMaxSingers> counts{};
    std::array<std::optional<float>, kMaxSingers> heads;
    const float y = centre(lane);
    const auto singers = lane.singers.size();
    const double oldest =
        song->picture - (now_x() - layout::sharedLeft) / double(layout::pixelsPerSecond);
    for (size_t n = 0; n < singers; ++n)
    {
        const auto &s = song->singers[lane.singers[n]];
        k::LivePitch from, prev;
        const auto add = [&](const k::LivePitch &to)
        {
            pieces[n][counts[n]++] = {x(from.song_s), lane.pitch_y(from.chart_pitch, y),
                                      x(to.song_s), lane.pitch_y(to.chart_pitch, y),
                                      std::int64_t(std::floor(to.song_s / layout::weave))};
            from = to;
        };
        for (size_t j = s.used - std::min(s.used, s.trail.size()); j < s.used; ++j)
        {
            const auto &p = s.trail[j % s.trail.size()];
            if (p.song_s < oldest)
                continue;
            const bool joined =
                p.valid && prev.valid && p.song_s - prev.song_s < .025 &&
                std::abs(lane.pitch_y(prev.chart_pitch, y) - lane.pitch_y(p.chart_pitch, y)) <
                    layout::pitchStep * layout::trailBreak;
            if (!joined)
            {
                if (prev.valid && prev.song_s > from.song_s)
                    add(prev);
                from = p;
            }
            // Counted over the whole song, so that a piece keeps its shape while it moves.
            else if (j % layout::voiceStep == 0 || j + 1 == s.used)
                add(p);
            prev = p;
        }
        // The number stays through a breath, and goes when the singer or the phone does.
        for (size_t back = 0; back < std::min(s.used, s.trail.size()); ++back)
        {
            const auto &p = s.trail[(s.used - 1 - back) % s.trail.size()];
            if (song->position - p.song_s > double(s.round_trip_us) * 1e-6 + .35)
                break;
            if (p.valid)
            {
                heads[n] = lane.pitch_y(p.chart_pitch, y);
                break;
            }
        }
    }
    for (size_t n = 0; n < singers; ++n)
        for (const auto &p : std::span(pieces[n]).first(counts[n]))
            list.line(p.ax, p.ay, p.bx, p.by, layout::voiceEdge, palette.background_top);
    for (size_t round = 0; round < singers; ++round)
        for (size_t n = 0; n < singers; ++n)
        {
            const auto ink = inks[lane.singers[n]];
            for (const auto &p : std::span(pieces[n]).first(counts[n]))
                if (size_t((p.turn % std::int64_t(singers) + std::int64_t(singers + n))) %
                        singers ==
                    round)
                    list.line(p.ax, p.ay, p.bx, p.by, layout::voiceLine, ink);
        }
    for (size_t n = 0; n < singers; ++n)
        if (heads[n])
            Board::draw_number(list, c.fonts, lane.singers[n], inks[lane.singers[n]],
                               now_x() - 24 - float(n) * layout::tagPitch, *heads[n], layout::tag,
                               layout::tagSize);
}
// The others' pitch on a track of their part, a little later than the song, so that it grows
// evenly; it ends where nothing is known yet, with their mark. It lights up where it lies on a
// note within their difficulty's tolerance: only drawing, the score is the one they send.
void KaraokeScreen::draw_others(DrawList &list, size_t track, float y, float left, double median,
                                float step) const
{
    if (!others_on)
        return;
    const double oldest = song->picture - (now_x() - left) / double(layout::pixelsPerSecond);
    const auto pitch_y = [&](double pitch)
    {
        double d = pitch - median;
        if (std::abs(d) > 8)
            d = std::remainder(d, 12.);
        return y - float(d) * step;
    };
    for (int shown : shown_others)
    {
        if (shown < 0 || others[size_t(shown)].track != track)
            continue;
        const auto &o = others[size_t(shown)];
        const auto *r = remote_of(o);
        if (r == nullptr || !r->pitch.any())
            continue;
        const double head = song->position - o.delay.seconds();
        const auto &tolerance = o.notes->config.tolerance_for(o.notes->difficulty);
        struct Piece
        {
            float ax, ay, bx, by;
            bool lit;
        };
        std::array<Piece, online::RemotePitch::kSlots> pieces;
        size_t count = 0;
        struct Point
        {
            int t;
            float x, y;
            bool lit;
        };
        std::optional<Point> prev, tip;
        int tip_silent = INT32_MIN;
        r->pitch.each(
            int(std::floor(oldest * 1000)) - online::RemotePitch::kStepMs,
            int(std::floor(head * 1000)),
            [&](int t, std::optional<int> tenths)
            {
                if (!tenths)
                {
                    prev.reset();
                    tip_silent = t;
                    return;
                }
                const double pitch = *tenths * .1;
                const auto *note = k::pitched_note_at(o.notes->notes, t * .001);
                const Point p{t, x(t * .001), pitch_y(pitch),
                              note != nullptr &&
                                  k::compare_pitch(60 + pitch, note->target_midi, tolerance) ==
                                      k::PitchRelation::on_pitch};
                if (prev && t - prev->t == online::RemotePitch::kStepMs &&
                    std::abs(prev->y - p.y) < step * layout::trailBreak && count < pieces.size())
                    pieces[count++] = {prev->x, prev->y, p.x, p.y, prev->lit && p.lit};
                prev = tip = p;
            });
        const auto ink = other_ink(o.mark);
        for (const auto &p : std::span(pieces).first(count))
            list.line(p.ax, p.ay, p.bx, p.by, layout::otherEdge,
                      palette.background_top.with_alpha(.7f));
        for (const auto &p : std::span(pieces).first(count))
            if (p.lit)
                list.line(p.ax, p.ay, p.bx, p.by, layout::otherGlow, ink.with_alpha(.3f));
        for (const auto &p : std::span(pieces).first(count))
            list.line(p.ax, p.ay, p.bx, p.by, p.lit ? layout::otherLit : layout::otherLine,
                      p.lit ? gfx::mix(ink, palette.text, .35f) : ink.with_alpha(.85f));
        // The mark stays through a breath where they last sang, and goes when they stop.
        if (tip && (tip_silent < tip->t || (tip_silent - tip->t) * .001 < .4) &&
            head - tip->t * .001 < 1.)
            draw_other_mark(list, c.fonts, o.mark, tip->x + layout::otherMarkGap, tip->y);
    }
}
// Another part's notes, slim and calm, for whom of the others sings it.
void KaraokeScreen::draw_slim(DrawList &list) const
{
    if (slim == nullptr || !others_seen)
        return;
    // It fades in with the glide of "now".
    const float fade = others_shift;
    const float y = layout::slimTrack, half = layout::slimHalf;
    const float step = layout::pitchStep * half / layout::trackHalf;
    const float left = layout::trackLeft;
    list.push_clip({left, y - half, layout::trackLeft + layout::trackWidth - left, 2 * half});
    for (const auto &note : slim->notes)
    {
        if (note.start_s > song->picture + 3)
            break;
        if (note.end_s < song->picture - 2)
            continue;
        const bool golden = note.type == k::NoteType::Golden || note.type == k::NoteType::RapGolden;
        const bool free = note.type == k::NoteType::Freestyle;
        const auto ink = golden ? palette.gold : palette.text_muted;
        double d = note.chart_pitch - slim_median;
        if (std::abs(d) > 8)
            d = std::remainder(d, 12.);
        const float cy = y - float(d) * step;
        const float start = x(note.start_s), width = std::max(4.f, x(note.end_s) - start - 4);
        const Rect bar{start, cy - 6, width, 12};
        list.bordered_rect(bar.inset(-layout::noteEdge), 6 + layout::noteEdge,
                           palette.background_top.with_alpha(0), layout::noteEdge,
                           palette.background_top.with_alpha(.8f * fade));
        list.bordered_rect(bar, 6, ink.with_alpha(free ? 0 : .22f * fade), 2,
                           ink.with_alpha(.8f * fade));
    }
    const Rect now{now_x() - 1.5f, y - half, 3, 2 * half};
    list.rounded_rect(now, 1.5f, palette.text.with_alpha(.6f * fade));
    draw_others(list, slim_track, y, left, slim_median, step);
    list.pop_clip();
}
void KaraokeScreen::draw(const Context &, Frame &frame) const
{
    auto &list = frame.scene;
    auto &v = *c.song_video;
    if (partyPanel)
    {
        list.rounded_rect({0, 0, 1920, 1080}, 0, palette.background_top);
        partyPanel->targets.items.clear();
        partyPanel->draw(c, frame);
        targets.items = partyPanel->targets.items;
        return;
    }
    if (!panel.empty())
    {
        frame.overlay = panel;
        if (!error.empty())
            targets.add({400, 560, 1120, 96}, 0, login ? Action::confirm : Action::back);
        else if (timing)
        {
            targets.add({580, 490, 160, 100}, 10, Action::left);
            targets.add({1180, 490, 160, 100}, 11, Action::right);
            targets.add({740, 490, 440, 150}, 12);
        }
        else if (paused)
        {
            if ((gaming && gone < 0) || c.party.state.current.id)
                targets.add({600, 352, 720, 56}, 20, Action::page_next);
            for (int i = 0; i < int(choices().size()); ++i)
                targets.add(pause_row(online_mode, i), i);
        }
    }
    else if (!loading)
        targets.add({0, 0, 1920, 1080}, -4, Action::menu);
    if (!error.empty() || !song)
        return;
    if (loading)
    {
        list = loading_card;
        return;
    }
    if (mystery_gate)
    {
        list.gradient_rect({0, 0, 1920, 1080}, 0, palette.background_top,
                           palette.background_bottom);
        const float reveal_s = float(std::max(1, active_mod_config().mystery.reveal_s));
        const int total_c = int(mystery_clues.size());
        const int shown_c =
            total_c > 0
                ? std::clamp(1 + int((mystery_timer / reveal_s) * float(total_c)), 1, total_c)
                : 0;
        const int cd = std::max(0, int(std::ceil(reveal_s - mystery_timer)));
        mods::hud::draw_mystery_reveal(list, c.fonts, mystery_clues, shown_c, cd, song->chart.title,
                                       song->chart.artist, is_mystery_revealed(),
                                       mystery_timer + mystery_hold, c.settings.reduced_motion);
        return;
    }
    if (v.texture && v.width > 0 && v.height > 0)
    {
        float scale = std::min(1920.f / v.width, 1080.f / v.height);
        float w = v.width * scale, h = v.height * scale;
        if (w < gfx::kVirtualWidth || h < gfx::kVirtualHeight)
            list.rounded_rect({0, 0, gfx::kVirtualWidth, gfx::kVirtualHeight}, 0, Color{});
        list.image(v.texture, {960 - w / 2, 540 - h / 2, w, h}, gfx::kFullUv, Color::rgb(0xffffff));
    }
    float top = duet ? layout::longFade : layout::shortFade;
    if (slim != nullptr && others_seen)
        top += (layout::slimFade - top) * others_shift;
    float bottom = two ? layout::longFade : layout::shortFade;
    Color edge = palette.background_top.with_alpha(layout::edgeAlpha);
    Color clear = edge.with_alpha(0);
    // Hold some shade behind the notes, then fall away to untouched video.
    Color shoulder = palette.background_top.with_alpha(layout::shoulderAlpha);
    constexpr float h = gfx::kVirtualHeight, w = gfx::kVirtualWidth, stop = layout::shoulder;
    list.gradient_rect({0, 0, w, stop}, 0, edge, shoulder);
    list.gradient_rect({0, stop, w, top - stop}, 0, shoulder, clear);
    list.gradient_rect({0, h - bottom, w, bottom - stop}, 0, clear, shoulder);
    list.gradient_rect({0, h - stop, w, stop}, 0, shoulder, edge);
    for (const auto &lane : lanes)
        draw_lane(list, lane);
    draw_slim(list);
    if (gaming && referee() && panel.empty())
    {
        hud.draw(list, c.fonts, c.party.state, c.party.games, song->picture, duet ? 400.f : 296.f,
                 c.settings.reduced_motion);
        if (const auto *cs = c.party.games.coop_session.get(); cs && cs->active())
        {
            std::vector<Color> cinks;
            for (std::size_t i = 0; i < referee()->cast().size() && i < 4; ++i)
                cinks.push_back(hud.ink(c.party.state, c.party.games, int(i)));
            coop::hud::draw_runtime_overlay(list, c.fonts, *cs, cinks, song->picture,
                                            float(song->picture), c.settings.reduced_motion,
                                            !c.settings.reduced_motion);
        }
    }
    // Phase 3E Audience overlay: discreet Crowd Energy meter (hidden during Save the Show so
    // gameplay Crowd Energy retains full priority) and coalesced live reaction bursts.
    if (!online_mode && c.party.state.live && c.party.state.audience.settings.enabled &&
        !c.party.state.audience.settings.quiet_mode && panel.empty())
    {
        const auto &aud = c.party.state.audience;
        const bool is_save_show = gaming && c.party.games.coop_session &&
                                  c.party.games.coop_session->active() &&
                                  c.party.games.coop_session->mode() == game::Mode::save_show;
        float top_y = 48.0f;
        if (aud.settings.crowd_energy && !is_save_show && aud.crowd_energy_pm > 0)
        {
            const Rect pill{w - 356.0f, top_y, 296.0f, 52.0f};
            list.rounded_rect(pill, 16.0f, Color::rgb(0x160E24u, 0.84f));
            const float pct = std::clamp(float(aud.crowd_energy_pm) * 0.001f, 0.0f, 1.0f);
            list.rounded_rect({pill.x + 14.0f, pill.y + 34.0f, (pill.w - 28.0f) * pct, 8.0f}, 4.0f,
                              Color::rgb(0xFFCA3Au, 0.95f));
            const std::string lbl =
                "AUDIENCE BUZZ  " + std::to_string(aud.crowd_energy_pm / 10) + "%";
            if (c.fonts.semibold.font)
                list.text(*c.fonts.semibold.font, c.fonts.semibold.texture, lbl, pill.x + 14.0f,
                          pill.y + 8.0f, 18.0f, Color::rgb(0xFFEBC9u), gfx::Align::left);
            top_y += 62.0f;
        }
        if (aud.settings.reactions && !aud.bursts.empty())
        {
            const std::size_t max_draw = std::min<std::size_t>(aud.bursts.size(), 4);
            for (std::size_t i = 0; i < max_draw; ++i)
            {
                const auto &b = aud.bursts[aud.bursts.size() - 1 - i];
                const float frac =
                    std::clamp(1.0f - (b.age_s / std::max(0.1f, b.ttl_s)), 0.0f, 1.0f);
                const float drift = c.settings.reduced_motion ? 0.0f : (b.age_s * 14.0f);
                const auto &def = audience::reaction_def(b.kind);
                const Rect br{w - 252.0f, top_y + float(i) * 44.0f - drift, 192.0f, 36.0f};
                list.rounded_rect(br, 18.0f, Color::rgb(0x1B102Cu, 0.80f * frac));
                list.rounded_rect({br.x + 8.0f, br.y + 8.0f, 20.0f, 20.0f}, 10.0f,
                                  Color::rgb(def.accent, 0.95f * frac));
                const std::string text =
                    std::string(def.label) + (b.count > 1 ? (" x" + std::to_string(b.count)) : "");
                if (c.fonts.regular.font)
                    list.text(*c.fonts.regular.font, c.fonts.regular.texture, text, br.x + 36.0f,
                              br.y + 8.0f, 17.0f, Color::rgb(0xFFEBC9u, frac), gfx::Align::left);
            }
        }
    }
    if (const auto *ms = active_mods(); ms && ms->active() && panel.empty())
    {
        std::vector<mods::hud::ActiveHudSlot> hud_slots;
        if (gaming && referee())
        {
            const auto &cast = referee()->cast();
            if (referee()->relay())
            {
                const int sec = referee()->section_at(song->picture);
                if (sec >= 0 && std::size_t(sec) < referee()->sections().size())
                {
                    const int cast_idx = referee()->sections()[std::size_t(sec)].cast;
                    if (cast_idx >= 0 && std::size_t(cast_idx) < cast.size())
                    {
                        const auto &ca = cast[std::size_t(cast_idx)];
                        hud_slots.push_back(
                            {std::size_t(cast_idx), std::size_t(std::clamp(ca.slot, 0, 3)),
                             c.party.state.name(ca.id),
                             hud.ink(c.party.state, c.party.games, cast_idx), ca.slot + 1});
                    }
                }
            }
            else
            {
                for (std::size_t ci = 0; ci < cast.size() && hud_slots.size() < mods::kMaxPlayers;
                     ++ci)
                {
                    const auto &ca = cast[ci];
                    hud_slots.push_back(
                        {ci, std::size_t(std::clamp(ca.slot, 0, 3)), c.party.state.name(ca.id),
                         hud.ink(c.party.state, c.party.games, int(ci)), ca.slot + 1});
                }
            }
        }
        else
        {
            for (std::size_t slot = 0; slot < mods::kMaxPlayers; ++slot)
            {
                if (!song->singers[slot].scorer || !ms->player(slot).active)
                    continue;
                std::string label;
                if (c.party.state.current.id && c.party.state.current.slots[slot].id)
                    label = c.party.state.name(c.party.state.current.slots[slot].id);
                else if (c.party.local[slot])
                    label = c.party.state.name(c.party.local[slot]);
                hud_slots.push_back({slot, slot, std::move(label), inks[slot], int(slot) + 1});
            }
        }
        mods::hud::draw_runtime_overlay(list, c.fonts, *ms, hud_slots, song->picture,
                                        float(song->picture), c.settings.reduced_motion);
        for (const auto &lane : lanes)
            if (!lane.memory_preview_text.empty() && (!lane.row || duet))
                mods::hud::draw_memory_preview(list, c.fonts, lane.memory_preview_text,
                                               layout::middle, duet && lane.row ? 720.0f : 440.0f,
                                               1100.0f, lane.memory_preview_prog);
    }
    if (!online_mode && c.party.state.championship.active())
    {
        champ::hud::draw_runtime_overlay(list, c.fonts, c.party.state, float(song->picture),
                                         c.settings.reduced_motion);
    }
    if (c.settings.countdowns && !hud.announcing() && !paused && !v.buffering && !song->draining)
    {
        if (auto gap = breaks.at(song->picture))
        {
            double left = gap->to - song->picture;
            bool ending = gap->kind == VocalBreaks::outro;
            bool count = !ending && left <= 3;
            float pulse = count && !c.settings.reduced_motion ? float(left - std::floor(left)) : 0;
            std::string label = ending                            ? "Vocals complete"
                                : count                           ? ""
                                : gap->kind == VocalBreaks::intro ? "Get ready   ·   Singing in "
                                                                  : "Instrumental   ·   Back in ";
            if (!ending)
                label += std::to_string(int(std::ceil(left))) + (count ? "" : "s");
            float size = count ? 54 + 10 * pulse : 33;
            float width = std::max(124.f, c.fonts.display.measure(label, size) + 90);
            gfx::Rect box{960 - width / 2, 496, width, 88};
            list.bordered_rect(box, 44, palette.background_top.with_alpha(.88f), 2, palette.gold);
            ui::text(list, c.fonts.display, label, 960, 540 + size * .34f, size, palette.gold,
                     gfx::Align::center);
            if (!ending && !count)
            {
                float fill = float(1 - left / (gap->to - gap->from));
                list.rounded_rect({box.x + 48, 568, (width - 96) * fill, 5}, 2, palette.accent2);
            }
        }
    }
    double start = song->chart.start_s.value_or(-song->chart.videogap_s);
    float progress =
        float(std::clamp((song->picture - start) / std::max(.001, song->end - start), 0., 1.));
    list.rounded_rect({0, 0, 1920, 8}, 0, palette.panel_solid);
    list.rounded_rect({0, 0, 1920 * progress, 8}, 0, palette.accent2);
}
} // namespace
std::unique_ptr<Screen> make_karaoke_screen(Context &context)
{
    return std::make_unique<KaraokeScreen>(context);
}
} // namespace hui::app
