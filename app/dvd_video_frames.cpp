// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dvd_video_frames.hpp"

#include <deckcast/dub/dvd_encode.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/media/dvd_video.hpp>

#include <algorithm>
#include <cmath>

namespace dc::dub::app {
namespace {

/// Converts an RGB frame of dc_media to an opaque image of dc_ui.
std::shared_ptr<const ui::Image> to_image(const media::RgbFrame& frame) {
    auto image = std::make_shared<ui::Image>();
    image->width = static_cast<int>(frame.width);
    image->height = static_cast<int>(frame.height);
    image->pixels.resize(static_cast<usize>(frame.width) * frame.height);
    for (usize i = 0; i < image->pixels.size(); ++i) {
        image->pixels[i] = {frame.pixels[i * 3], frame.pixels[i * 3 + 1], frame.pixels[i * 3 + 2], 255};
    }
    return image;
}

/// Gives the number of a frame at a time in ticks.
s64 frame_number(s64 time) noexcept {
    return static_cast<s64>(std::floor(static_cast<f64>(std::max<s64>(0, time)) * DvdVideoFrames::fps /
                                       static_cast<f64>(dvd::kTicksPerSecond)));
}

}  // namespace

/// Keeps the base folder, the post function and the call after a read. The thread starts at the first read.
DvdVideoFrames::DvdVideoFrames(std::filesystem::path base, Poster post, std::function<void()> on_loaded)
    : base_(std::move(base)),
      post_(std::move(post)),
      on_loaded_(std::move(on_loaded)),
      alive_(std::make_shared<bool>(true)) {}

/// Sets the stop and the cancel flag, wakes the thread and waits for it.
DvdVideoFrames::~DvdVideoFrames() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
        cancel_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
    alive_.reset();
}

/// Finds the video, or puts it in the queue, and gives the frame at the time modulo the frame count.
std::shared_ptr<const ui::Image> DvdVideoFrames::frame(const std::string& path, s64 start, s64 time) {
    std::lock_guard lock(mutex_);
    const Key key{path, start};
    if (auto it = videos_.find(key); it != videos_.end()) {
        if (it->second.empty()) {
            return nullptr;
        }
        const auto count = static_cast<s64>(it->second.size());
        return it->second[static_cast<usize>(frame_number(time) % count)];
    }
    if (std::find(queue_.begin(), queue_.end(), key) == queue_.end()) {
        queue_.push_back(key);
        if (!thread_.joinable()) {
            thread_ = std::thread([this] {
                /// Runs the reads.
                run();
            });
        }
        wake_.notify_all();
    }
    return nullptr;
}

/// Finds the videos again when the page or the titles are not the kept ones.
const std::vector<DvdItemVideo>& DvdVideoFrames::page_videos(const dvd::Project& project, const dvd::MenuPage& page) {
    if (page == videos_page_ && project.titles == videos_titles_) {
        return videos_of_page_;
    }
    videos_page_ = page;
    videos_titles_ = project.titles;
    auto videos = dvd_page_videos(project, page, base_);
    videos_of_page_ = videos.ok() ? std::move(videos).value() : std::vector<DvdItemVideo>{};
    return videos_of_page_;
}

/// Finds the length again when the menu is not the kept one.
s64 DvdVideoFrames::play_length(const dvd::Menu& menu) {
    if (auto it = lengths_.find(menu.id); it != lengths_.end() && it->second.first == menu) {
        return it->second.second;
    }
    auto length = dvd_menu_play_length(menu, base_);
    const s64 value = length.ok() ? length.value() : dvd_menu_length(menu);
    lengths_[menu.id] = {menu, value};
    return value;
}

/// Gives the frame count over the frame rate.
s64 DvdVideoFrames::length(const std::string& path, s64 start) {
    std::lock_guard lock(mutex_);
    auto it = videos_.find({path, start});
    if (it == videos_.end()) {
        return 0;
    }
    return static_cast<s64>(std::llround(static_cast<f64>(it->second.size()) * dvd::kTicksPerSecond / fps));
}

/// Looks at the queue and the busy flag.
bool DvdVideoFrames::loading() {
    std::lock_guard lock(mutex_);
    return busy_ || !queue_.empty();
}

/// Waits for an empty queue and no read.
void DvdVideoFrames::wait() {
    std::unique_lock lock(mutex_);
    wake_.wait(lock, [this] {
        /// Tells if all reads are done.
        return stop_ || (!busy_ && queue_.empty());
    });
}

/// Takes a video of the queue, reads it without the lock, keeps its frames and posts the call after a read.
void DvdVideoFrames::run() {
    std::unique_lock lock(mutex_);
    while (true) {
        wake_.wait(lock, [this] {
            /// Tells if there is work or a stop.
            return stop_ || !queue_.empty();
        });
        if (stop_) {
            return;
        }
        const Key key = queue_.front();
        queue_.pop_front();
        busy_ = true;
        lock.unlock();
        media::VideoFrameRequest request;
        request.fps = fps;
        request.start = key.second;
        auto read = media::read_video_frames(dvd_full_path(key.first, base_), request, &cancel_);
        Frames frames;
        if (read.ok()) {
            frames.reserve(read.value().size());
            for (const auto& f : read.value()) {
                frames.push_back(to_image(f));
            }
        }
        lock.lock();
        videos_[key] = std::move(frames);
        if (post_ && on_loaded_ && !stop_) {
            std::weak_ptr<bool> alive = alive_;
            lock.unlock();  // A post function can run the call at once, and the call can ask for frames.
            post_([this, alive] {
                /// Calls the function after a read when the reader still lives.
                if (alive.lock()) {
                    on_loaded_();
                }
            });
            lock.lock();
        }
        // The read ends after the post, so that wait() gives the call in the queue of the post function.
        busy_ = false;
        wake_.notify_all();
    }
}

}  // namespace dc::dub::app
