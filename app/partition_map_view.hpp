// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The disk map of the Explore › Partitions page: one bar for the whole drive, with a block for each partition and
/// each free range, in the order of the disk and in proportion to their sizes (each block has a minimum width, so
/// that a small partition can be seen and clicked). The color of a block tells its file system; a logical partition
/// is drawn inside the band of the extended partition. A click selects a block, a double click activates it, a right
/// click selects it and asks for its menu, and the left and right arrow keys select the block before and after.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::dub::app {

/// One block of the disk map.
struct PartitionBlock {
    u64 first{0};             ///< The first sector.
    u64 sectors{0};           ///< The number of sectors.
    u32 number{0};            ///< The partition, or 0 for free space.
    bool logical{false};      ///< A logical partition of an MBR or an Atari table.
    std::string title;        ///< The first line, for example "#2  FAT32".
    std::string detail;       ///< The second line, for example "512.0 MiB".
    std::string file_system;  ///< The file system that picks the color, for example "FAT32". Empty is unknown.
};

/// The disk map widget.
class PartitionMapView : public ui::Widget {
public:
    /// The height of the bar, in pixels.
    static constexpr f32 bar_height = 64.0f;
    /// The least width of a block, in pixels.
    static constexpr f32 min_block_width = 22.0f;

    /// Makes an empty map.
    PartitionMapView() = default;

    /// Sets the blocks, in the order of the disk. The selection is cleared.
    void set_blocks(std::vector<PartitionBlock> blocks);
    /// Gives the blocks.
    [[nodiscard]] const std::vector<PartitionBlock>& blocks() const noexcept { return blocks_; }
    /// Selects a block by its index, or nothing with an index past the end. It does not call the select function.
    void select(usize index) noexcept { selected_ = index < blocks_.size() ? index : npos; }
    /// Gives the index of the selected block, or npos.
    [[nodiscard]] usize selected() const noexcept { return selected_; }
    /// Sets the function to call when the user selects a block, with its index.
    void on_select(std::function<void(usize)> fn) { on_select_ = std::move(fn); }
    /// Sets the function to call when the user double-clicks a block or presses Enter, with its index.
    void on_activate(std::function<void(usize)> fn) { on_activate_ = std::move(fn); }
    /// Sets the function to call when the user right-clicks a block, with its index and the point of the click.
    void on_context(std::function<void(usize, ui::Point)> fn) { on_context_ = std::move(fn); }

    /// Gives the rectangle of a block in window coordinates. It splits the width of the bar so that each block has
    /// min_block_width and the rest is in proportion to the sectors.
    [[nodiscard]] ui::Rect block_rect(usize index) const noexcept;
    /// Gives the index of the block at a point, or npos.
    [[nodiscard]] usize block_at(ui::Point p) const noexcept;
    /// Gives the color of a file system name, in any case: one color for each family (FAT, exFAT, NTFS, the Linux
    /// file systems, HFS, swap, ISO 9660 and UDF), and a gray for an unknown one.
    [[nodiscard]] static ui::Color file_system_color(std::string_view file_system) noexcept;

    /// The map takes the keyboard focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives the name for screen readers.
    [[nodiscard]] std::string accessible_name() const override { return "Disk map"; }
    /// Gives the selected block for screen readers.
    [[nodiscard]] std::string accessible_value() const override;

    /// The index of no block.
    static constexpr usize npos = static_cast<usize>(-1);

protected:
    /// Takes the available width and bar_height.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Paints the blocks, their texts and the selection.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;
    /// Selects the block under the pointer, activates it on a double click and asks for its menu on a right click.
    bool on_pointer(ui::Context& ctx, const ui::PointerEvent& event) override;
    /// Moves the selection with the arrow keys, and activates it with Enter.
    bool on_key(ui::Context& ctx, const ui::KeyEvent& event) override;

private:
    /// Sets the selection, calls the select function and asks for a repaint.
    void choose(ui::Context& ctx, usize index);
    /// Computes the left edge of each block and the right edge of the last one for the width of the bar.
    void compute_edges(f32 width) const;

    std::vector<PartitionBlock> blocks_;
    usize selected_{npos};
    mutable std::vector<f32> edges_;  ///< The x of each edge from the left of the bar: blocks_.size() + 1 values.
    mutable f32 edges_width_{-1.0f};  ///< The width of the bar that edges_ is for.
    std::function<void(usize)> on_select_;
    std::function<void(usize)> on_activate_;
    std::function<void(usize, ui::Point)> on_context_;
};

}  // namespace dc::dub::app
