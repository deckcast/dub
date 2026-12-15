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

/// Waits for the previous job, clears the cancel flag and starts the job.
void BackgroundWorker::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Sets the cancel flag and joins the worker thread.
void BackgroundWorker::stop_worker() {
    cancel_ = true;
    wait_for_worker();
}

}  // namespace dc::dub::app
