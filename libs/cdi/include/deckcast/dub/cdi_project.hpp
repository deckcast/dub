// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The CD-i project model of Dub (roadmap milestone 9, step 3). A project is a set of scenes. Each
/// scene shows a picture on plane A, an optional overlay on plane B, plays one audio track, and
/// has hotspots that the user selects with the pointer. Dub saves a project as a JSON file next to
/// its picture and audio files.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/cdi_audio.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The display standard of the title. It sets the screen size in normal resolution.
enum class CdiScreen : u8 {
    pal,   ///< 384 × 280 pixels, 50 Hz.
    ntsc,  ///< 384 × 240 pixels, 60 Hz.
};

/// Gives the width of the screen in pixels (normal resolution).
[[nodiscard]] constexpr u32 cdi_screen_width(CdiScreen) noexcept {
    return 384;
}

/// Gives the height of the screen in lines.
[[nodiscard]] constexpr u32 cdi_screen_height(CdiScreen s) noexcept {
    return s == CdiScreen::pal ? 280 : 240;
}

/// The coding of a picture on the disc.
enum class CdiPictureCoding : u8 {
    dyuv,   ///< Natural pictures (photographs). Plane A only.
    clut7,  ///< 128 colours from a colour table.
    rl7,    ///< 128 colours, run-length coded. Good for graphics with large areas of one colour.
};

/// The change from one scene to the next.
enum class CdiTransition : u8 {
    cut,         ///< The new picture shows at once.
    dissolve,    ///< The new picture fades in over the old one.
    wipe_left,   ///< The new picture comes in from the right edge to the left.
    wipe_right,  ///< The new picture comes in from the left edge to the right.
    wipe_up,     ///< The new picture comes in from the bottom edge.
    wipe_down,   ///< The new picture comes in from the top edge.
    mosaic,      ///< The old picture breaks into blocks, then the new one comes out of blocks.
};

/// What happens when the user selects a hotspot, or when a scene ends.
enum class CdiActionKind : u8 {
    none,      ///< Nothing.
    go_to,     ///< Go to the scene named by target.
    next,      ///< Go to the next scene in the list.
    previous,  ///< Go to the previous scene in the list.
    quit,      ///< End the title. The player resets.
};

/// An action and its target scene.
struct CdiAction {
    CdiActionKind kind{CdiActionKind::none};  ///< The kind of action.
    std::string target;                       ///< The scene id, for go_to.
    /// Compares all fields.
    friend bool operator==(const CdiAction&, const CdiAction&) = default;
};

/// A rectangle in screen pixels.
struct CdiRect {
    s32 x{0};       ///< The left edge.
    s32 y{0};       ///< The top edge.
    s32 width{0};   ///< The width.
    s32 height{0};  ///< The height.
    /// Compares all fields.
    friend bool operator==(const CdiRect&, const CdiRect&) = default;
};

/// An area of the screen that the user can select.
struct CdiHotspot {
    std::string name;  ///< A name for the author.
    CdiRect area;      ///< The area.
    CdiAction action;  ///< The action when the user selects it.
    /// Compares all fields.
    friend bool operator==(const CdiHotspot&, const CdiHotspot&) = default;
};

/// One scene of the title.
struct CdiScene {
    std::string id;                                          ///< A unique id: 1 to 16 of a-z, 0-9, '_'.
    std::string name;                                        ///< A name for the author.
    std::string picture;                                     ///< The picture file, relative to the project file.
    CdiPictureCoding coding{CdiPictureCoding::dyuv};         ///< The coding of the picture.
    std::string overlay;                                     ///< An optional plane B picture (CLUT7 or RL7).
    CdiPictureCoding overlay_coding{CdiPictureCoding::rl7};  ///< The coding of the overlay.
    std::string audio;                                       ///< An optional audio file.
    formats::CdiAudioFormat audio_format;                    ///< The level and channels of the audio on the disc.
    u32 hold_ms{0};                                          ///< The time to show the scene. 0: until the audio ends.
    CdiAction on_end{CdiActionKind::none, {}};               ///< The action when the time ends.
    CdiTransition transition{CdiTransition::cut};            ///< The transition into this scene.
    u32 transition_ms{0};                                    ///< The length of the transition.
    std::vector<CdiHotspot> hotspots;                        ///< The hotspots.
    /// Compares all fields.
    friend bool operator==(const CdiScene&, const CdiScene&) = default;
};

/// A CD-i title.
struct CdiProject {
    std::string title;                 ///< The volume label and album name: 1 to 32 characters.
    std::string publisher;             ///< The publisher name.
    std::string preparer;              ///< The data preparer name. Empty gives "DeckCast Dub".
    CdiScreen screen{CdiScreen::pal};  ///< The display standard.
    std::string first_scene;           ///< The id of the scene that starts the title.
    std::vector<CdiScene> scenes;      ///< The scenes, in list order.
    /// Compares all fields.
    friend bool operator==(const CdiProject&, const CdiProject&) = default;
};

/// One problem that validate_cdi_project found.
struct CdiProjectIssue {
    std::string scene;    ///< The scene id, or empty for the project.
    std::string message;  ///< The problem, for the author.
};

/// Tells whether a scene id is valid: 1 to 16 of a-z, 0-9 and '_'.
[[nodiscard]] bool valid_cdi_scene_id(std::string_view id) noexcept;

/// Gives the index of a scene, or -1 when no scene has that id.
[[nodiscard]] s64 find_cdi_scene(const CdiProject& project, std::string_view id) noexcept;

/// Checks a project: a title, at least one scene, valid and unique ids, a first scene that exists,
/// a picture for each scene, action targets that exist, hotspots inside the screen, and an
/// overlay coding that plane B can show. An empty list means that the project can be compiled.
[[nodiscard]] std::vector<CdiProjectIssue> validate_cdi_project(const CdiProject& project);

/// Writes a project as JSON text.
[[nodiscard]] std::string cdi_project_to_json(const CdiProject& project);

/// Reads a project from JSON text. Unknown keys are ignored; missing keys keep their defaults.
[[nodiscard]] Result<CdiProject> cdi_project_from_json(std::string_view text);

/// Saves a project to a file.
[[nodiscard]] Result<void> save_cdi_project(const CdiProject& project, const std::filesystem::path& file);

/// Loads a project from a file.
[[nodiscard]] Result<CdiProject> load_cdi_project(const std::filesystem::path& file);

}  // namespace dc::dub
