// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "page.hpp"

#include "shell.hpp"

#include <cstdio>
#include <memory>
#include <utility>

namespace dc::dub::app {

/// Fills the title, the widths and the digit style, and turns sorting off.
ui::Column table_column(std::string title, f32 width, f32 flex, bool numeric) {
    ui::Column c;
    c.title = std::move(title);
    c.width = width;
    c.flex = flex;
    c.numeric = numeric;
    c.sortable = false;
    return c;
}

/// Formats the fields with zeros in front.
std::string date_text(const fs::DateTime& date) {
    if (!date.valid()) {
        return {};
    }
    char text[32];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d", date.year, date.month, date.day, date.hour,
                  date.minute);
    return text;
}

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

/// Resets the bar and the shell job, and gives a callback that posts each fraction to the UI thread.
std::function<void(f64)> PageBase::job_progress(ui::ProgressBar& bar, std::string job, std::string step,
                                                std::function<bool()> active, std::function<void(f64)> also) {
    bar.set_progress(0.0f);
    shell_.set_job(job, step, 0.0f);
    /// The parts of the job that each posted fraction uses. The posts share them, so a post is cheap to copy.
    struct Job {
        ui::ProgressBar& bar;
        std::string name;
        std::string step;
        std::function<bool()> active;
        std::function<void(f64)> also;
    };
    auto shared =
        std::make_shared<const Job>(Job{bar, std::move(job), std::move(step), std::move(active), std::move(also)});
    /// Posts the fraction to the UI thread.
    return [this, shared](f64 p) {
        /// Shows the fraction while the job is active.
        post_([this, shared, p] {
            if (!shared->active()) {
                return;
            }
            shared->bar.set_progress(static_cast<f32>(p));
            shell_.set_job(shared->name, shared->step, static_cast<f32>(p));
            if (shared->also) {
                shared->also(p);
            }
            root_.context().invalidate();
        });
    };
}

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
