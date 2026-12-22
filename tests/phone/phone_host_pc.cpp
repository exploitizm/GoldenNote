// GoldenNote - Phone Host: the server core as a PC program, for the tests and a desktop browser.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Usage: phone_host_pc <folder with the page> [address prefix] [port]
// Without an address it uses loopback. Uses a private pipe for the link. Prints every note as
// "note <phone> <console ns> <centihertz> <decibels * 10>", and answers commands on stdin:
//   status            one line of numbers as JSON
//   pause / resume    stop / go on emptying the note ring
//   address <a> <n>   pretend the network gave us another address; "address none 0": no network
//   stop / start      the whole server
//   stall <ms>        freeze the process' server by stopping it from finding its address
//   measure <bits>    the phones that report what they hear at the click's pitch
//   assign <p> <s>    phone p sings as singer s (-1: not at all)
//   save <p> <ms>     phone p shall keep this delay (-2: forget it)
//   quit

#include "net/server.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <poll.h>
#include <string>
#include <time.h>
#include <unistd.h>
#ifdef PARTY_TEST
#include "app/party_controller.hpp"
#endif

namespace
{
using namespace hui::net;

std::atomic<std::uint32_t> address{0x7f000001};
std::atomic<std::uint32_t> mask{0xff000000};
std::atomic<int> stall_ms{0};
std::mutex output;
Server server;
unsigned readings[kMaxPhones];

AddressSearch pretend_address()
{
    const timespec pause{stall_ms.load() / 1000, stall_ms.load() % 1000 * 1000000L};
    stall_ms = 0;
    nanosleep(&pause, nullptr);
    AddressSearch search;
    search.found = address != 0;
    search.route_error = search.found ? 0 : ENETUNREACH;
    search.route_address = address;
    search.count = search.found ? 1 : 0;
    search.chosen = search.interfaces[0] = {"test", address, mask};
    return search;
}

void log_line(const char *line)
{
    const std::lock_guard lock{output};
    std::fprintf(stderr, "%s\n", line);
}

bool set_address(const char *text, int prefix)
{
    in_addr parsed{};
    if (std::strcmp(text, "none") == 0)
        address = 0;
    else if (inet_pton(AF_INET, text, &parsed) == 1 && prefix > 0 && prefix <= 32)
    {
        address = ntohl(parsed.s_addr);
        mask = static_cast<std::uint32_t>(UINT64_C(0xffffffff) << (32 - prefix));
    }
    else
        return false;
    return true;
}

void print_status()
{
    const ServerStatus &s = server.status();
    const Counters &n = s.counters;
    const std::lock_guard lock{output};
    std::printf("status {\"state\":%d,\"link_number\":%u,\"open\":%u,\"key_us\":%u,"
                "\"certificate_us\":%u,\"handshake_ms\":%u,\"handshake_work_us\":%u,\"load\":%u,"
                "\"dropped\":%llu,\"readings_dropped\":%llu,",
                static_cast<int>(s.state), s.link_number, s.open_connections, s.key_us,
                s.certificate_us, s.handshake_ms, s.handshake_work_us, s.load_permille,
                static_cast<unsigned long long>(server.notes_dropped()),
                static_cast<unsigned long long>(server.readings_dropped()));
    std::printf("\"accepted\":%u,\"refused_subnet\":%u,\"refused_rate\":%u,\"refused_full\":%u,"
                "\"handshakes\":%u,\"handshakes_failed\":%u,\"warnings\":%u,\"pages\":%u,"
                "\"requests\":%u,\"bad_requests\":%u,\"websockets\":%u,\"bad_messages\":%u,"
                "\"wrong_codes\":%u,\"full\":%u,\"timeouts\":%u,\"listens\":%u,\"stalls\":%u,"
                "\"phones\":[",
                n.accepted, n.refused_subnet, n.refused_rate, n.refused_full, n.handshakes,
                n.handshakes_failed, n.warnings, n.pages, n.requests, n.bad_requests, n.websockets,
                n.bad_messages, n.wrong_codes, n.full, n.timeouts, n.listens, n.stalls);
    for (std::size_t i = 0; i < kMaxPhones; ++i)
    {
        const PhoneStats &p = s.phones[i];
        std::printf("%s{\"used\":%d,\"connected\":%d,\"by_post\":%d,\"batches\":%u,\"lost\":%u,"
                    "\"late\":%u,\"wrong_time\":%u,\"frames\":%u,\"backwards\":%u,\"gaps\":%u,"
                    "\"delay50\":%u,\"delay95\":%u,\"syncs\":%u,\"jumps\":%u,\"spread_us\":%u,"
                    "\"joins\":%u,\"readings\":%u}",
                    i != 0 ? "," : "", p.used, p.connected, p.by_post, p.batches, p.lost, p.late,
                    p.wrong_time, p.frames, p.backwards, p.gaps, p.delay50_ms, p.delay95_ms,
                    p.syncs, p.clock_jumps, p.clock_spread_us, p.joins, readings[i]);
    }
    std::printf("]}\n");
    std::fflush(stdout);
}

std::string read_file(const std::string &path)
{
    std::ifstream file{path, std::ios::binary};
    if (!file)
    {
        std::fprintf(stderr, "can't read %s\n", path.c_str());
        std::exit(2);
    }
    return {std::istreambuf_iterator<char>{file}, {}};
}
} // namespace

int main(int argc, char **argv)
{
    if (!std::getenv("PHONE_TEST_FD") || argc < 2 ||
        (argc > 2 && (argc < 4 || !set_address(argv[2], std::atoi(argv[3])))))
    {
        std::fprintf(stderr, "usage: %s <page folder> [address prefix] [port]\n", argv[0]);
        return 2;
    }
    static const std::string names[] = {"/index.html", "/style.css", "/phone.js", "/pitch.js",
                                        "/timing.js",  "/logo.png",  "/party.js"};
    static const char *const types[] = {"text/html",       "text/css",        "text/javascript",
                                        "text/javascript", "text/javascript", "image/png",
                                        "text/javascript"};
    static std::string bodies[std::size(names)];
    ServerConfig config;
    for (std::size_t i = 0; i < std::size(names); ++i)
    {
        bodies[i] = read_file(argv[1] + names[i]);
        config.files[i] = {i == 0 ? std::string_view{"/"} : names[i], types[i], bodies[i]};
    }
    config.file_count = std::size(names);
#ifdef PARTY_TEST
    hui::app::party::Controller party;
    config.companion = party.channel;
    party.state.begin();
    auto a = party.state.create("Alex", true);
    karaoke::MemoryFileSystem files;
    for (int i = 0; i < 45; ++i)
        files.add_file("/songs/" + std::to_string(i) + ".txt",
                       "#TITLE:Café " + std::to_string(i) +
                           "\n#ARTIST:Satellite\n#LANGUAGE:English\n#YEAR:1999\n#BPM:120\n#GAP:0\n#"
                           "VIDEO:v=PKmodel0001\n: 0 4 60 la\nE\n");
    std::atomic<bool> stop = false;
    auto lib = std::make_shared<const karaoke::Library>(
        std::move(*karaoke::scan(files, {"/songs"}, {}, nullptr, {}, stop)));
    party.state.request(lib->songs()[0], 0, {a});
    party.state.start(party.state.next());
    party.state.complete(party.state.current.id, {8620}, 125);
#endif
    config.log = log_line;
    config.find_address = pretend_address;
    if (argc > 4)
    {
        config.ports[0] = static_cast<std::uint16_t>(std::atoi(argv[4]));
        config.port_count = 1;
    }
    if (server.start(config) != 0)
        return 1;

    bool paused = false;
    std::uint32_t link_number = 0;
    std::string waiting;
    for (;;)
    {
#ifdef PARTY_TEST
        party.pump(lib);
#endif
        NoteFrame note;
        while (!paused && server.pop(note))
            std::printf("note %d %lld %d %d\n", note.phone, static_cast<long long>(note.time_ns),
                        static_cast<int>(note.hz * 100 + 0.5f), static_cast<int>(note.db * 10));
        Reading reading;
        while (!paused && server.read(reading))
            ++readings[reading.phone];
        const ServerStatus &status = server.status();
        if (status.link_number != link_number)
        {
            link_number = status.link_number;
            dprintf(std::atoi(std::getenv("PHONE_TEST_FD")), "link %s\n", status.link);
        }
        std::fflush(stdout);

        pollfd input{STDIN_FILENO, POLLIN, 0};
        if (poll(&input, 1, 10) <= 0)
            continue;
        char bytes[256];
        const ssize_t got = read(STDIN_FILENO, bytes, sizeof(bytes));
        if (got <= 0)
            break;
        waiting.append(bytes, static_cast<std::size_t>(got));
        bool quit = false;
        for (std::size_t end = waiting.find('\n'); end != std::string::npos;
             end = waiting.find('\n'))
        {
            const std::string line = waiting.substr(0, end);
            waiting.erase(0, end + 1);
            char where[32];
            int number = 0, value = 0;
#ifdef PARTY_TEST
            if (line == "approval")
                party.state.options.approval = true;
            if (line == "perform")
                party.state.start(party.state.next());
            if (line == "approve")
                for (auto &e : party.state.queue)
                    e.pending = false;
            if (line == "end")
                party.state.end();
            {
                // Party games: the state of each stage, without a song really playing.
                using namespace hui::app::game;
                auto &g = party.state.game;
                char mode[16];
                if (std::sscanf(line.c_str(), "game %15s", mode) == 1)
                {
                    g = {};
                    for (auto &d : modes())
                        if (d.id == std::string(mode))
                        {
                            std::vector<int> ids;
                            for (auto &p : party.state.people)
                                if (p.here && int(ids.size()) < d.most)
                                    ids.push_back(p.id);
                            // The phone's singer opens.
                            for (auto &[token, phone] : party.phones)
                                for (auto &id : ids)
                                    if (id == phone.player)
                                        std::swap(id, ids.front());
                            Rules rules;
                            rules.opening = 1;
                            (void)g.begin(d.mode, rules, ids, split_teams(ids, {}), 4);
                        }
                }
                if (line == "song")
                {
                    (void)g.choose_song("x", "Paper Lanterns", "Harbor Lights", false, 16);
                    g.deal({0, 1, 2, 3});
                }
                if (line == "people")
                    for (const char *name : {"Sam", "Robin", "Kim"})
                        (void)party.state.create(name, true);
                if (line == "settle" && g.round())
                    while (g.go(Stage::loading) && g.go(Stage::playing))
                    {
                        std::vector<Cast> results;
                        for (auto &c : g.round()->cast)
                            if (!c.done && c.act == g.round()->act_index())
                            {
                                results.push_back(c);
                                results.back().valid = true;
                                results.back().tally.out = 10000000;
                                results.back().tally.got = 1000000 * c.id;
                            }
                        (void)g.finish_act(g.round()->act()->id, results);
                        g.deal({0, 1, 2, 3});
                    }
                if (line == "advance")
                    (void)g.advance();
                if (line == "sing")
                {
                    // A real referee over a made-up relay, held at one moment.
                    std::string text = "#TITLE:a\n#ARTIST:b\n#BPM:120\n#VIDEO:v=PKfake10000\n";
                    for (int l = 0; l < 40; ++l)
                        text += ": " + std::to_string(l * 24) +
                                " 10 5 la\n: " + std::to_string(l * 24 + 11) + " 9 7 lo\n- " +
                                std::to_string(l * 24 + 21) + "\n";
                    (void)g.go(Stage::loading);
                    (void)party.games.referee_for(party.state, karaoke::parse_chart(text + "E\n"));
                    (void)g.go(Stage::playing);
                }
                double at = 0;
                if (std::sscanf(line.c_str(), "at %lf", &at) == 1)
                    party.games.position = at;
                if (line == "stopsong")
                    party.games.stop(party.state, "test");
                if (line == "champ_start")
                {
                    party.championships.draft.config = {};
                    party.championships.draft.config.format = hui::app::champ::Format::decathlon;
                    party.championships.draft.config.name = "Friday Decathlon";
                    party.championships.draft.config.decathlon_preset =
                        hui::app::champ::DecathlonPreset::quick_party;
                    party.championships.draft.ids.clear();
                    for (const auto &p : party.state.people)
                        if (p.here && !p.spectator)
                            party.championships.draft.ids.push_back(p.id);
                    (void)party.championships.begin(party.state, 2, 42);
                }
                if (line == "aud_on")
                {
                    party.state.audience.settings.enabled = true;
                    party.state.audience.settings.song_choice = true;
                    party.state.audience.settings.challenges = true;
                    party.state.audience.settings.quiet_mode = false;
                }
                if (line == "aud_quiet")
                    party.state.audience.settings.quiet_mode = true;
                if (line == "aud_off")
                    party.state.audience.settings.enabled = false;
                if (line == "aud_poll_fav")
                {
                    std::vector<hui::app::audience::PollOption> opts;
                    for (const auto &p : party.state.people)
                    {
                        if (!p.here || p.spectator || opts.size() >= 4)
                            continue;
                        hui::app::audience::PollOption o;
                        o.label = p.name;
                        o.subject_id = p.id;
                        o.blocked_voters.push_back(p.id);
                        opts.push_back(std::move(o));
                    }
                    (void)party.state.audience.open_favourite_poll(
                        party.state.session, hui::app::audience::PollKind::favourite_singer,
                        "Favourite singer tonight?", std::move(opts), 30);
                }
                if (line == "aud_poll_song")
                {
                    (void)party.state.audience.open_song_choice_poll(
                        party.state.session, party.state, *lib, {}, 2, false, 30);
                }
                if (line == "aud_poll_challenge")
                {
                    (void)party.state.audience.open_challenge_poll(
                        party.state.session, hui::app::game::Mode::duel, 0, false, 30);
                }
                if (line == "aud_poll_settle")
                    (void)party.state.audience.close_and_settle_poll(lib.get());
                if (line == "aud_poll_cancel")
                    (void)party.state.audience.cancel_poll("Cancelled by host");
                if (line == "aud_pred")
                {
                    std::vector<hui::app::audience::PredictionOption> popts;
                    int oi = 1;
                    for (const auto &p : party.state.people)
                    {
                        if (!p.here || p.spectator || popts.size() >= 2)
                            continue;
                        popts.push_back({oi++, p.name, p.id, -1, 0});
                    }
                    if (popts.size() == 2)
                        (void)party.state.audience.open_prediction(7001, "Who wins this duel?",
                                                                   std::move(popts));
                }
                if (line == "aud_pred_lock")
                    (void)party.state.audience.lock_prediction();
                if (line == "aud_pred_settle")
                    (void)party.state.audience.settle_prediction(7001, {1}, false);
                if (std::sscanf(line.c_str(), "aud_mute %d", &number) == 1)
                    party.state.audience.set_muted(number, true);
                if (std::sscanf(line.c_str(), "aud_tick %d", &number) == 1)
                    (void)party.state.audience.tick(number, int(party.state.people.size()));
                if (line == "champ_finish" && party.state.championship.active())
                {
                    int k = 1;
                    while (!party.state.championship.finished())
                    {
                        std::vector<hui::app::champ::RoundPerformance> perfs;
                        int score = 9200;
                        for (const auto &m : party.state.championship.members)
                        {
                            perfs.push_back({m.id, score, 0, 0, true, 2, 0, 0, false});
                            score -= 400;
                        }
                        const int cur_k = k++;
                        (void)party.state.championship.apply_result(
                            cur_k, "s" + std::to_string(cur_k), "Hit Song", "Band", 180, perfs);
                        if (party.state.championship.stage == hui::app::champ::Stage::round_results)
                            party.state.championship.advance_stage();
                        if (party.state.championship.stage == hui::app::champ::Stage::standings)
                            party.state.championship.advance_stage();
                    }
                }
                if (line == "coop_complete" && g.round() && is_cooperative(g.mode))
                {
                    // Populate authoritative completed cooperative state and destroy runtime
                    // coop_session (mirrors Host::complete() teardown).
                    party.games.referee.reset();
                    party.games.coop_session.reset();
                    auto &cs = party.state.coop;
                    cs = {};
                    cs.active = true;
                    cs.mode = g.mode;
                    cs.songs_completed = 1;
                    cs.songs_target = 1;
                    cs.crowd_energy_pm = 880;
                    cs.encores_left = 1;
                    cs.harmony_score = 9100;
                    cs.vocal_coverage = 9200;
                    cs.best_harmony_streak = 12;
                    cs.relay_score = 8700;
                    cs.relay_target = 6000;
                    cs.completed_sections = 4;
                    cs.total_sections = 4;
                    cs.best_relay_streak = 4;
                    cs.rating = hui::app::coop::Rating::gold;
                    cs.primary_passed = true;
                    cs.objectives = {
                        {hui::app::coop::ObjectiveKind::survive_show, "Keep the Show Alive",
                         "Finish above 0%", true, 100, 100, true, false},
                        {hui::app::coop::ObjectiveKind::finish_energy, "Crowd Favourite",
                         "Finish at 75%+", false, 75, 88, true, false},
                    };
                    cs.awards = {{"Crowd Champions", "Finished with the crowd going wild!"},
                                 {"Everybody Sings", "Every team member contributed!"}};
                    for (const auto &c : g.round()->cast)
                    {
                        hui::app::coop::Contribution ct;
                        ct.id = c.id;
                        ct.accuracy = 8800;
                        ct.sections = 2;
                        cs.contributions.push_back(ct);
                    }
                    std::vector<Cast> results;
                    for (auto &c : g.round()->cast)
                    {
                        results.push_back(c);
                        results.back().valid = true;
                        results.back().tally.out = 10000000;
                        results.back().tally.got = 8800000;
                    }
                    (void)g.go(Stage::loading);
                    (void)g.go(Stage::playing);
                    (void)g.finish_act(g.round()->act()->id, results);
                }
            }
#endif
            if (line == "status")
                print_status();
            else if (line == "pause" || line == "resume")
                paused = line == "pause";
            else if (std::sscanf(line.c_str(), "address %31s %d", where, &number) == 2)
                (void)set_address(where, number);
            else if (std::sscanf(line.c_str(), "stall %d", &number) == 1)
                stall_ms = number;
            else if (std::sscanf(line.c_str(), "measure %d", &number) == 1)
                server.calibrate(unsigned(number));
            else if (std::sscanf(line.c_str(), "assign %d %d", &number, &value) == 2)
                server.assign(number, value);
            else if (std::sscanf(line.c_str(), "save %d %d", &number, &value) == 2)
                server.save(number, server.status().phones[number].generation, value);
            else if (line == "stop")
                server.stop();
            else if (line == "start")
                (void)server.start(config);
            else if (line == "quit")
                quit = true;
        }
        if (quit)
            break;
    }
    server.stop();
    return 0;
}
