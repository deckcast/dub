// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Convert › Audio files: converts audio files, one after the other, to FLAC, ALAC, WAV, AIFF, the lossy codecs of
/// the FFmpeg build (MP3, AAC, Opus, Vorbis), DSF or DSDIFF. The input is each file that the FFmpeg decoder of core
/// reads, and DSF and DSDIFF files (plain DSD or DST) through the DSD to PCM converter of core. PCM goes to DSD through
/// the modulator of core. The tags and the pictures stay. A conversion never changes the input files. Run it on a
/// worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The formats that an audio conversion writes.
enum class AudioOutput {
    flac,    ///< FLAC (.flac), 16 or 24 bits.
    alac,    ///< Apple Lossless (.m4a), 16 or 24 bits.
    wav,     ///< WAV (.wav), 16 or 24 bits or 32-bit float.
    aiff,    ///< AIFF (.aiff), 16 or 24 bits.
    mp3,     ///< MP3 (.mp3), when the FFmpeg build has LAME.
    aac,     ///< AAC-LC (.m4a).
    opus,    ///< Opus (.opus), when the FFmpeg build has libopus. The rate becomes 48 kHz.
    vorbis,  ///< Vorbis (.ogg), when the FFmpeg build has libvorbis.
    dsf,     ///< DSF (.dsf): one-bit DSD.
    dsdiff,  ///< DSDIFF (.dff): one-bit DSD.
};

/// The formats, in the order of the format list of the page.
inline constexpr std::array<AudioOutput, 10> kAudioOutputs{
    AudioOutput::flac, AudioOutput::alac, AudioOutput::wav,    AudioOutput::aiff, AudioOutput::mp3,
    AudioOutput::aac,  AudioOutput::opus, AudioOutput::vorbis, AudioOutput::dsf,  AudioOutput::dsdiff};

/// Gives the name of a format for the command line, for example "flac" or "dsdiff".
[[nodiscard]] const char* audio_output_key(AudioOutput output) noexcept;

/// Gives the name of a format for the window, for example "Apple Lossless (ALAC)".
[[nodiscard]] const char* audio_output_name(AudioOutput output) noexcept;

/// Gives the extension of the output files of a format, with the dot, for example ".dff".
[[nodiscard]] const char* audio_output_extension(AudioOutput output) noexcept;

/// Reads a name of audio_output_key(). It fails with invalid_argument for another name.
[[nodiscard]] Result<AudioOutput> parse_audio_output(std::string_view key);

/// Tells if a format keeps PCM samples exactly: FLAC, ALAC, WAV and AIFF.
[[nodiscard]] bool is_lossless_pcm(AudioOutput output) noexcept;

/// Tells if a format is one-bit DSD: DSF and DSDIFF.
[[nodiscard]] bool is_dsd_output(AudioOutput output) noexcept;

/// Tells if this build can write a format. The lossy codecs need their encoder in the FFmpeg build.
[[nodiscard]] bool can_write(AudioOutput output) noexcept;

/// The dither before the samples become 16 or 24-bit integers.
enum class AudioDither {
    none,    ///< Round to the nearest value.
    tpdf,    ///< Flat TPDF dither.
    shaped,  ///< TPDF dither with noise shaping: the Lipshitz filter at 44.1 kHz, first order at other rates.
};

/// Gives the name of a dither for the command line: "none", "tpdf" or "shaped".
[[nodiscard]] const char* audio_dither_key(AudioDither dither) noexcept;

/// Reads a name of audio_dither_key(). It fails with invalid_argument for another name.
[[nodiscard]] Result<AudioDither> parse_audio_dither(std::string_view key);

/// The settings of an audio conversion.
struct AudioConvertSettings {
    std::vector<std::filesystem::path> inputs;  ///< The input files, in order.
    std::filesystem::path output_dir;           ///< The output folder. Empty: the folder of each input file.
    AudioOutput format{AudioOutput::flac};      ///< The output format.
    u32 sample_rate{0};  ///< The PCM output rate in Hz. 0 keeps the rate (88.2 kHz for a DSD input).
    int bits{0};         ///< 16, 24 or 32 (32-bit float, WAV only). 0 keeps 16-bit inputs at 16, else 24.
    AudioDither dither{AudioDither::tpdf};  ///< The dither when the samples lose bits.
    int bit_rate_kbps{0};                   ///< The bit rate of a lossy codec. 0 gives the default of the codec.
    u32 dsd_rate{2'822'400};                ///< The rate of a DSF or DSDIFF output: DSD64, DSD128 or DSD256.
    bool keep_tags{true};                   ///< Copy the tags and the pictures to each output file.
    bool overwrite{false};                  ///< Replace output files that exist.
};

/// The result of one file.
struct AudioFileResult {
    std::filesystem::path input;   ///< The input file.
    std::filesystem::path output;  ///< The output file.
    bool ok{false};                ///< The output file is complete.
    std::string error;             ///< Why the file failed, when ok is false.
    u32 sample_rate{0};            ///< The rate of the output: PCM in Hz, or the DSD rate.
    int bits{0};                   ///< The bits of a lossless PCM output, or 0.
    bool tags_copied{false};       ///< The tags of the input are in the output.
};

/// The result of a conversion.
struct AudioConvertReport {
    std::vector<AudioFileResult> files;  ///< One result for each input, in order.

    /// Gives the number of files that failed.
    [[nodiscard]] usize failed() const noexcept;
};

/// The progress of a conversion: the index of the file that converts now and a fraction from 0 to 1 of all files.
using AudioConvertProgress = std::function<void(usize file, f64 fraction)>;

/// Gives the output file of an input: the output folder (or the folder of the input) and the name of the input with
/// the extension of the format. When that is the input file itself, the name gets " (converted)".
[[nodiscard]] std::filesystem::path audio_output_path(const std::filesystem::path& input,
                                                      const AudioConvertSettings& settings);

/// Converts one file. It fails with conflict when the output exists and overwrite is off, or when cancel becomes true,
/// with unsupported for a format that the build cannot write or a rate that the format does not take, and with the
/// errors of the decoder and the writer. A failed file leaves no output file.
[[nodiscard]] Result<AudioFileResult> convert_audio_file(const std::filesystem::path& input,
                                                         const std::filesystem::path& output,
                                                         const AudioConvertSettings& settings,
                                                         const std::function<void(f64)>& progress = {},
                                                         const std::atomic<bool>* cancel = nullptr);

/// Converts the input files one after the other. A file that fails gets its error in the report, and the next file
/// converts. It fails with invalid_argument for bad settings, with unsupported for a format that the build cannot
/// write, and with conflict when cancel becomes true.
[[nodiscard]] Result<AudioConvertReport> convert_audio(const AudioConvertSettings& settings,
                                                       const AudioConvertProgress& progress = {},
                                                       const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
