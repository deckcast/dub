// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The preview of Explore (roadmap, milestone 4, step 8a): finds how to show a file of an image (play it, show it
/// as a picture, as text or as bytes) from its name and first bytes, reads the part of it that the preview needs,
/// and makes the text of the text view. The byte view uses hex_dump() of drive_tools.hpp. The window plays the audio
/// with dc_audio and shows the picture with dc_ui. The functions do no file I/O of their own: the reader of the file
/// comes from the caller, for example ImageBrowser::read() or ImageBrowser::read_recovered().

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// How the preview shows a file.
enum class PreviewKind {
    audio,    ///< Play it: WAV, AIFF, FLAC, MP3, Ogg, M4A and the other audio formats that FFmpeg reads.
    picture,  ///< Show it: JPEG or PNG.
    text,     ///< Show the text: UTF-8 (or ASCII) without control characters other than tab and line ends.
    presets,  ///< List the patches of a MIDI SysEx file (.syx, .EMU), see preview_presets().
    bank,     ///< List the presets and samples of an E-mu E4 bank (.E4B) or an Emulator X bank (.exb) or sample file
              ///< (.ebl), and play a sample, see preview_bank().
    bytes,    ///< Show the bytes in hexadecimal, with the ASCII characters.
};

/// Gives "Audio", "Picture", "Text", "Presets", "Bank" or "Bytes".
[[nodiscard]] const char* to_string(PreviewKind kind) noexcept;

/// Finds how to show a file from its first bytes (at least 16 are best) and, when the bytes do not tell, from the
/// extension of its name (for example an MP3 file without an ID3 tag).
[[nodiscard]] PreviewKind preview_kind(std::string_view name, std::span<const u8> head);

/// The most bytes that read_preview() reads for each kind.
struct PreviewLimits {
    u64 audio_bytes{u64{256} << 20U};   ///< An audio file: about 25 minutes of CD audio as WAV.
    u64 picture_bytes{u64{64} << 20U};  ///< A picture file.
    u64 text_bytes{u64{64} << 10U};     ///< The start of a text file.
    u64 presets_bytes{u64{4} << 20U};   ///< A SysEx file of presets (a Proteus bank of 64 presets has 16,960 bytes).
    /// An E4 bank. A larger bank shows the list of its items, and the facts of the samples in the bytes read.
    u64 bank_bytes{u64{256} << 20U};
    u64 dump_bytes{u64{4} << 10U};  ///< The start of another file, for the byte view.
};

/// Reads bytes of a file from a byte offset, and gives the number of bytes read (0 at the end).
using PreviewReader = std::function<Result<usize>(u64 offset, std::span<u8> out)>;

/// The bytes that the preview shows.
struct PreviewData {
    PreviewKind kind{PreviewKind::bytes};  ///< How to show them.
    std::vector<u8> bytes;                 ///< The start of the file, or all of it.
    u64 size{0};                           ///< The size of the file.
    /// The file is larger than the limit of its kind. A picture or audio file that is too large shows as bytes.
    bool truncated{false};
};

/// Reads the first 64 bytes of a file to find its kind, then reads the bytes that the kind needs. An audio or
/// picture file larger than its limit becomes PreviewKind::bytes. The reads stop at the end of the file.
[[nodiscard]] Result<PreviewData> read_preview(std::string_view name, u64 size, const PreviewReader& read,
                                               const PreviewLimits& limits = {});

/// The patches and messages of a SysEx file, for the preset view.
struct PresetList {
    std::string product;          ///< The maker and model of the first item ("E-mu Proteus", "Yamaha DX7"), or "SysEx".
    std::string unit{"presets"};  ///< What the items are: "presets", "voices", "samples" or "messages".
    usize count{0};               ///< The items.
    usize bad_checksums{0};       ///< The items whose checksum is bad.
    /// One line for each item: the number (3 digits) and the name, or the kind and the model of a message without a
    /// name. A Sample Dump Standard sample also gives its rate, bits and length.
    std::string text;
    /// The first sample of a Sample Dump Standard dump as a 16-bit WAV file, for the play button, or empty.
    std::vector<u8> first_sample_wav;
    std::string first_sample_name;  ///< The name of that sample, for example "Sample 5".
};

/// Lists the patches of a SysEx file: E-mu presets, Yamaha voices, Roland and Korg messages, Sample Dump Standard
/// samples and the messages of other makers (see formats::read_sysex_items()). It fails with parse for a damaged
/// file.
[[nodiscard]] Result<PresetList> preview_presets(std::span<const u8> bytes);

/// The items of an E4 bank or an Emulator X file, for the bank view.
struct BankList {
    usize presets{0};  ///< The presets.
    usize samples{0};  ///< The samples.
    /// One line for each preset and sample: the kind, the number (3 digits) and the name. A sample line also gives
    /// the sample rate, the channels, the length and the loop, when the sample is in the bytes.
    std::string text;
    /// The first sample of the bank as a 16-bit WAV file, for the play button. Empty when no sample is in the bytes.
    std::vector<u8> first_sample_wav;
    std::string first_sample_name;  ///< The name of that sample.
};

/// Lists the presets and samples of an E4 bank, or of an Emulator X bank or sample file (see formats::read_emu_bank()).
/// The samples of an Emulator X bank are in other files: their lines say "in SamplePool" and the bank plays no sample.
/// The bytes can be only the start of the file. It fails with parse for a damaged file.
[[nodiscard]] Result<BankList> preview_bank(std::span<const u8> bytes);

/// Gives the bytes as text for the text view: valid UTF-8 stays, CR LF and CR become LF, and each byte that is not
/// valid UTF-8 or is a control character (other than tab and LF) becomes U+FFFD. A UTF-8 byte order mark is removed.
[[nodiscard]] std::string preview_text(std::span<const u8> bytes);

}  // namespace dc::dub
