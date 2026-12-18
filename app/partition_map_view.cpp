// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "partition_map_view.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace dc::dub::app {

namespace {

/// One family of file systems: a part of its name in lower case and its color.
struct FamilyColor {
    std::string_view part;  ///< A part of the name, for example "fat".
    u32 rgb;                ///< The color.
};

/// The colors of the families, in the order of the search ("exfat" before "fat").
constexpr std::array<FamilyColor, 11> kFamilyColors{{
    {"exfat", 0x2E9E6B},
    {"fat", 0x3FB950},
    {"ntfs", 0x2AA8C4},
    {"ext", 0x4A6FD0},
    {"btrfs", 0x8A63D2},
    {"xfs", 0x6E5BB8},
    {"hfs", 0xD4A72C},
    {"apfs", 0xC9892B},
    {"swap", 0xC4574B},
    {"iso", 0xB0679E},
    {"udf", 0xB0679E},
}};

/// The color of a partition with an unknown file system.
constexpr u32 kUnknownColor = 0x7D8590;

/// The text style of the block titles.
ui::TextStyle title_style(const ui::Theme& t) {
    return {t.metrics.caption_size, 600, 100, false};
}

/// The text style of the block details.
ui::TextStyle detail_style(const ui::Theme& t) {
    return {t.metrics.small_size, 400, 100, true};
}

}  // namespace

/// Keeps the blocks, clears the selection and the cached edges.
void PartitionMapView::set_blocks(std::vector<PartitionBlock> blocks) {
    blocks_ = std::move(blocks);
    selected_ = npos;
    edges_width_ = -1.0f;
}

/// Gives each block min_block_width (or an equal part when the bar is too narrow for that) and splits the rest of
/// the width in proportion to the sectors.
void PartitionMapView::compute_edges(f32 width) const {
    if (width == edges_width_ && edges_.size() == blocks_.size() + 1) {
        return;
    }
    edges_width_ = width;
    edges_.assign(blocks_.size() + 1, 0.0f);
    if (blocks_.empty()) {
        return;
    }
    u64 total = 0;
    for (const auto& b : blocks_) {
        total += b.sectors;
    }
    const auto count = static_cast<f32>(blocks_.size());
    const f32 least = std::min(min_block_width, width / count);
    const f32 rest = std::max(width - least * count, 0.0f);
    f64 sum = 0;
    for (usize i = 0; i < blocks_.size(); ++i) {
        sum += total == 0 ? 1.0 / static_cast<f64>(blocks_.size())
                          : static_cast<f64>(blocks_[i].sectors) / static_cast<f64>(total);
        edges_[i + 1] = least * static_cast<f32>(i + 1) + rest * static_cast<f32>(sum);
    }
    edges_.back() = width;
}

/// Uses the cached edges for the width of the bounds.
ui::Rect PartitionMapView::block_rect(usize index) const noexcept {
    const ui::Rect& b = bounds();
    compute_edges(b.width);
    if (index >= blocks_.size()) {
        return {};
    }
    const f32 inset = blocks_[index].logical ? 8.0f : 0.0f;
    return {b.x + edges_[index], b.y + inset, edges_[index + 1] - edges_[index], b.height - 2.0f * inset};
}

/// Looks for the edge on the left of the point.
usize PartitionMapView::block_at(ui::Point p) const noexcept {
    const ui::Rect& b = bounds();
    if (p.y < b.y || p.y > b.bottom() || p.x < b.x || p.x > b.right()) {
        return npos;
    }
    compute_edges(b.width);
    const auto it = std::upper_bound(edges_.begin(), edges_.end(), p.x - b.x);
    const auto index = static_cast<usize>(it - edges_.begin());
    return index == 0 || index > blocks_.size() ? npos : index - 1;
}

/// Looks for the first family whose part is in the name in lower case.
ui::Color PartitionMapView::file_system_color(std::string_view file_system) noexcept {
    std::array<char, 32> lower{};
    const usize n = std::min(file_system.size(), lower.size());
    for (usize i = 0; i < n; ++i) {
        lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(file_system[i])));
    }
    const std::string_view name(lower.data(), n);
    for (const auto& f : kFamilyColors) {
        if (name.find(f.part) != std::string_view::npos) {
            return ui::Color::hex(f.rgb);
        }
    }
    return ui::Color::hex(kUnknownColor);
}

/// Gives the two lines of the selected block, or an empty text.
std::string PartitionMapView::accessible_value() const {
    if (selected_ >= blocks_.size()) {
        return {};
    }
    return blocks_[selected_].title + ", " + blocks_[selected_].detail;
}

/// Takes the available width and the height of the bar.
ui::Size PartitionMapView::measure_content(ui::Context& /*ctx*/, ui::Size available) {
    return {available.width, bar_height};
}

/// Paints the band of the extended partition under the logical blocks, then each block: a field with a band of the
/// color of its file system at the top (free space has no band), its two lines of text when they fit, and a border.
/// The selected block gets the focus color.
void PartitionMapView::paint(ui::Painter& p, ui::Context& ctx) const {
    const ui::Palette& c = ctx.theme().colors;
    const ui::Rect& b = bounds();
    compute_edges(b.width);
    p.fill_rect(b, c.control);
    p.push_clip(b);
    for (usize i = 0; i < blocks_.size(); ++i) {
        const PartitionBlock& block = blocks_[i];
        if (block.logical) {
            const ui::Rect band = {b.x + edges_[i], b.y, edges_[i + 1] - edges_[i], b.height};
            p.fill_rect(band, c.accent.with_alpha(0.18f));
        }
        const ui::Rect r = block_rect(i);
        const ui::Rect inner = {r.x + 1.5f, r.y + 1.5f, std::max(r.width - 3.0f, 0.0f), r.height - 3.0f};
        const bool free = block.number == 0;
        p.fill_rect(inner, free ? c.control : c.field, 3.0f);
        if (!free) {
            p.fill_rect({inner.x, inner.y, inner.width, 6.0f}, file_system_color(block.file_system), 3.0f);
        }
        p.push_clip(inner);
        const auto& title = ctx.font().shape(block.title, title_style(ctx.theme()));
        const auto& detail = ctx.font().shape(block.detail, detail_style(ctx.theme()));
        const f32 mid = inner.y + inner.height / 2.0f + 3.0f;
        if (title.width + 8.0f <= inner.width) {
            p.draw_text(title, {inner.x + (inner.width - title.width) / 2.0f, mid - title.descent - 1.0f},
                        free ? c.text_muted : c.text);
        }
        if (detail.width + 8.0f <= inner.width) {
            p.draw_text(detail, {inner.x + (inner.width - detail.width) / 2.0f, mid + detail.ascent + 1.0f},
                        c.text_muted);
        }
        p.pop_clip();
        p.stroke_rect(inner, {c.line_strong, 1}, 3.0f);
    }
    if (selected_ < blocks_.size()) {
        const ui::Rect r = block_rect(selected_);
        p.stroke_rect({r.x + 1.0f, r.y + 1.0f, std::max(r.width - 2.0f, 0.0f), r.height - 2.0f},
                      {focused() ? c.focus : c.accent, 2}, 3.0f);
    }
    p.pop_clip();
}

/// Selects on a press of the left or the right button, activates on a double click of the left button, and asks for
/// the menu on the right button.
bool PartitionMapView::on_pointer(ui::Context& ctx, const ui::PointerEvent& event) {
    const bool left = event.button == ui::PointerButton::left;
    if (event.type != ui::PointerType::down || (!left && event.button != ui::PointerButton::right)) {
        return false;
    }
    ctx.root().set_focus(this);
    const usize index = block_at(event.position);
    if (index == npos) {
        return true;
    }
    choose(ctx, index);
    if (left && event.clicks >= 2 && on_activate_) {
        on_activate_(index);
    } else if (!left && on_context_) {
        on_context_(index, event.position);
    }
    return true;
}

/// Selects the block on the left or the right, and activates the selected block with Enter.
bool PartitionMapView::on_key(ui::Context& ctx, const ui::KeyEvent& event) {
    if (event.type != ui::KeyType::down || blocks_.empty()) {
        return false;
    }
    switch (event.key) {
        case ui::Key::left: choose(ctx, selected_ == npos || selected_ == 0 ? 0 : selected_ - 1); return true;
        case ui::Key::right:
            choose(ctx, selected_ == npos ? 0 : std::min(selected_ + 1, blocks_.size() - 1));
            return true;
        case ui::Key::enter:
            if (selected_ != npos && on_activate_) {
                on_activate_(selected_);
            }
            return true;
        default: return false;
    }
}

/// Keeps the index, tells the page and repaints.
void PartitionMapView::choose(ui::Context& ctx, usize index) {
    selected_ = index;
    if (on_select_) {
        on_select_(index);
    }
    ctx.invalidate();
}

}  // namespace dc::dub::app
