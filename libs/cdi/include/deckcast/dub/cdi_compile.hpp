// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Compiles a CD-i project to a disc track (roadmap milestone 9, step 6). For each scene the
/// compiler encodes the picture, the overlay and the audio, and plans one real-time record. It
/// writes the scene table that the player program reads, the player program, and the files, with
/// the disc label that names the player program. The layout is in docs/cdi.md.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/cdi_project.hpp>
#include <deckcast/formats/pcm.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/cdi.hpp>

#include <string>
#include <vector>

namespace dc::dub {

/// A decoded picture: 8-bit RGB, 3 bytes for each pixel, rows from the top.
struct CdiSourcePicture {
    u32 width{0};         ///< The width in pixels.
    u32 height{0};        ///< The height in pixels.
    std::vector<u8> rgb;  ///< width × height × 3 bytes.
};

/// Gives the pictures and the audio of a project. The window program decodes files; the tests
/// give made-up data.
class CdiAssetSource {
public:
    /// Closes the source.
    virtual ~CdiAssetSource() = default;
    /// Gives a decoded picture. path is the text of the project file.
    [[nodiscard]] virtual Result<CdiSourcePicture> picture(const std::string& path) = 0;
    /// Gives decoded audio at the sample rate and the channel count of the disc.
    [[nodiscard]] virtual Result<formats::PcmAudio> audio(const std::string& path, u32 sample_rate, u16 channels) = 0;
};

/// Options for compile_cdi_project.
struct CdiCompileOptions {
    std::vector<u8> player;         ///< The player program (an OS-9 program module). Empty: the built-in Dub player.
    u32 picture_deadline_ms{2000};  ///< The time in which the pictures of a scene must be read from the disc.
    fs::DateTime date;              ///< The date of the files and the label.
};

/// A note for the author: the disc is made, but a scene does not play as planned.
struct CdiCompileWarning {
    std::string scene;    ///< The scene id.
    std::string message;  ///< The note.
};

/// The result of a compile.
struct CdiCompiledDisc {
    fs::CdiBuildResult build;                 ///< The sectors and files written.
    std::vector<CdiCompileWarning> warnings;  ///< Rate problems and other notes.
    f64 play_seconds{0};                      ///< The sum of the record times of all scenes.
};

/// The path of the player program on the disc. The disc label names it.
inline constexpr const char* kCdiPlayerPath = "CMDS/cdi_dcplay";
/// The path of the scene table on the disc.
inline constexpr const char* kCdiSceneTablePath = "CDI/scenes.tbl";

/// Scales a picture to the screen size, keeps its aspect ratio and fills the edges with black.
[[nodiscard]] std::vector<u8> fit_cdi_picture(const CdiSourcePicture& picture, u32 width, u32 height);

/// Makes the scene table (docs/cdi.md): the scenes, their records, actions and hotspots, with
/// "next" and "previous" resolved to scene numbers. The project must be valid.
[[nodiscard]] std::vector<u8> make_cdi_scene_table(const CdiProject& project);

/// Gives the file name of the record of a scene, for example "s001.rtf" for scene 0.
[[nodiscard]] std::string cdi_scene_record_name(usize scene);

/// Compiles a valid project and writes one CD-i track to the sink (2352-byte blocks).
[[nodiscard]] Result<CdiCompiledDisc> compile_cdi_project(const CdiProject& project, CdiAssetSource& assets,
                                                          fs::BlockSink& sink, const CdiCompileOptions& options = {});

/// Gives the text of a cue sheet for a BIN file with one CD-i track.
[[nodiscard]] std::string cdi_cue_sheet(const std::string& bin_file_name);

}  // namespace dc::dub
