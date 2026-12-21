// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The shared parts of the pages of the window: PageBase (the root, the shell, the post function and the notices) and
/// BackgroundWorker (the one worker thread of a page and its cancel flag). A page derives from both. The free
/// functions make the table columns and the date texts that many pages show.

#include <deckcast/base/types.hpp>
#include <deckcast/fs/volume.hpp>
#include <deckcast/ui/ui.hpp>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dc::dub::app {

class Shell;

/// Runs a function on the UI thread. A worker thread sends its results back with it.
using Poster = std::function<void(std::function<void()>)>;

/// Gives a table column that a click on the header does not sort.
[[nodiscard]] ui::Column table_column(std::string title, f32 width, f32 flex, bool numeric = false);

/// Gives a date as "YYYY-MM-DD HH:MM", or an empty text for a date that is not set.
[[nodiscard]] std::string date_text(const fs::DateTime& date);

/// The base class of each page of the window. It keeps the root, the shell and the post function, and shows one notice
/// at a time from notices_ (one notice for each kind). The page owns its widgets; the root and the shell must live
/// longer than the page.
class PageBase {
public:
    PageBase(const PageBase&) = delete;
    PageBase& operator=(const PageBase&) = delete;
    PageBase(PageBase&&) = delete;
    PageBase& operator=(PageBase&&) = delete;

    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;

protected:
    /// Keeps the root, the shell and the post function.
    PageBase(ui::Root& root, Shell& shell, Poster post);
    /// Destroys the page.
    virtual ~PageBase() = default;

    /// Shows the notice of the kind with the title and the detail, and hides the others. An empty title hides all
    /// notices. Then it calls notice_shown() and asks for a layout.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Asks for a layout and a repaint.
    void relayout();
    /// Is called by show_notice() before the layout. A page can override it, for example to log the notice. The
    /// default does nothing.
    virtual void notice_shown(ui::NoticeKind kind, const std::string& title, const std::string& detail);

    /// Starts the progress of a job: sets the bar to zero and shows the job and its step in the shell. It gives the
    /// progress callback for the worker thread. The callback posts each fraction to the UI thread. There, while
    /// active() gives true, it sets the bar and the shell job, calls also() when it is set, and asks for a repaint.
    [[nodiscard]] std::function<void(f64)> job_progress(ui::ProgressBar& bar, std::string job, std::string step,
                                                        std::function<bool()> active,
                                                        std::function<void(f64)> also = {});

    ui::Root& root_;                    ///< The root of the window.
    Shell& shell_;                      ///< The shell that holds the page.
    Poster post_;                       ///< Runs a function on the UI thread.
    std::vector<ui::Notice*> notices_;  ///< The notices of the page, one for each kind. build() fills it.
};

/// A mixin that gives a page one worker thread and a cancel flag. The page must call stop_worker() in its destructor,
/// before its own members are destroyed, because the job can use them.
class BackgroundWorker {
public:
    BackgroundWorker(const BackgroundWorker&) = delete;
    BackgroundWorker& operator=(const BackgroundWorker&) = delete;
    BackgroundWorker(BackgroundWorker&&) = delete;
    BackgroundWorker& operator=(BackgroundWorker&&) = delete;

    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

protected:
    /// Makes the mixin with no worker thread.
    BackgroundWorker() = default;
    /// Waits for the worker thread, if the page did not stop it.
    ~BackgroundWorker();

    /// Runs a job on the worker thread. It waits for the previous job first, then clears the cancel flag.
    void run_worker(std::function<void()> job);
    /// Asks the job to stop and waits for the worker thread.
    void stop_worker();
    /// Stops the job: sets the cancel flag and wakes a job that waits in wait_for_user(). It does not wait.
    void cancel_job();

    /// On the worker thread: waits until the UI thread calls resume_job() (for example when the user has put the next
    /// disk in the drive). It gives true to go on, and false when the job is cancelled.
    [[nodiscard]] bool wait_for_user();
    /// On the UI thread: lets a job that waits in wait_for_user() go on. A call before the wait is kept for it.
    void resume_job();

    std::atomic<bool> cancel_{false};  ///< Asks the job to stop. The job reads it.

private:
    std::thread worker_;
    std::mutex gate_mutex_;         // Guards resumed_.
    std::condition_variable gate_;  // Wakes wait_for_user().
    bool resumed_{false};           // resume_job() was called and no wait has used it yet.
};

}  // namespace dc::dub::app
