// GoldenNote - Made-up UltraStar charts in memory, for the host snapshots and measurements.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "fake_songs.hpp"

#include <cstdio>

namespace hui::host
{
namespace
{

struct FakeSong
{
    const char *title;
    const char *artist;
    const char *language;
    int year;
    double preview_s;
    bool duet;
};

// Invented titles and artists (the placeholder list the browser used to show, plus a Greek,
// a Russian and a Ukrainian one). The video ids are "PKfake" and the song's number.
// The Ukrainian duet has no #LANGUAGE, as many charts do not: a new language would add a stop
// to the browser tour's language steps (src/app/song_browser_screen.cpp), which count them.
const FakeSong kSongs[] = {
    {"Neon Heartbeat", "The Velvet Static", "English", 2019, 42.0, false},
    {"Midnight Arcade", "Lumen Drive", "English", 2015, 35.5, false},
    {"Sterne über Kiel", "Hafenlicht", "German", 2008, 51.0, false},
    {"Corazón de Papel", "Los Faroles", "Spanish", 1998, 28.0, false},
    {"Paper Moon Parade", "Ivy & The Satellites", "English", 2021, 47.25, false},
    {"La Nuit Électrique", "Coralie Vent", "French", 1987, 60.0, false},
    {"Golden Hour Radio", "Sunset Motel", "English", 2012, 39.0, false},
    {"Ritmo de Medianoche", "Banda Cometa", "Spanish", 2003, 44.0, false},
    {"Kaleidoskop", "Die Neonfalter", "German", 1994, 33.0, false},
    {"Summer in Static", "Mira Okafor", "English", 2023, 52.5, false},
    {"Bella Stella", "I Fiori di Vetro", "Italian", 1979, 41.0, false},
    {"Velvet Thunder", "Northbound Echo", "English", 2010, 57.0, false},
    {"Ciel de Néon", "Les Lanternes", "French", 2017, 36.0, false},
    {"Duet for Two Mics", "Blue & Red", "English", 2020, 30.0, true},
    {"Καλοκαίρι στο νησί", "Οι Φάροι", "Greek", 2006, 45.0, false},
    {"Зимний трамвай", "Северный Ветер", "Russian", 2011, 38.0, true},
    {"Ґанок під зорями", "Їжаки і Ґудзики", "", 2016, 40.0, true},
};

std::string video_id(int number)
{
    char id[16];
    std::snprintf(id, sizeof(id), "PKfake%05d", number);
    return id;
}

std::string chart(const std::string &title, const std::string &artist, const std::string &language,
                  int year, double preview_s, bool duet, const std::string &video)
{
    char preview[32];
    std::snprintf(preview, sizeof(preview), "%d", static_cast<int>(preview_s));
    std::string text = "#TITLE:" + title + "\n#ARTIST:" + artist + "\n#LANGUAGE:" + language +
                       "\n#YEAR:" + std::to_string(year) +
                       "\n#BPM:240\n#GAP:1000\n#PREVIEWSTART:" + preview + "\n#VIDEO:v=" + video +
                       "\n#COMMENT:Made-up chart for the GoldenNote host snapshots.\n";
    if (duet)
    {
        text += "#P1:Blue\n#P2:Red\nP1\n: 0 4 60 La\n: 4 4 62  la\n- 10\nP2\n: 12 4 64 Lo\n"
                ": 16 4 65  lo\nE\n";
    }
    else
    {
        text += ": 0 4 60 La\n: 4 4 62  la\n- 10\n: 12 4 64 lo\n: 16 8 67  lo\nE\n";
    }
    return text;
}

} // namespace

void add_fake_songs(karaoke::MemoryFileSystem &fs, const std::string &root)
{
    fs.add_directory(root);
    int number = 1;
    for (const FakeSong &song : kSongs)
    {
        const std::string folder = std::string(song.artist) + " - " + song.title;
        fs.add_file(karaoke::join_path(root, folder + "/song.txt"),
                    chart(song.title, song.artist, song.language, song.year, song.preview_s,
                          song.duet, video_id(number)));
        ++number;
    }
    fs.add_file(karaoke::join_path(root, "license.txt"), "For imaginary performances only.\n");
    // What the scan skips, so Settings has a list to show.
    fs.add_file(karaoke::join_path(root, "Broken Charts/no-bpm.txt"),
                "#TITLE:Missing Beat\n#ARTIST:Nobody Yet\n#VIDEO:v=PKfake90001\n: 0 4 60 la\nE\n");
    fs.add_file(karaoke::join_path(root, "Broken Charts/no-video.txt"),
                chart("Silent Picture", "Nobody Yet", "English", 2020, 10.0, false, ""));
    fs.add_file(
        karaoke::join_path(root, "Copies/Old backup/The Velvet Static - Neon Heartbeat/song.txt"),
        chart(kSongs[0].title, kSongs[0].artist, kSongs[0].language, kSongs[0].year,
              kSongs[0].preview_s, false, video_id(1)));
}

void add_generated_songs(karaoke::MemoryFileSystem &fs, const std::string &root, int count)
{
    static const char *const kLanguages[] = {"English", "German", "Spanish", "French",
                                             "Italian", "Greek",  "Russian", "Polish"};
    fs.add_directory(root);
    for (int i = 0; i < count; ++i)
    {
        const std::string artist = "Generated Band " + std::to_string(i % 900);
        const std::string title = "Invented Song " + std::to_string(i * 7919 % 100003);
        char folder[64];
        std::snprintf(folder, sizeof(folder), "band%03d/song%05d/song.txt", i % 900, i);
        fs.add_file(karaoke::join_path(root, folder),
                    chart(title, artist, kLanguages[i % 8], 1960 + i % 64, 30.0, i % 11 == 0,
                          video_id(10000 + i)));
    }
}

void HeldFileSystem::open()
{
    const std::lock_guard<std::mutex> lock(mutex_);
    open_ = true;
    wake_.notify_all();
}

bool HeldFileSystem::holding() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return holding_;
}

bool HeldFileSystem::stat(const std::string &path, karaoke::FileInfo &info)
{
    return memory.stat(path, info);
}

bool HeldFileSystem::list_directory(const std::string &path,
                                    std::vector<karaoke::DirEntry> &entries)
{
    return path != unreadable_folder && memory.list_directory(path, entries);
}

bool HeldFileSystem::read_file(const std::string &path, std::size_t max_bytes, std::string &data)
{
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (allowed_ == 0)
        {
            holding_ = true;
            wake_.wait(lock, [this] { return open_; });
        }
        else
        {
            --allowed_;
        }
    }
    return memory.read_file(path, max_bytes, data);
}

bool HeldFileSystem::write_file_atomic(const std::string &path, std::string_view data)
{
    return memory.write_file_atomic(path, data);
}

bool HeldFileSystem::make_directory(const std::string &path)
{
    return memory.make_directory(path);
}

} // namespace hui::host
