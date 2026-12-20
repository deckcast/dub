// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "page.hpp"

#include <utility>

namespace dc::dub::app {

/// Keeps the root, the shell and the post function.
PageBase::PageBase(ui::Root& root, Shell& shell, Poster post) : root_(root), shell_(shell), post_(std::move(post)) {}

/// Shows one notice and hides the others, then asks for a layout.
void PageBase::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
    notice_shown(kind, title, detail);
    for (auto* n : notices_) {
        const bool show = !title.empty() && n->kind() == kind;
        n->set_visible(show);
        if (show) {
            n->set_text(title, detail);
        }
    }
    relayout();
}

/// Gives the accessible name of the visible notice.
std::string PageBase::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Asks the context of the root for a layout and a repaint.
void PageBase::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

/// Does nothing: a page overrides it to act on a notice.
void PageBase::notice_shown(ui::NoticeKind /*kind*/, const std::string& /*title*/, const std::string& /*detail*/) {}

/// Joins the worker thread if it still runs.
BackgroundWorker::~BackgroundWorker() {
    wait_for_worker();
}

/// Joins the worker thread.
void BackgroundWorker::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Waits for the previous job, clears the cancel flag and the resume of an earlier job, and starts the job.
void BackgroundWorker::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    {
        const std::lock_guard lock(gate_mutex_);
        resumed_ = false;
    }
    worker_ = std::thread(std::move(job));
}

/// Stops the job, then joins the worker thread.
void BackgroundWorker::stop_worker() {
    cancel_job();
    wait_for_worker();
}

/// Sets the cancel flag under the lock of the gate, then wakes the waiting job.
void BackgroundWorker::cancel_job() {
    {
        const std::lock_guard lock(gate_mutex_);
        cancel_ = true;
    }
    gate_.notify_all();
}

/// Waits for a resume or a cancel, then uses the resume.
bool BackgroundWorker::wait_for_user() {
    std::unique_lock lock(gate_mutex_);
    /// Tells if the wait ends.
    gate_.wait(lock, [this] { return resumed_ || cancel_.load(); });
    if (cancel_) {
        return false;
    }
    resumed_ = false;
    return true;
}

/// Keeps the resume under the lock, then wakes the waiting job.
void BackgroundWorker::resume_job() {
    {
        const std::lock_guard lock(gate_mutex_);
        resumed_ = true;
    }
    gate_.notify_all();
}

}  // namespace dc::dub::app
