// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The CD-i preview (roadmap milestone 9, step 4). It plays a compiled disc the way the player
/// program does: it reads the scene table and the records from the disc, decodes the pictures and
/// the audio, runs the scene timers and the transitions, and does the hotspot actions. The window
/// program shows frame() and plays audio(). Because it reads the compiled disc, the author sees
/// what the disc holds, with the losses of the CD-i codings.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cdi.hpp>

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::dub {

/// One hotspot of the scene table.
struct CdiTableHotspot {
    s32 x{0};            ///< The left edge.
    s32 y{0};            ///< The top edge.
    s32 width{0};        ///< The width.
    s32 height{0};       ///< The height.
    u8 action{0};        ///< 0 none, 1 go to, 4 quit.
    u16 target{0xFFFF};  ///< The target scene.
};

/// One scene of the scene table.
struct CdiTableScene {
    u8 coding{5};                           ///< The video coding byte of the picture.
    u8 overlay_coding{0xFF};                ///< The video coding byte of the overlay, or 0xFF.
    u8 transition{0};                       ///< The transition (CdiTransition value).
    u8 audio_coding{0xFF};                  ///< The audio coding byte, or 0xFF.
    u16 transition_ms{0};                   ///< The transition length.
    u32 hold_ms{0};                         ///< The hold time, 0 for "until the audio ends".
    u8 end_action{0};                       ///< 0 none, 1 go to, 4 quit.
    u16 end_target{0xFFFF};                 ///< The target of the end action.
    std::string record;                     ///< The file name of the record in /CDI.
    std::vector<CdiTableHotspot> hotspots;  ///< The hotspots.
};

/// The scene table of a disc.
struct CdiSceneTable {
    u16 first{0};                       ///< The first scene.
    bool ntsc{false};                   ///< The display standard.
    std::vector<CdiTableScene> scenes;  ///< The scenes.
};

/// Reads a scene table (docs/cdi.md section 5). Fails on a bad header, a short table, or a
/// target scene that does not exist.
[[nodiscard]] Result<CdiSceneTable> parse_cdi_scene_table(std::span<const u8> bytes);

/// Plays a compiled CD-i disc.
class CdiPreview {
public:
    /// Opens a disc: reads the label and the scene table, then enters the first scene.
    [[nodiscard]] static Result<std::unique_ptr<CdiPreview>> open(fs::BlockSource& source);

    /// Gives the screen width in pixels.
    [[nodiscard]] u32 width() const noexcept { return width_; }
    /// Gives the screen height in lines.
    [[nodiscard]] u32 height() const noexcept { return height_; }
    /// Gives the scene table.
    [[nodiscard]] const CdiSceneTable& table() const noexcept { return table_; }
    /// Gives the number of the current scene.
    [[nodiscard]] usize scene() const noexcept { return scene_; }
    /// Gives the time in the current scene, in seconds.
    [[nodiscard]] f64 scene_time() const noexcept { return time_; }
    /// Tells if the title has ended (a quit action).
    [[nodiscard]] bool finished() const noexcept { return finished_; }

    /// Moves the time forward. When the scene ends, does its end action.
    [[nodiscard]] Result<void> advance(f64 seconds);
    /// Selects the point (x, y): does the action of the last hotspot that holds it, if any.
    /// Gives true when a hotspot was hit.
    [[nodiscard]] Result<bool> click(s32 x, s32 y);
    /// Goes to a scene, with its transition.
    [[nodiscard]] Result<void> go_to(usize scene);

    /// Gives the frame at the current time: 8-bit RGB, width × height × 3 bytes.
    [[nodiscard]] const std::vector<u8>& frame();
    /// Gives the decoded audio of the current scene: 16-bit samples, interleaved for stereo.
    [[nodiscard]] std::span<const s16> audio() const noexcept { return audio_; }
    /// Gives the sample rate of audio(), or 0 when the scene has no audio.
    [[nodiscard]] u32 audio_rate() const noexcept { return audio_rate_; }
    /// Gives the channel count of audio().
    [[nodiscard]] u16 audio_channels() const noexcept { return audio_channels_; }

private:
    /// Keeps the source.
    explicit CdiPreview(fs::CdiVolume volume) : volume_(std::move(volume)) {}
    /// Reads and decodes the record of a scene into the current picture and audio.
    Result<void> load(usize scene);
    /// Does an action: 1 go to, 4 quit.
    Result<void> act(u8 action, u16 target);

    fs::CdiVolume volume_;
    CdiSceneTable table_;
    u32 width_{384};
    u32 height_{280};
    usize scene_{0};
    f64 time_{0};
    bool finished_{false};
    std::vector<u8> picture_;   ///< The scene picture with the overlay on it.
    std::vector<u8> previous_;  ///< The picture of the scene before, for the transition.
    std::vector<u8> frame_;     ///< The last frame.
    std::vector<s16> audio_;
    u32 audio_rate_{0};
    u16 audio_channels_{1};
};

/// Mixes two pictures for a transition. progress goes from 0 (all from) to 1 (all to).
void cdi_transition_frame(u8 transition, f64 progress, std::span<const u8> from, std::span<const u8> to, u32 width,
                          u32 height, std::span<u8> out);

}  // namespace dc::dub
