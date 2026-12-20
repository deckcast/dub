// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// A CD mastering project of Dub (milestone 6): the disc timeline of core (dc::mastering::Timeline)
/// with the decoded audio of its media files, the project file, the CUE import, and the exports to a
/// DDP fileset, to WAV and CUE, and to a CD writer. The media files are decoded to 44.1 kHz stereo
/// float in memory (about 10 MB for each minute). Decode and export on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/mastering/timecode.hpp>
#include <deckcast/mastering/timeline.hpp>
#include <deckcast/mastering/timeline_disc.hpp>
#include <deckcast/mastering/timeline_render.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dc::dub {

/// The name extension of a Dub CD project file.
inline constexpr std::string_view kCdProjectExtension = ".dubcd";

/// Audio decoded for a CD: 44.1 kHz stereo, and the tags of the file.
struct CdAudio {
    formats::PcmAudio audio;                                ///< 44.1 kHz stereo float.
    std::vector<std::pair<std::string, std::string>> tags;  ///< The tags of the file.
};

/// Decodes an audio file for a CD: FFmpeg to 44.1 kHz stereo, or the DSD to PCM converter of core for
/// DSF and DSDIFF files. It fails with conflict when cancel becomes true.
[[nodiscard]] Result<CdAudio> decode_cd_audio(const std::filesystem::path& file,
                                              const std::atomic<bool>* cancel = nullptr);

/// Gives the value of a tag of decoded audio, for example "title" or "album_artist", or an empty text. The case of
/// the letters of the key is not significant.
[[nodiscard]] std::string tag_value(const CdAudio& audio, std::string_view key);

/// One row of the track list of a project.
struct CdTrackRow {
    int number{0};          ///< The track number, from 1.
    u64 marker{0};          ///< The track marker.
    s64 start{0};           ///< The sector of index 1 on the timeline.
    s64 length{0};          ///< The sectors from index 1 to the end of the track.
    s64 pause{0};           ///< The sectors of the pause before the track (0 for track 1).
    usize indexes{0};       ///< The index markers in the track.
    std::string title;      ///< The title.
    std::string performer;  ///< The performer.
    std::string isrc;       ///< The ISRC.
};

/// A CD mastering project: the timeline and the audio of its media.
class CdProject {
public:
    /// Makes an empty project.
    CdProject() = default;

    /// Gives the timeline. Change it through the functions of the project, or through timeline() for
    /// edits that need no audio (markers, fades, the disc data).
    [[nodiscard]] mastering::Timeline& timeline() noexcept { return timeline_; }

    /// Gives the timeline.
    [[nodiscard]] const mastering::Timeline& timeline() const noexcept { return timeline_; }

    /// Gives the decoded audio of the media files.
    [[nodiscard]] const mastering::MediaAudio& audio() const noexcept { return audio_; }

    /// Gives the project file, or an empty path when the project was not saved.
    [[nodiscard]] const std::filesystem::path& file() const noexcept { return file_; }

    /// Tells if the timeline changed since the project was opened or saved.
    [[nodiscard]] bool modified() const noexcept { return timeline_.revision() != saved_revision_; }

    /// Decodes an audio file and adds it as a media file. Gives the media identifier.
    [[nodiscard]] Result<u64> add_file(const std::filesystem::path& file, const std::atomic<bool>* cancel = nullptr);

    /// Decodes audio files and appends each to the end of the disc, as "Insert Audio CD Track" does. The
    /// track title and performer come from the tags. All the files make one undo step "Add Audio Files".
    /// The progress gives 0 to 1.
    [[nodiscard]] Result<void> append_files(const std::vector<std::filesystem::path>& files,
                                            const std::function<void(f64)>& progress = {},
                                            const std::atomic<bool>* cancel = nullptr);

    /// Imports a CUE sheet: decodes each FILE (relative to the folder of the sheet) and replaces the
    /// timeline with the sheet ("Import CUE Sheet").
    [[nodiscard]] Result<void> import_cue(const std::filesystem::path& cue,
                                          const std::function<void(f64)>& progress = {},
                                          const std::atomic<bool>* cancel = nullptr);

    /// Opens a project file and decodes its media. Relative media paths are relative to the folder of the
    /// project file. It fails with not_found and the name of the first media file that is missing.
    [[nodiscard]] static Result<CdProject> open(const std::filesystem::path& file,
                                                const std::function<void(f64)>& progress = {},
                                                const std::atomic<bool>* cancel = nullptr);

    /// Saves the project. Media paths in the folder of the project file, or below it, become relative.
    [[nodiscard]] Result<void> save(const std::filesystem::path& file);

    /// Gives the render plan of the current timeline. The plan is made again only after a change.
    [[nodiscard]] Result<std::shared_ptr<const mastering::RenderPlan>> plan();

    /// Gives the track list.
    [[nodiscard]] std::vector<CdTrackRow> track_rows() const;

    /// Gives the "Project Time Remaining" text of the status bar, for example "Project Time Remaining:
    /// 01:12:31". A program that is too long gives a minus sign.
    [[nodiscard]] std::string time_remaining_text() const;

    /// Writes a DDP fileset. See dc::mastering::export_timeline_ddp().
    [[nodiscard]] Result<mastering::DiscExportReport> export_ddp(const std::filesystem::path& directory,
                                                                 const mastering::DiscExportOptions& options = {},
                                                                 const std::function<bool(f64)>& progress = {});

    /// Writes one WAV file and a CUE sheet. See dc::mastering::export_timeline_wav_cue().
    [[nodiscard]] Result<mastering::DiscExportReport> export_wav_cue(const std::filesystem::path& directory,
                                                                     std::string_view name,
                                                                     const mastering::DiscExportOptions& options = {},
                                                                     const std::function<bool(f64)>& progress = {});

    /// Makes the layout and the audio stream to burn the disc with cd::write_disc(). The caller keeps the
    /// project alive while the source runs.
    [[nodiscard]] Result<std::pair<mastering::TimelineDisc, mastering::DiscOutput>> burn_source(
        const mastering::DiscOutputOptions& options = {});

private:
    /// Adds decoded audio as a media file.
    [[nodiscard]] Result<u64> add_audio(const std::filesystem::path& file, CdAudio decoded);

    mastering::Timeline timeline_;                       ///< The timeline.
    mastering::MediaAudio audio_;                        ///< The decoded audio, by media identifier.
    std::filesystem::path file_;                         ///< The project file.
    u64 saved_revision_{0};                              ///< The revision at the last open or save.
    std::shared_ptr<const mastering::RenderPlan> plan_;  ///< The cached plan.
    u64 plan_revision_{~u64{0}};                         ///< The revision of the cached plan.
};

/// Formats the track list of a project as text in a time format, one line for each track: the number,
/// the start, the length, the pause, the ISRC and the title. For the command-line program.
[[nodiscard]] std::string format_track_list(const CdProject& project,
                                            mastering::TimeFormat format = mastering::TimeFormat::cd_time);

}  // namespace dc::dub
