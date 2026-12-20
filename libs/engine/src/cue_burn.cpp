// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/cue_burn.hpp"

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/media/decoder.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// The CD sample rate.
constexpr u32 kCdRate = 44100;

/// The bytes of one sample frame of CD audio.
constexpr s64 kFrameBytes = 4;

/// The bytes of one sector of a CDG file: the audio, then the R-W sub-channel.
constexpr s64 kCdgSectorBytes = 2448;

/// The bytes of the audio of one sector.
constexpr s64 kAudioSectorBytes = 2352;

/// The bytes of the R-W sub-channel of one sector.
constexpr usize kSubcodeBytes = 96;

/// The sample frames of one decode step, so that a cancel stops quickly.
constexpr usize kStepFrames = 16384;

/// The extensions that Dub tries when the file of a FILE line is not there.
constexpr std::array<const char*, 8> kAudioExtensions = {".flac", ".wav", ".wv",  ".ape",
                                                         ".aiff", ".aif", ".m4a", ".tak"};

/// Gives the kind of a FILE type. BINARY and MOTOROLA are raw samples; other types are decoded.
BurnFileKind file_kind(const std::string& type) {
    std::string upper = text::ascii_upper(type);
    if (upper == "BINARY") {
        return BurnFileKind::raw_little_endian;
    }
    if (upper == "MOTOROLA") {
        return BurnFileKind::raw_big_endian;
    }
    return BurnFileKind::decoded;
}

/// Finds the file of a FILE line: the name relative to the folder, or the same name with another
/// audio extension. A FILE name with Windows separators also works. It fails with not_found.
Result<std::filesystem::path> find_file(const std::string& name, const std::filesystem::path& folder,
                                        std::vector<std::string>& notes) {
    std::string portable = name;
    std::replace(portable.begin(), portable.end(), '\\', '/');
    std::filesystem::path path(portable);
    if (path.is_relative()) {
        path = folder / path;
    }
    std::error_code ec;
    if (std::filesystem::is_regular_file(path, ec)) {
        return path;
    }
    for (const auto* extension : kAudioExtensions) {
        auto other = path;
        other.replace_extension(extension);
        if (std::filesystem::is_regular_file(other, ec)) {
            notes.push_back("The sheet names " + name + "; Dub uses " + other.filename().string() + ".");
            return other;
        }
    }
    return fail(ErrorCode::not_found, "The file " + name + " of the CUE sheet is not there");
}

/// Opens a decoder that gives 44.1 kHz stereo.
Result<std::unique_ptr<media::Decoder>> open_decoder(const std::filesystem::path& file) {
    media::DecoderOptions options;
    options.sample_rate = kCdRate;
    options.channels = 2;
    return media::Decoder::open(file, options);
}

/// Gives the length of a file in sample frames. A decoded file is decoded once; a raw file has
/// 4 bytes for each frame, and a CDG file 2448 bytes for each 588 frames.
Result<s64> measure(const std::filesystem::path& file, BurnFileKind kind, std::vector<std::string>& notes,
                    const std::atomic<bool>* cancel) {
    if (kind == BurnFileKind::raw_cdg) {
        std::error_code ec;
        const auto bytes = std::filesystem::file_size(file, ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot read " + file.string());
        }
        const auto sector = static_cast<std::uintmax_t>(kCdgSectorBytes);
        if (bytes % sector != 0) {
            notes.push_back(file.filename().string() +
                            " does not end on a whole 2448-byte sector; Dub leaves out the last " +
                            std::to_string(bytes % sector) + " bytes.");
        }
        return static_cast<s64>(bytes / sector) * kFramesPerSector;
    }
    if (kind != BurnFileKind::decoded) {
        std::error_code ec;
        const auto bytes = std::filesystem::file_size(file, ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot read " + file.string());
        }
        if (bytes % static_cast<std::uintmax_t>(kFrameBytes) != 0) {
            notes.push_back(file.filename().string() + " does not end on a whole sample; Dub leaves out the last " +
                            std::to_string(bytes % static_cast<std::uintmax_t>(kFrameBytes)) + " bytes.");
        }
        return static_cast<s64>(bytes / static_cast<std::uintmax_t>(kFrameBytes));
    }
    auto decoder = open_decoder(file);
    if (!decoder.ok()) {
        return decoder.error();
    }
    const auto& info = decoder.value()->info();
    if (info.sample_rate != kCdRate || info.channels != 2) {
        notes.push_back(file.filename().string() + " is " + std::to_string(info.sample_rate) + " Hz with " +
                        std::to_string(info.channels) + " channels; Dub converts it to 44100 Hz stereo.");
    }
    std::vector<f32> buffer(kStepFrames * 2);
    s64 frames = 0;
    for (;;) {
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The burn was cancelled");
        }
        auto read = decoder.value()->read(buffer);
        if (!read.ok()) {
            return read.error();
        }
        if (read.value() == 0) {
            break;
        }
        frames += static_cast<s64>(read.value());
    }
    return frames;
}

/// Tells if an ISRC has 12 characters A-Z and 0-9.
bool valid_isrc(const std::string& isrc) {
    return isrc.size() == 12 && std::all_of(isrc.begin(), isrc.end(), [](unsigned char c) {
               return std::isdigit(c) != 0 || (c >= 'A' && c <= 'Z');
           });
}

/// Tells if a catalogue number has 13 digits.
bool valid_mcn(const std::string& mcn) {
    return mcn.size() == 13 &&
           std::all_of(mcn.begin(), mcn.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

/// Tells if a track has a flag.
bool has_flag(const formats::CueTrack& track, const char* flag) {
    return std::any_of(track.flags.begin(), track.flags.end(),
                       [flag](const std::string& f) { return text::same_name_ascii(f, flag); });
}

/// One audio file of the sheet.
struct PlanFile {
    std::filesystem::path path;  ///< The file that Dub reads.
    BurnFileKind kind{BurnFileKind::decoded};
    s64 frames{0};              ///< The sample frames of the file.
    s64 sectors{0};             ///< The sectors of the file, with the last part sector.
    s64 start{0};               ///< The first sector of the file in the joined files.
    std::filesystem::path cdg;  ///< The .cdg file next to the audio file, or empty.
};

/// One track of the sheet, with its positions in sectors of the joined files.
struct PlanTrack {
    const formats::CueTrack* cue{nullptr};  ///< The track in the sheet.
    s64 index0{-1};                         ///< INDEX 00, or -1.
    s64 index1{0};                          ///< INDEX 01.
    std::vector<s64> later;                 ///< INDEX 02 and up.
};

/// Adds the audio of joined-file sectors [from, to) to the segments: the parts of the files, and
/// silence for the part sector at the end of a file.
void add_audio(std::vector<BurnSegment>& segments, const std::vector<PlanFile>& files, s64 from, s64 to) {
    for (const auto& file : files) {
        const s64 begin = std::max(from, file.start);
        const s64 end = std::min(to, file.start + file.sectors);
        if (begin >= end) {
            continue;
        }
        const s64 first = (begin - file.start) * kFramesPerSector;
        const s64 last = std::min((end - file.start) * kFramesPerSector, file.frames);
        if (last > first) {
            if (!segments.empty() && segments.back().file == file.path &&
                segments.back().first + segments.back().frames == first) {
                segments.back().frames += last - first;
            } else {
                segments.push_back(BurnSegment{file.path, file.kind, first, last - first, file.cdg});
            }
        }
        const s64 silence = (end - begin) * kFramesPerSector - std::max<s64>(last - first, 0);
        if (silence > 0) {
            segments.push_back(BurnSegment{{}, BurnFileKind::decoded, 0, silence, {}});
        }
    }
}

/// Adds silence of a number of sectors to the segments.
void add_silence(std::vector<BurnSegment>& segments, s64 sectors) {
    if (sectors <= 0) {
        return;
    }
    if (!segments.empty() && segments.back().file.empty()) {
        segments.back().frames += sectors * kFramesPerSector;
    } else {
        segments.push_back(BurnSegment{{}, BurnFileKind::decoded, 0, sectors * kFramesPerSector, {}});
    }
}

/// Gives the text of a track number for messages.
std::string track_name(const formats::CueTrack& track) {
    return "Track " + std::to_string(track.number);
}

/// The state of an audio stream: the segment, the position in it, and the open file.
class StreamState {
public:
    /// Makes the state of a plan.
    StreamState(std::vector<BurnSegment> segments, const std::atomic<bool>* cancel)
        : segments_(std::move(segments)), cancel_(cancel) {}

    /// Fills the bytes with the next audio of the stream. After the last segment it gives silence.
    Result<void> fill(std::span<u8> out) {
        if (out.size() % static_cast<usize>(kFrameBytes) != 0) {
            return fail(ErrorCode::invalid_argument, "The writer asked for part of a sample");
        }
        if (is_cancelled(cancel_)) {
            return fail(ErrorCode::conflict, "The burn was cancelled");
        }
        while (!out.empty()) {
            if (segment_ >= segments_.size()) {
                std::fill(out.begin(), out.end(), u8{0});
                return {};
            }
            const auto& segment = segments_[segment_];
            const s64 left = segment.frames - position_;
            const auto take =
                static_cast<usize>(std::min<s64>(left, static_cast<s64>(out.size() / static_cast<usize>(kFrameBytes))));
            auto part = out.first(take * static_cast<usize>(kFrameBytes));
            Result<void> done = segment.file.empty() ? silence(part) : read(segment, part);
            if (!done.ok()) {
                return done;
            }
            position_ += static_cast<s64>(take);
            out = out.subspan(part.size());
            if (position_ == segment.frames) {
                ++segment_;
                position_ = 0;
            }
        }
        return {};
    }

private:
    /// Writes silence.
    static Result<void> silence(std::span<u8> out) {
        std::fill(out.begin(), out.end(), u8{0});
        return {};
    }

    /// Reads the next frames of a file segment.
    Result<void> read(const BurnSegment& segment, std::span<u8> out) {
        const s64 at = segment.first + position_;
        if (segment.kind != BurnFileKind::decoded) {
            return read_raw(segment, at, out);
        }
        if (decoder_ == nullptr || open_file_ != segment.file || decoder_->position() != at) {
            if (decoder_ == nullptr || open_file_ != segment.file) {
                auto opened = open_decoder(segment.file);
                if (!opened.ok()) {
                    return opened.error();
                }
                decoder_ = std::move(opened.value());
                open_file_ = segment.file;
            }
            if (decoder_->position() != at) {
                if (auto moved = decoder_->seek(at); !moved.ok()) {
                    return moved;
                }
            }
        }
        const usize frames = out.size() / static_cast<usize>(kFrameBytes);
        buffer_.resize(frames * 2);
        usize got = 0;
        while (got < frames) {
            auto read = decoder_->read(std::span<f32>(buffer_).subspan(got * 2));
            if (!read.ok()) {
                return read.error();
            }
            if (read.value() == 0) {
                return fail(ErrorCode::io, segment.file.filename().string() + " is shorter than when Dub checked it");
            }
            got += read.value();
        }
        for (usize i = 0; i < frames * 2; ++i) {
            const f32 scaled = std::nearbyint(buffer_[i] * 32768.0F);
            const auto sample = static_cast<s16>(std::clamp(scaled, -32768.0F, 32767.0F));
            const auto bits = static_cast<u16>(sample);
            out[2 * i] = static_cast<u8>(bits & 0xFFU);
            out[2 * i + 1] = static_cast<u8>(bits >> 8U);
        }
        return {};
    }

    /// Reads raw samples at a frame of a BIN file, and swaps the bytes of a big-endian file.
    Result<void> read_raw(const BurnSegment& segment, s64 at, std::span<u8> out) {
        if (!raw_.is_open() || open_file_ != segment.file) {
            decoder_.reset();
            raw_.close();
            raw_.clear();
            raw_.open(segment.file, std::ios::binary);
            if (!raw_) {
                return fail(ErrorCode::io, "Cannot open " + segment.file.string());
            }
            open_file_ = segment.file;
        }
        if (segment.kind == BurnFileKind::raw_cdg) {
            return read_cdg_audio(segment, at, out);
        }
        raw_.seekg(static_cast<std::streamoff>(at * kFrameBytes));
        raw_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (raw_.gcount() != static_cast<std::streamsize>(out.size())) {
            return fail(ErrorCode::io, segment.file.filename().string() + " is shorter than when Dub checked it");
        }
        if (segment.kind == BurnFileKind::raw_big_endian) {
            for (usize i = 0; i + 1 < out.size(); i += 2) {
                std::swap(out[i], out[i + 1]);
            }
        }
        return {};
    }

    /// Reads the audio of a CDG file from frame at: the audio part of each 2448-byte sector.
    Result<void> read_cdg_audio(const BurnSegment& segment, s64 at, std::span<u8> out) {
        while (!out.empty()) {
            const s64 sector = at / kFramesPerSector;
            const s64 within = at % kFramesPerSector;
            const auto take = static_cast<usize>(
                std::min<s64>((kFramesPerSector - within) * kFrameBytes, static_cast<s64>(out.size())));
            raw_.seekg(static_cast<std::streamoff>(sector * kCdgSectorBytes + within * kFrameBytes));
            raw_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(take));
            if (raw_.gcount() != static_cast<std::streamsize>(take)) {
                return fail(ErrorCode::io, segment.file.filename().string() + " is shorter than when Dub checked it");
            }
            out = out.subspan(take);
            at += static_cast<s64>(take) / kFrameBytes;
        }
        return {};
    }

    std::vector<BurnSegment> segments_;
    const std::atomic<bool>* cancel_;
    usize segment_{0};
    s64 position_{0};
    std::filesystem::path open_file_;
    std::unique_ptr<media::Decoder> decoder_;
    std::ifstream raw_;
    std::vector<f32> buffer_;
};

/// The state of the R-W sub-channel stream of a plan: the segment and the frame in it.
class SubcodeState {
public:
    /// Makes the state of a plan.
    SubcodeState(std::vector<BurnSegment> segments, const std::atomic<bool>* cancel)
        : segments_(std::move(segments)), cancel_(cancel) {}

    /// Fills the bytes with the R-W data of the next sectors: 96 bytes for each sector.
    Result<void> fill(std::span<u8> out) {
        if (out.size() % kSubcodeBytes != 0) {
            return fail(ErrorCode::invalid_argument, "The writer asked for part of the sub-channel of a sector");
        }
        if (is_cancelled(cancel_)) {
            return fail(ErrorCode::conflict, "The burn was cancelled");
        }
        for (usize at = 0; at < out.size(); at += kSubcodeBytes) {
            auto part = out.subspan(at, kSubcodeBytes);
            std::fill(part.begin(), part.end(), u8{0});
            while (segment_ < segments_.size() && position_ >= segments_[segment_].frames) {
                position_ -= segments_[segment_].frames;
                ++segment_;
            }
            if (segment_ < segments_.size() && segments_[segment_].kind == BurnFileKind::raw_cdg) {
                if (auto read = read_sector(segments_[segment_], part); !read.ok()) {
                    return read;
                }
            } else if (segment_ < segments_.size() && !segments_[segment_].cdg.empty()) {
                read_cdg_file(segments_[segment_], part);
            }
            position_ += kFramesPerSector;
        }
        return {};
    }

private:
    /// Reads the R-W data of the sector at the position in a CDG file segment.
    Result<void> read_sector(const BurnSegment& segment, std::span<u8> out) {
        if (!file_.is_open() || open_file_ != segment.file) {
            file_.close();
            file_.clear();
            file_.open(segment.file, std::ios::binary);
            if (!file_) {
                return fail(ErrorCode::io, "Cannot open " + segment.file.string());
            }
            open_file_ = segment.file;
        }
        const s64 sector = (segment.first + position_) / kFramesPerSector;
        file_.seekg(static_cast<std::streamoff>(sector * kCdgSectorBytes + kAudioSectorBytes));
        file_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (file_.gcount() != static_cast<std::streamsize>(out.size())) {
            return fail(ErrorCode::io, segment.file.filename().string() + " is shorter than when Dub checked it");
        }
        return {};
    }

    /// Reads the R-W data of the sector at the position from the .cdg file of an audio file. A
    /// sector after the end of the .cdg file keeps zero R-W data.
    void read_cdg_file(const BurnSegment& segment, std::span<u8> out) {
        if (!file_.is_open() || open_file_ != segment.cdg) {
            file_.close();
            file_.clear();
            file_.open(segment.cdg, std::ios::binary);
            open_file_ = segment.cdg;
        }
        if (!file_) {
            file_.clear();
            if (!file_.is_open()) {
                return;
            }
        }
        const s64 sector = (segment.first + position_) / kFramesPerSector;
        file_.seekg(static_cast<std::streamoff>(sector * static_cast<s64>(kSubcodeBytes)));
        file_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (file_.gcount() != static_cast<std::streamsize>(out.size())) {
            std::fill(out.begin(), out.end(), u8{0});
            file_.clear();
        }
    }

    std::vector<BurnSegment> segments_;
    const std::atomic<bool>* cancel_;
    usize segment_{0};
    s64 position_{0};  ///< The frame in the segment.
    std::filesystem::path open_file_;
    std::ifstream file_;
};

/// Gives the upper-case text of a TRACK type.
std::string upper_type(const std::string& type) {
    std::string upper = text::ascii_upper(type);
    return upper;
}

/// Makes the CD-TEXT of a sheet, or nothing when the sheet has no text.
std::optional<cd::CdText> make_cd_text(const formats::CueSheet& sheet, const std::vector<PlanTrack>& tracks) {
    cd::CdTextBlock block;
    block.block = 0;
    block.language = 0x09;  // English.
    block.charset = 0x00;   // ISO 8859-1.
    block.album.title = sheet.title;
    block.album.performer = sheet.performer;
    block.album.songwriter = sheet.songwriter;
    bool any = !sheet.title.empty() || !sheet.performer.empty() || !sheet.songwriter.empty();
    for (const auto& track : tracks) {
        cd::CdTextEntry entry;
        entry.title = track.cue->title;
        entry.performer = track.cue->performer;
        entry.songwriter = track.cue->songwriter;
        any = any || !entry.title.empty() || !entry.performer.empty() || !entry.songwriter.empty();
        block.tracks.push_back(std::move(entry));
    }
    if (!any) {
        return std::nullopt;
    }
    cd::CdText text;
    text.blocks.push_back(std::move(block));
    return text;
}

/// Reads the CD-TEXT of a CDTEXTFILE: CD-TEXT packs of 18 bytes, after a header of 4 bytes or before one more byte
/// when the file has them. It fails when the file cannot be read or has no good packs.
Result<cd::CdText> read_cd_text_file(const std::filesystem::path& path) {
    const auto read = read_whole_file(path);
    if (!read) {
        return fail(ErrorCode::not_found, "Cannot open the file " + path.string());
    }
    const std::vector<u8>& bytes = read.value();
    constexpr usize kPack = cd::cd_text_pack_size;
    usize first = 0;
    if (bytes.size() % kPack == 4) {
        first = 4;
    }
    const usize count = (bytes.size() - first) / kPack;
    if (count == 0 || count > 256 * 8) {
        return fail(ErrorCode::parse, "The file " + path.string() + " has no CD-TEXT packs");
    }
    std::vector<u8> response(4 + count * kPack, 0);
    const usize length = response.size() - 2;
    response[0] = static_cast<u8>(length >> 8U);
    response[1] = static_cast<u8>(length & 0xFFU);
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(first), count * kPack, response.begin() + 4);
    auto text = cd::parse_cd_text(response);
    if (!text.ok()) {
        return text.error();
    }
    if (text.value().blocks.empty()) {
        return fail(ErrorCode::parse, "The file " + path.string() + " has no good CD-TEXT");
    }
    return text;
}

}  // namespace

/// Makes the plan of a parsed CUE sheet.
Result<CueBurnPlan> plan_cue_burn(const formats::CueSheet& sheet, const std::filesystem::path& folder,
                                  const CueBurnPlanOptions& options, const std::function<void(f64)>& progress,
                                  const std::atomic<bool>* cancel) {
    CueBurnPlan plan;
    auto& notes = plan.notes;

    // The files, joined in order, each to a whole sector.
    std::vector<PlanFile> files;
    s64 joined = 0;
    for (usize f = 0; f < sheet.files.size(); ++f) {
        const auto& cue_file = sheet.files[f];
        PlanFile file;
        file.kind = file_kind(cue_file.type);
        const auto cdg_tracks = std::count_if(cue_file.tracks.begin(), cue_file.tracks.end(),
                                              [](const formats::CueTrack& t) { return upper_type(t.type) == "CDG"; });
        if (cdg_tracks > 0) {
            if (file.kind != BurnFileKind::raw_little_endian) {
                return fail(ErrorCode::unsupported, "A CDG track must be in a BINARY file with 2448-byte sectors (" +
                                                        cue_file.path + " is " + cue_file.type + ")");
            }
            if (static_cast<usize>(cdg_tracks) != cue_file.tracks.size()) {
                return fail(ErrorCode::invalid_argument,
                            cue_file.path + " has CDG tracks and AUDIO tracks; all its tracks must be CDG tracks");
            }
            file.kind = BurnFileKind::raw_cdg;
            plan.layout.rw_subcode = true;
        }
        auto found = find_file(cue_file.path, folder, notes);
        if (!found.ok()) {
            return found.error();
        }
        file.path = std::move(found.value());
        auto frames = measure(file.path, file.kind, notes, cancel);
        if (!frames.ok()) {
            return frames.error();
        }
        file.frames = frames.value();
        file.sectors = (file.frames + kFramesPerSector - 1) / kFramesPerSector;
        if (file.frames % kFramesPerSector != 0) {
            notes.push_back(file.path.filename().string() + " does not end on a whole sector; Dub adds " +
                            std::to_string(file.sectors * kFramesPerSector - file.frames) + " samples of silence.");
        }
        if (options.cdg_files && file.kind != BurnFileKind::raw_cdg) {
            auto cdg = file.path;
            cdg.replace_extension(".cdg");
            std::error_code ec;
            if (std::filesystem::is_regular_file(cdg, ec)) {
                const auto bytes = std::filesystem::file_size(cdg, ec);
                const auto need = static_cast<std::uintmax_t>(file.sectors) * kSubcodeBytes;
                if (!ec && bytes > 0) {
                    file.cdg = cdg;
                    plan.layout.rw_subcode = true;
                    notes.push_back("Dub writes the CD+G graphics of " + cdg.filename().string() + ".");
                    if (bytes < need) {
                        notes.push_back(cdg.filename().string() + " is shorter than " + file.path.filename().string() +
                                        "; the sectors after its end get no graphics.");
                    }
                }
            }
        }
        file.start = joined;
        joined += file.sectors;
        files.push_back(std::move(file));
        if (progress) {
            progress(static_cast<f64>(f + 1) / static_cast<f64>(sheet.files.size()));
        }
    }

    // The tracks with their indexes in sectors of the joined files.
    std::vector<PlanTrack> tracks;
    for (usize f = 0; f < sheet.files.size(); ++f) {
        for (const auto& cue_track : sheet.files[f].tracks) {
            const std::string type = upper_type(cue_track.type);
            if (type != "AUDIO" && type != "CDG") {
                return fail(ErrorCode::unsupported, track_name(cue_track) + " is a data track (" + cue_track.type +
                                                        "); Dub writes only audio tracks from a CUE sheet");
            }
            PlanTrack track;
            track.cue = &cue_track;
            bool has_index1 = false;
            for (const auto& index : cue_track.indexes) {
                const usize in = index.file.value_or(f);
                if (in >= files.size()) {
                    return fail(ErrorCode::invalid_argument, track_name(cue_track) + " has an index in no file");
                }
                if (static_cast<s64>(index.frames) > files[in].sectors) {
                    return fail(ErrorCode::invalid_argument, track_name(cue_track) + " has INDEX " +
                                                                 std::to_string(index.number) + " after the end of " +
                                                                 files[in].path.filename().string());
                }
                const s64 at = files[in].start + static_cast<s64>(index.frames);
                if (index.number == 0) {
                    track.index0 = at;
                } else if (index.number == 1) {
                    track.index1 = at;
                    has_index1 = true;
                } else {
                    track.later.push_back(at);
                }
            }
            if (!has_index1) {
                return fail(ErrorCode::invalid_argument, track_name(cue_track) + " has no INDEX 01");
            }
            tracks.push_back(std::move(track));
        }
    }
    if (tracks.empty()) {
        return fail(ErrorCode::invalid_argument, "The CUE sheet has no track");
    }
    if (tracks.size() > 99) {
        return fail(ErrorCode::invalid_argument, "The CUE sheet has more than 99 tracks");
    }
    const auto& first = tracks.front();
    if (first.index1 != 0 || (first.index0 >= 0 && first.index0 < first.index1)) {
        return fail(ErrorCode::unsupported,
                    "The CUE sheet has audio before INDEX 01 of track 1 (a hidden track), which Dub cannot write yet");
    }
    if (first.cue->pregap && *first.cue->pregap > 150) {
        return fail(ErrorCode::unsupported, "Track 1 has a PREGAP longer than 2 seconds, which Dub cannot write yet");
    }

    for (usize t = 0; t < tracks.size(); ++t) {
        auto& track = tracks[t];
        const auto& cue = *track.cue;
        if (cue.number != static_cast<int>(t + 1)) {
            notes.push_back(track_name(cue) + " is track " + std::to_string(t + 1) + " on the disc.");
        }
        const s64 start = track.index0 >= 0 ? track.index0 : track.index1;
        const s64 end =
            t + 1 < tracks.size() ? (tracks[t + 1].index0 >= 0 ? tracks[t + 1].index0 : tracks[t + 1].index1) : joined;
        if (track.index0 > track.index1 || end <= track.index1 || (t > 0 && start < tracks[t - 1].index1)) {
            return fail(ErrorCode::invalid_argument, track_name(cue) + " has indexes that are not in order");
        }
        std::sort(track.later.begin(), track.later.end());

        cd::BurnTrack burn;
        const s64 pregap_silence = t > 0 ? static_cast<s64>(cue.pregap.value_or(0)) : 0;
        const s64 postgap = static_cast<s64>(cue.postgap.value_or(0));
        burn.pregap = static_cast<s32>(track.index1 - start + pregap_silence);
        burn.sectors = static_cast<s32>(end - track.index1 + postgap);
        for (const s64 index : track.later) {
            if (index <= track.index1 || index >= end) {
                return fail(ErrorCode::invalid_argument, track_name(cue) + " has an index outside the track");
            }
            burn.indexes.push_back(static_cast<s32>(index - track.index1));
        }
        if (!cue.isrc.empty()) {
            if (valid_isrc(cue.isrc)) {
                burn.isrc = cue.isrc;
            } else {
                notes.push_back(track_name(cue) + " has a bad ISRC (" + cue.isrc + "); Dub does not write it.");
            }
        }
        burn.pre_emphasis = has_flag(cue, "PRE");
        burn.copy_permitted = has_flag(cue, "DCP");
        if (has_flag(cue, "4CH")) {
            notes.push_back(track_name(cue) + " has the 4CH flag; Dub writes it as a stereo track.");
        }
        plan.layout.tracks.push_back(std::move(burn));

        add_silence(plan.segments, pregap_silence);
        add_audio(plan.segments, files, start, end);
        add_silence(plan.segments, postgap);
    }

    if (!sheet.catalog.empty()) {
        if (valid_mcn(sheet.catalog)) {
            plan.layout.mcn = sheet.catalog;
        } else {
            notes.push_back("The CATALOG number " + sheet.catalog + " does not have 13 digits; Dub does not write it.");
        }
    }
    if (options.cd_text) {
        // The packs of a CDTEXTFILE as they are, else the text of the sheet.
        if (!sheet.cdtextfile.empty()) {
            std::string name = sheet.cdtextfile;
            std::replace(name.begin(), name.end(), '\\', '/');
            std::filesystem::path path(name);
            auto text = read_cd_text_file(path.is_relative() ? folder / path : path);
            if (text.ok()) {
                plan.layout.cd_text = std::move(text.value());
            } else {
                notes.push_back("Dub cannot use the CDTEXTFILE (" + text.error().message +
                                "); the CD-TEXT comes from the sheet.");
            }
        }
        if (!plan.layout.cd_text) {
            plan.layout.cd_text = make_cd_text(sheet, tracks);
        }
    }
    if (auto valid = cd::validate_layout(plan.layout); !valid.ok()) {
        return valid.error();
    }
    return plan;
}

/// Reads a CUE sheet file and makes its plan.
Result<CueBurnPlan> read_cue_burn(const std::filesystem::path& cue, const CueBurnPlanOptions& options,
                                  const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    auto sheet = formats::read_cue(cue);
    if (!sheet.ok()) {
        return sheet.error();
    }
    return plan_cue_burn(sheet.value(), cue.parent_path(), options, progress, cancel);
}

/// Gives the audio stream of a plan as a source for the writer.
cd::BurnSource burn_stream(const CueBurnPlan& plan, const std::atomic<bool>* cancel) {
    auto state = std::make_shared<StreamState>(plan.segments, cancel);
    return [state](std::span<u8> out) { return state->fill(out); };
}

/// Splits the progress from plan.start to 1 into one equal share for each copy, and the share of a
/// copy into the write and the verify.
Result<CopyRun> burn_copies(cd::Drive& drive, const CopyPlan& plan, const std::function<void(f64)>& progress,
                            const NextDisc& next_disc, const std::atomic<bool>* cancel, const WriteCopy& write,
                            const VerifyCopy& verify) {
    const auto cancelled = [&] { return fail(ErrorCode::conflict, std::string(plan.cancelled)); };
    const auto report = [&](f64 value) {
        if (progress) {
            progress(value);
        }
    };
    CopyRun run;
    const f64 share = (1.0 - plan.start) / static_cast<f64>(plan.copies);
    const f64 write_share = plan.verify ? 0.5 * share : share;
    for (int copy = 1; copy <= plan.copies; ++copy) {
        if (copy > 1 || plan.ask_first) {
            (void)drive.eject(true);
            if (!next_disc || !next_disc(copy)) {
                run.stopped = true;
                return run;
            }
        }
        if (is_cancelled(cancel)) {
            return cancelled();
        }
        const f64 base = plan.start + share * static_cast<f64>(copy - 1);
        auto written = write(copy, [&](f64 p) {
            report(base + write_share * p);
            return !is_cancelled(cancel);
        });
        if (!written.ok()) {
            return written.error().code == ErrorCode::conflict && is_cancelled(cancel) ? cancelled() : written.error();
        }
        ++run.copies;
        if (plan.verify) {
            if (auto checked = verify(copy, [&](f64 p) { report(base + write_share + write_share * p); });
                !checked.ok()) {
                return checked.error();
            }
        }
    }
    return run;
}

/// Gives the R-W sub-channel of a plan as a source for the writer.
cd::BurnSource burn_subcode(const CueBurnPlan& plan, const std::atomic<bool>* cancel) {
    auto state = std::make_shared<SubcodeState>(plan.segments, cancel);
    return [state](std::span<u8> out) { return state->fill(out); };
}

/// Makes the plan of a CUE sheet file and writes it one time for each copy.
Result<BurnReport> burn_cue(cd::Drive& drive, const std::filesystem::path& cue, const BurnSettings& settings,
                            const std::function<void(f64)>& progress, const NextDisc& next_disc,
                            const std::atomic<bool>* cancel) {
    if (settings.copies < 1 || settings.copies > 99) {
        return fail(ErrorCode::invalid_argument, "The number of copies must be from 1 to 99");
    }
    if (settings.write_offset < -cd::max_write_offset || settings.write_offset > cd::max_write_offset) {
        return fail(ErrorCode::invalid_argument, "The write offset must be from -5880 to 5880 samples");
    }
    constexpr f64 kPlanShare = 0.1;
    const auto report_progress = [&](f64 value) {
        if (progress) {
            progress(std::clamp(value, 0.0, 1.0));
        }
    };
    auto plan = read_cue_burn(cue, settings.plan, [&](f64 p) { report_progress(p * kPlanShare); }, cancel);
    if (!plan.ok()) {
        return plan.error();
    }
    BurnReport report;
    report.tracks = static_cast<int>(plan.value().layout.tracks.size());
    report.sectors = cd::layout_sectors(plan.value().layout);
    report.cd_text = plan.value().layout.cd_text.has_value();
    report.cdg = plan.value().layout.rw_subcode;
    report.notes = plan.value().notes;

    cd::BurnOptions options;
    options.write_kbps = settings.write_kbps;
    options.test_write = settings.test_write;
    options.write_offset = settings.write_offset;
    CopyPlan copies;
    copies.copies = settings.copies;
    copies.verify = settings.verify && !settings.test_write;
    copies.start = kPlanShare;
    const auto& layout = plan.value().layout;
    auto run = burn_copies(
        drive, copies, report_progress, next_disc, cancel,
        [&](int, const cd::BurnProgress& on_write) -> Result<void> {
            return layout.rw_subcode
                       ? cd::write_disc(drive, layout, burn_stream(plan.value(), cancel),
                                        burn_subcode(plan.value(), cancel), options, on_write)
                       : cd::write_disc(drive, layout, burn_stream(plan.value(), cancel), options, on_write);
        },
        [&](int, const std::function<void(f64)>& on_verify) -> Result<void> {
            cd::DriveSectorReader reader(drive, false);
            auto checked = verify_against(reader, layout, burn_stream(plan.value(), cancel), settings.verify_with,
                                          on_verify, cancel);
            if (!checked.ok()) {
                return checked.error();
            }
            report.verified.push_back(std::move(checked.value()));
            return {};
        });
    if (!run.ok()) {
        return run.error();
    }
    report.copies = run.value().copies;
    if (run.value().stopped) {
        report.stopped = true;
        return report;
    }
    if (settings.eject_when_done) {
        (void)drive.eject(true);
    }
    report_progress(1.0);
    return report;
}

/// Makes the plan of a CUE sheet file and verifies the disc in the drive against it.
Result<DiscVerify> verify_cue(cd::Drive& drive, const std::filesystem::path& cue, const VerifySettings& settings,
                              const CueBurnPlanOptions& options, const std::function<void(f64)>& progress,
                              const std::atomic<bool>* cancel) {
    constexpr f64 kPlanShare = 0.1;
    auto plan = read_cue_burn(
        cue, options,
        [&](f64 p) {
            if (progress) {
                progress(kPlanShare * p);
            }
        },
        cancel);
    if (!plan.ok()) {
        return plan.error();
    }
    if (auto ready = drive.ready(); !ready.ok()) {
        return ready.error();
    }
    cd::DriveSectorReader reader(drive, false);
    return verify_against(
        reader, plan.value().layout, burn_stream(plan.value(), cancel), settings,
        [&](f64 p) {
            if (progress) {
                progress(kPlanShare + (1.0 - kPlanShare) * p);
            }
        },
        cancel);
}

}  // namespace dc::dub
