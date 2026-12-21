// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A painter for the app tests: it counts the drawing calls, so that a test can paint a page or a view without a
/// window.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include <memory>

namespace dc::dub::app {

/// A painter that counts the calls, to paint the page without a window.
class CountingPainter final : public ui::Painter {
public:
    usize calls{0};   ///< The drawing calls.
    usize texts{0};   ///< The draw_text calls.
    usize arcs{0};    ///< The stroke_arc calls.
    usize images{0};  ///< The draw_image calls.

    /// Counts the call.
    void fill_rect(const ui::Rect& /*r*/, ui::Color /*color*/, f32 /*radius*/) override { ++calls; }
    /// Counts the call.
    void stroke_rect(const ui::Rect& /*r*/, const ui::Stroke& /*stroke*/, f32 /*radius*/) override { ++calls; }
    /// Counts the call.
    void fill_circle(ui::Point /*center*/, f32 /*radius*/, ui::Color /*color*/) override { ++calls; }
    /// Counts the call.
    void stroke_circle(ui::Point /*center*/, f32 /*radius*/, const ui::Stroke& /*stroke*/) override { ++calls; }
    /// Counts the call and the arc.
    void stroke_arc(ui::Point /*c*/, f32 /*r*/, f32 /*start*/, f32 /*sweep*/, const ui::Stroke& /*s*/) override {
        ++calls;
        ++arcs;
    }
    /// Counts the call.
    void stroke_line(ui::Point /*a*/, ui::Point /*b*/, const ui::Stroke& /*stroke*/) override { ++calls; }
    /// Counts the call.
    void fill_path(const ui::Path& /*path*/, ui::Color /*color*/) override { ++calls; }
    /// Counts the call.
    void stroke_path(const ui::Path& /*path*/, const ui::Stroke& /*stroke*/) override { ++calls; }
    /// Counts the call and the text.
    void draw_text(const ui::TextRun& /*run*/, ui::Point /*origin*/, ui::Color /*color*/) override {
        ++calls;
        ++texts;
    }
    /// Counts the call and the image.
    void draw_image(const std::shared_ptr<const ui::Image>& /*image*/, const ui::Rect& /*dest*/,
                    const ui::ImageStyle& /*style*/) override {
        ++calls;
        ++images;
    }
    /// Does nothing.
    void push_clip(const ui::Rect& /*r*/) override {}
    /// Does nothing.
    void pop_clip() override {}
    /// Gives the drawing calls.
    [[nodiscard]] usize draw_count() const noexcept override { return calls; }
};

}  // namespace dc::dub::app
