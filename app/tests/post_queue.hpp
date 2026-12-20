// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// PostQueue: the post function of a page test. The worker thread of a page posts its results to the queue, and the
/// test runs them on its own thread, as the event loop of the window does.

#include <deque>
#include <functional>
#include <mutex>

#include "page.hpp"

namespace dc::dub::test {

/// A queue of posted functions that the test runs on its own thread, as the event loop does.
class PostQueue {
public:
    /// Gives the post function of the queue.
    app::Poster poster() {
        return [this](std::function<void()> fn) {
            const std::lock_guard lock(mutex_);
            queue_.push_back(std::move(fn));
        };
    }

    /// Runs the posted functions until the queue is empty, and tells if it ran one.
    bool drain() {
        bool ran = false;
        for (;;) {
            std::function<void()> fn;
            {
                const std::lock_guard lock(mutex_);
                if (queue_.empty()) {
                    return ran;
                }
                fn = std::move(queue_.front());
                queue_.pop_front();
            }
            fn();
            ran = true;
        }
    }

private:
    std::mutex mutex_;
    std::deque<std::function<void()>> queue_;
};

}  // namespace dc::dub::test
