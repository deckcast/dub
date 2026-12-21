// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The moving pictures of the menu editor (roadmap milestone 7, step 9). DvdVideoFrames reads the small frames of the
/// videos of a menu (the background video and the moving buttons) on its own thread with media::read_video_frames():
/// 12 frames a second, 320 × 240, at most 60 s from the start time of each video. The menu canvas asks for the frame
/// of a video at a time, and the video loops at the end of its frames. Until the frames of a video are read, the
/// canvas shows its first frame from the picture cache.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/ui/image.hpp>

#include "page.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace dc::dub::app {

/// Reads and keeps the frames of the videos of the menus. Make it and use it on the UI thread.
class DvdVideoFrames {
public:
    /// The frames in a second of the editor.
    static constexpr f64 fps = 12.0;

    /// Makes the reader. Relative paths are read from the base folder. post runs a function on the UI thread, where
    /// on_loaded is called each time the frames of a video are read.
    DvdVideoFrames(std::filesystem::path base, Poster post, std::function<void()> on_loaded);
    /// Stops the read and waits for the thread.
    ~DvdVideoFrames();
    DvdVideoFrames(const DvdVideoFrames&) = delete;
    DvdVideoFrames& operator=(const DvdVideoFrames&) = delete;
    DvdVideoFrames(DvdVideoFrames&&) = delete;
    DvdVideoFrames& operator=(DvdVideoFrames&&) = delete;

    /// Gives the frame of a video (as the project names it) that starts at a time in the file (ticks), at a time
    /// from its start (ticks). The video loops at the end of its frames. It gives nullptr while the frames are not
    /// read, or when the video cannot be read. The first call for a video starts its read.
    [[nodiscard]] std::shared_ptr<const ui::Image> frame(const std::string& path, s64 start, s64 time);
    /// Gives the videos of the items of a page with their start times (dvd_page_videos()), or none when a length
    /// cannot be read. It keeps the result until the page or the titles change.
    [[nodiscard]] const std::vector<DvdItemVideo>& page_videos(const dvd::Project& project, const dvd::MenuPage& page);
    /// Gives the length that a menu plays (dvd_menu_play_length()), or 0.5 s when a file cannot be read. It keeps the
    /// result until the menu changes.
    [[nodiscard]] s64 play_length(const dvd::Menu& menu);
    /// Gives the length of the read frames of a video in ticks, or 0 while they are not read.
    [[nodiscard]] s64 length(const std::string& path, s64 start);
    /// Tells if a read waits or runs.
    [[nodiscard]] bool loading();
    /// Waits until no read waits or runs. The tests use it.
    void wait();

private:
    /// The key of a video: its path and its start time.
    using Key = std::pair<std::string, s64>;
    /// The frames of a video (empty when it cannot be read).
    using Frames = std::vector<std::shared_ptr<const ui::Image>>;

    /// Reads the videos of the queue on the thread until the stop.
    void run();

    std::filesystem::path base_;                        ///< The folder of relative paths.
    dvd::MenuPage videos_page_;                         ///< The page of videos_of_page_.
    std::vector<dvd::Title> videos_titles_;             ///< The titles when videos_of_page_ was found.
    std::vector<DvdItemVideo> videos_of_page_;          ///< The videos of the last page.
    std::map<u64, std::pair<dvd::Menu, s64>> lengths_;  ///< The play length of each menu, with the menu it is for.
    Poster post_;                                       ///< Runs a function on the UI thread.
    std::function<void()> on_loaded_;                   ///< Called on the UI thread after a read.
    std::shared_ptr<bool> alive_;                       ///< Lives as long as this object; posted calls check it.
    std::mutex mutex_;                                  ///< Guards the members below.
    std::condition_variable wake_;                      ///< Wakes the thread and wait().
    std::map<Key, Frames> videos_;                      ///< The read videos.
    std::deque<Key> queue_;                             ///< The videos to read.
    bool busy_{false};                                  ///< The thread reads a video.
    bool stop_{false};                                  ///< Asks the thread to stop.
    std::atomic<bool> cancel_{false};                   ///< Stops the read now.
    std::thread thread_;                                ///< The reader thread, made by the first read.
};

}  // namespace dc::dub::app
