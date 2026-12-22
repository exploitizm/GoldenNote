// youtube-tv - Thumbnail cache: two download workers, frame-side upload.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/thumbs.hpp"

#include "gfx/render_backend.hpp"
#include "yt/http.hpp"
#include "yt/image.hpp"
#include "yt/log.hpp"

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <iterator>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace hui::app
{
namespace
{

constexpr std::size_t kWorkerStack = 1u << 20; // 1 MiB, like every worker
constexpr int kWorkers = 2;
// A thumbnail is small; refuse anything that looks like a video.
constexpr std::size_t kMaxBytes = 2u << 20;

bool spawn(pthread_t *thread, void *(*entry)(void *), void *argument)
{
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0)
        return false;
    pthread_attr_setstacksize(&attributes, kWorkerStack);
    const int created = pthread_create(thread, &attributes, entry, argument);
    pthread_attr_destroy(&attributes);
    return created == 0;
}

struct Entry
{
    std::uint32_t texture = 0;
    std::uint64_t last_used = 0;
    std::chrono::steady_clock::time_point retry_at{};
};

} // namespace

struct ThumbCache::Impl
{
    gfx::TextureHost &batch;
    std::size_t capacity;

    // ---- frame side ----
    std::unordered_map<std::string, Entry> entries;
    // Queued or downloading. True when the last draw still needed this cover.
    std::unordered_map<std::string, bool> in_flight;
    std::uint64_t clock = 0;
    // A decoded image the workers produced; uploaded by pump().
    struct Ready
    {
        std::string key;
        int width = 0;
        int height = 0;
        std::vector<std::uint8_t> rgba;
        bool failed = false;
    };
    std::vector<Ready> ready;

    // ---- worker side ----
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::atomic<bool> quit{false};
    std::deque<std::string> work;
    pthread_t threads[kWorkers] = {};

    Impl(gfx::TextureHost &batch_, std::size_t capacity_) : batch(batch_), capacity(capacity_)
    {
    }

    void worker_loop()
    {
        for (;;)
        {
            std::string key;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [this] { return quit || !work.empty(); });
                if (quit)
                    return;
                key = std::move(work.front());
                work.pop_front();
            }

            Ready result;
            result.key = key;
            yt::http::Request request;
            request.url = key;
            request.timeout_s = 15;
            request.cancel = &quit;
            request.max_bytes = kMaxBytes;
            const yt::http::Response response = yt::http::perform(request);
            std::string error;
            if (response.ok() && response.status == 200 &&
                yt::decode_image(response.body, &result.width, &result.height, &result.rgba,
                                 &error))
            {
                const std::size_t cap = static_cast<std::size_t>(kMaxBytes);
                if (result.width <= 0 || result.height <= 0 ||
                    static_cast<std::size_t>(result.width) * result.height > cap)
                {
                    result.rgba.clear();
                    result.failed = true;
                }
            }
            else
            {
                result.failed = true;
            }

            std::lock_guard<std::mutex> lock(mutex);
            ready.push_back(std::move(result));
        }
    }

    static void *worker_entry(void *argument)
    {
        const yt::log::ThreadRole role("covers");
        static_cast<Impl *>(argument)->worker_loop();
        return nullptr;
    }

    void evict_if_needed()
    {
        while (entries.size() > capacity)
        {
            auto victim = entries.begin();
            for (auto it = entries.begin(); it != entries.end(); ++it)
            {
                if (it->second.last_used < victim->second.last_used)
                    victim = it;
            }
            if (victim->second.texture != 0)
                batch.release_texture(victim->second.texture);
            entries.erase(victim);
        }
    }
};

ThumbCache::ThumbCache(gfx::TextureHost &host, std::size_t capacity)
    : impl_(std::make_unique<Impl>(host, capacity))
{
    for (pthread_t &thread : impl_->threads)
    {
        if (!spawn(&thread, &Impl::worker_entry, impl_.get()))
            thread = 0;
    }
}

ThumbCache::~ThumbCache()
{
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->quit = true;
    }
    impl_->wake.notify_all();
    for (pthread_t &thread : impl_->threads)
    {
        if (thread != 0)
            pthread_join(thread, nullptr);
    }
}

std::uint32_t ThumbCache::texture(const std::string &url)
{
    if (url.empty())
        return 0;
    auto it = impl_->entries.find(url);
    if (it != impl_->entries.end())
    {
        if (it->second.texture || std::chrono::steady_clock::now() < it->second.retry_at)
        {
            it->second.last_used = ++impl_->clock;
            return it->second.texture;
        }
        impl_->entries.erase(it);
    }
    if (impl_->in_flight.insert_or_assign(url, true).second)
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->work.push_back(url);
        impl_->wake.notify_one();
    }
    return 0;
}

std::uint32_t ThumbCache::upload(const std::string &key, const std::uint8_t *rgba, int width,
                                 int height)
{
    if (key.empty() || rgba == nullptr || width <= 0 || height <= 0)
        return 0;
    auto it = impl_->entries.find(key);
    if (it != impl_->entries.end() && it->second.texture != 0)
    {
        it->second.last_used = ++impl_->clock;
        return it->second.texture;
    }
    const std::uint32_t texture = impl_->batch.create_texture(width, height, rgba);
    Entry entry;
    entry.texture = texture;
    entry.last_used = ++impl_->clock;
    impl_->entries[key] = entry;
    impl_->evict_if_needed();
    return texture;
}

void ThumbCache::pump()
{
    // A texture upload can hold the frame for milliseconds on this renderer:
    // a row of new tiles arriving at once is spread over a few frames
    // instead of landing in one.
    constexpr std::size_t kUploadsPerFrame = 2;
    std::vector<Impl::Ready> ready;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        // A fast scroll can otherwise leave the current page behind hundreds of downloads.
        // Leave active transfers alone, and let a later visit enqueue skipped covers again.
        std::erase_if(impl_->work,
                      [&](const std::string &key)
                      {
                          auto it = impl_->in_flight.find(key);
                          if (it != impl_->in_flight.end() && it->second)
                              return false;
                          impl_->in_flight.erase(key);
                          return true;
                      });
        for (auto &request : impl_->in_flight)
            request.second = false;
        std::size_t take = 0;
        std::size_t uploads = 0;
        while (take < impl_->ready.size() &&
               (impl_->ready[take].failed || uploads < kUploadsPerFrame))
        {
            if (!impl_->ready[take].failed)
                ++uploads;
            ++take;
        }
        ready.assign(
            std::make_move_iterator(impl_->ready.begin()),
            std::make_move_iterator(impl_->ready.begin() + static_cast<std::ptrdiff_t>(take)));
        impl_->ready.erase(impl_->ready.begin(),
                           impl_->ready.begin() + static_cast<std::ptrdiff_t>(take));
    }
    for (Impl::Ready &item : ready)
    {
        // Settled either way: once its entry is evicted, asking again downloads it again.
        impl_->in_flight.erase(item.key);
        Entry entry;
        if (!item.failed)
            entry.texture = impl_->batch.create_texture(item.width, item.height, item.rgba.data());
        // A temporary network or upload failure must not stick while the tile stays visible.
        if (!entry.texture)
            entry.retry_at = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        entry.last_used = ++impl_->clock;
        impl_->entries[item.key] = entry;
        impl_->evict_if_needed();
    }
}

void ThumbCache::retry_failed()
{
    std::erase_if(impl_->entries, [](const auto &pair) { return !pair.second.texture; });
}

void ThumbCache::clear()
{
    for (auto &pair : impl_->entries)
    {
        if (pair.second.texture != 0)
            impl_->batch.release_texture(pair.second.texture);
    }
    impl_->entries.clear();
    impl_->in_flight.clear();
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->work.clear();
    impl_->ready.clear();
}

} // namespace hui::app
