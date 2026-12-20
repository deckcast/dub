// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/disc_image.hpp"

#include <deckcast/base/types.hpp>
#include <deckcast/cd/cdg.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/dpm.hpp>
#include <deckcast/formats/cue.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <system_error>

namespace dc::dub {

namespace {

/// The sync pattern at the start of each data sector.
constexpr u8 kSync[12] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};

/// Gives text in double quotes, with double quotes in the text changed to single quotes.
std::string quoted(std::string text) {
    std::replace(text.begin(), text.end(), '"', '\'');
    return "\"" + text + "\"";
}

/// Adds one line with a CRLF line end.
void line(std::string& out, const std::string& text) {
    out += text;
    out += "\r\n";
}

/// Gives "mm:ss:ff" for sectors.
std::string msf(s32 sectors) {
    return formats::format_msf(static_cast<u32>(std::max(sectors, 0)));
}

/// The sectors of the lead-in of a later session.
constexpr s32 kLeadIn = 4500;

/// The pregap of the first track of a later session.
constexpr s32 kSessionPregap = 150;

/// One session of the image.
struct SessionRange {
    std::vector<usize> tracks;  ///< The indexes in Toc::tracks of its tracks.
    s32 first{0};               ///< The first sector on the disc: INDEX 01 of its first track.
    s32 end{0};                 ///< The sector after its last sector: the lead-out of the session.
    s32 file_first{0};          ///< The sector of the BIN file that holds its first sector.
};

/// Groups the tracks by session, in TOC order, and places each session in the BIN file after the one before it.
std::vector<SessionRange> sessions_of(const cd::Toc& toc) {
    std::vector<SessionRange> out;
    for (usize i = 0; i < toc.tracks.size(); ++i) {
        if (out.empty() || toc.tracks[i].session != toc.tracks[out.back().tracks.front()].session) {
            out.emplace_back();
            out.back().first = toc.tracks[i].lba;
        }
        out.back().tracks.push_back(i);
    }
    s32 file = 0;
    for (auto& session : out) {
        session.end = toc.track_end(session.tracks.back());
        session.file_first = file;
        file += std::max(session.end - session.first, 0);
    }
    return out;
}

/// Moves the audio of a run of the file by shift bytes: byte p of the run gets byte p + shift, and zero where p +
/// shift is outside the run. A positive shift goes from the start, a negative shift from the end, so that a read
/// never sees a byte that this run wrote.
Result<void> shift_run(std::fstream& file, u64 begin, u64 end, s64 shift) {
    constexpr u64 kChunk = u64{1} << 20;
    std::vector<char> buffer(static_cast<usize>(kChunk));
    const auto move = [&](u64 at, u64 n) -> bool {
        std::fill(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(n), char{0});
        const s64 src = static_cast<s64>(at) + shift;
        const s64 from = std::max<s64>(src, static_cast<s64>(begin));
        const s64 to = std::min<s64>(src + static_cast<s64>(n), static_cast<s64>(end));
        if (from < to) {
            file.seekg(from);
            file.read(buffer.data() + (from - src), to - from);
        }
        file.seekp(static_cast<std::streamoff>(at));
        file.write(buffer.data(), static_cast<std::streamsize>(n));
        return static_cast<bool>(file);
    };
    if (shift > 0) {
        for (u64 at = begin; at < end; at += kChunk) {
            if (!move(at, std::min(kChunk, end - at))) {
                return fail(ErrorCode::io, "Cannot correct the read offset of the image");
            }
        }
    } else if (shift < 0) {
        for (u64 stop = end; stop > begin;) {
            const u64 at = stop - std::min(kChunk, stop - begin);
            if (!move(at, stop - at)) {
                return fail(ErrorCode::io, "Cannot correct the read offset of the image");
            }
            stop = at;
        }
    }
    return {};
}

}  // namespace

namespace {

/// The reads of one sector: each different content and how many reads gave it.
struct SectorVotes {
    std::vector<std::vector<u8>> contents;  ///< Each different raw sector (with the sub-channel).
    std::vector<int> counts;                ///< The reads of each content.
    int reads{0};                           ///< All reads that gave data.
    bool resolved{false};                   ///< True when a content has enough equal reads.

    /// Adds one read. Only the 2352 bytes of the sector are compared: the sub-channel can differ
    /// between reads of the same sector on some drives.
    void add(std::span<const u8> raw, int min_reads) {
        ++reads;
        for (usize i = 0; i < contents.size(); ++i) {
            if (std::memcmp(contents[i].data(), raw.data(), cd::sector_bytes) == 0) {
                if (++counts[i] >= min_reads) {
                    resolved = true;
                }
                return;
            }
        }
        contents.emplace_back(raw.begin(), raw.end());
        counts.push_back(1);
        resolved = resolved || min_reads <= 1;
    }

    /// Gives the content with the most reads, or nullptr when no read gave data.
    [[nodiscard]] const std::vector<u8>* best() const {
        if (contents.empty()) {
            return nullptr;
        }
        const auto at = std::max_element(counts.begin(), counts.end()) - counts.begin();
        return &contents[static_cast<usize>(at)];
    }
};

/// Removes the part files of a failed rip.
void remove_parts(const std::vector<std::filesystem::path>& parts) {
    std::error_code ec;
    for (const auto& p : parts) {
        std::filesystem::remove(p, ec);
    }
}

}  // namespace

/// Names the CUE track types of raw sectors.
const char* cue_track_type(ImageTrackMode mode) noexcept {
    switch (mode) {
        case ImageTrackMode::audio: return "AUDIO";
        case ImageTrackMode::mode1: return "MODE1/2352";
        case ImageTrackMode::mode2: return "MODE2/2352";
    }
    return "AUDIO";
}

/// Reads the mode byte (byte 15) after a good sync pattern.
ImageTrackMode data_sector_mode(std::span<const u8> sector) noexcept {
    if (sector.size() < 16 || std::memcmp(sector.data(), kSync, sizeof kSync) != 0) {
        return ImageTrackMode::mode1;
    }
    return sector[15] == 2 ? ImageTrackMode::mode2 : ImageTrackMode::mode1;
}

/// Writes the disc lines, then one FILE with a TRACK for each track of each session, with the gaps between the
/// sessions as REM lines.
std::string make_image_cue_sheet(const DiscInfo& disc, const AlbumMetadata& album,
                                 const std::vector<ImageTrackMode>& modes, const std::string& bin_name,
                                 const std::string& cdt_name) {
    std::string out;
    if (disc.toc.disc_type == cd::DiscType::cd_i || disc.toc.disc_type == cd::DiscType::cd_rom_xa) {
        line(out, std::string("REM DISCTYPE ") + quoted(cd::to_string(disc.toc.disc_type)));
    }
    if (!album.disc_id.empty()) {
        line(out, "REM MUSICBRAINZ_DISCID " + album.disc_id);
    }
    if (!disc.mcn.empty()) {
        line(out, "CATALOG " + disc.mcn);
    }
    // The CD-TEXT of the disc: a text that the user changed keeps its value from the disc in a REM ORIGINAL line.
    const cd::CdTextBlock* block =
        disc.cd_text && !disc.cd_text->blocks.empty() ? &disc.cd_text->blocks.front() : nullptr;
    const auto text_line = [&out](const char* indent, const char* key, const std::string& value,
                                  const std::string* original) {
        if (original != nullptr && !original->empty() && *original != value) {
            line(out, std::string(indent) + "REM ORIGINAL " + key + " " + quoted(*original));
        }
        if (!value.empty()) {
            line(out, std::string(indent) + key + " " + quoted(value));
        }
    };
    text_line("", "PERFORMER", album.artist, block != nullptr ? &block->album.performer : nullptr);
    text_line("", "TITLE", album.title, block != nullptr ? &block->album.title : nullptr);
    if (!cdt_name.empty()) {
        line(out, "CDTEXTFILE " + quoted(cdt_name));
    }
    line(out, "FILE " + quoted(bin_name) + " BINARY");
    const auto sessions = sessions_of(disc.toc);
    const bool multi = sessions.size() > 1;
    usize audio_index = 0;
    usize k = 0;  // The index of the track in the image, for modes.
    for (usize n = 0; n < sessions.size(); ++n) {
        const SessionRange& session = sessions[n];
        if (multi) {
            char number[24];
            std::snprintf(number, sizeof number, "%02zu", n + 1);
            line(out, std::string("REM SESSION ") + number);
            if (n > 0) {
                // The lead-in (60 s) and the pregap of 2 s of the first track; the rest of the gap is the lead-out.
                line(out, "REM LEAD-IN " + msf(kLeadIn));
            }
        }
        for (usize j = 0; j < session.tracks.size(); ++j, ++k) {
            const auto& t = disc.toc.tracks[session.tracks[j]];
            const auto mode = k < modes.size() ? modes[k] : (t.audio ? ImageTrackMode::audio : ImageTrackMode::mode1);
            char number[8];
            std::snprintf(number, sizeof number, "%02d", t.number);
            line(out, std::string("  TRACK ") + number + " " + cue_track_type(mode));
            s32 pregap = 0;
            if (t.audio) {
                const cd::CdTextEntry* entry = nullptr;
                if (block != nullptr) {
                    const int index = t.number - block->first_track;
                    if (index >= 0 && static_cast<usize>(index) < block->tracks.size()) {
                        entry = &block->tracks[static_cast<usize>(index)];
                    }
                }
                const auto* m = album.track(t.number);
                const std::string none;
                const std::string& title = m != nullptr ? m->title : none;
                const std::string& artist = m != nullptr ? m->artist : none;
                const std::string& songwriter = m != nullptr ? m->composer : none;
                text_line("    ", "TITLE", title, entry != nullptr ? &entry->title : nullptr);
                // An empty performer is the album performer, on the disc and in the album.
                const std::string original_performer =
                    entry == nullptr ? std::string{}
                                     : (entry->performer.empty() ? block->album.performer : entry->performer);
                const std::string& performer = artist.empty() ? album.artist : artist;
                if (!original_performer.empty() && original_performer != performer) {
                    text_line("    ", "PERFORMER", performer, &original_performer);
                } else if (!artist.empty()) {
                    text_line("    ", "PERFORMER", artist, nullptr);
                }
                text_line("    ", "SONGWRITER", songwriter, entry != nullptr ? &entry->songwriter : nullptr);
                if (audio_index < disc.isrcs.size() && !disc.isrcs[audio_index].empty()) {
                    line(out, "    ISRC " + disc.isrcs[audio_index]);
                }
                if (t.copy_permitted || t.pre_emphasis) {
                    line(out,
                         std::string("    FLAGS") + (t.copy_permitted ? " DCP" : "") + (t.pre_emphasis ? " PRE" : ""));
                }
                if (j > 0 && audio_index < disc.pregaps.size()) {
                    pregap = std::clamp(disc.pregaps[audio_index], 0, t.lba - session.first);
                }
                ++audio_index;
            }
            if (n > 0 && j == 0) {
                line(out, "    PREGAP " + msf(kSessionPregap));
            }
            const s32 at = session.file_first + (t.lba - session.first);
            if (pregap > 0) {
                line(out, "    INDEX 00 " + msf(at - pregap));
            }
            line(out, "    INDEX 01 " + msf(at));
        }
        if (multi && n + 1 < sessions.size()) {
            const s32 gap = sessions[n + 1].first - session.end;
            line(out, "REM LEAD-OUT " + msf(gap - kLeadIn - kSessionPregap));
        }
    }
    return out;
}

/// Reads each block of sectors until each sector has enough equal reads, then writes the best read
/// Encodes the CD-TEXT of the disc with the text of the album (see album_cd_text()), so that the CDT file and the
/// CUE sheet have the same text.
std::vector<u8> image_cd_text_packs(const DiscInfo& disc, const AlbumMetadata& album) {
    const auto text = album_cd_text(disc, album);
    if (!text) {
        return {};
    }
    auto packs = cd::encode_cd_text(*text);
    return packs.ok() ? std::move(packs.value()) : std::vector<u8>{};
}

namespace {

/// Measures the angles of the sectors of the image after the rip, at a constant angular velocity, and writes the DPM
/// file. A failure or a cancel keeps the image: it clears report.dpm and tells why in report.dpm_problem.
void measure_image_dpm(RawSectorReader& reader, s32 end, const ImageSettings& settings, ImageReport& report,
                       const std::function<void(f64)>& progress, f64 rip_part, const std::atomic<bool>* cancel) {
    reader.set_dpm_speed(true);
    ReaderDpmProbe probe(reader);
    cd::DpmSettings dpm;
    dpm.samples = settings.dpm_samples;
    auto m = cd::measure_dpm(
        probe, report.first, end, dpm,
        [&](f64 d) {
            if (progress) {
                progress(rip_part + (1.0 - rip_part) * d);
            }
        },
        cancel);
    reader.set_dpm_speed(false);
    if (m.ok()) {
        if (auto w = cd::write_dpm_file(report.dpm, m.value().data); w.ok()) {
            report.dpm_spread = m.value().spread;
            return;
        } else {
            report.dpm_problem = w.error().message;
        }
    } else {
        report.dpm_problem = m.error().message;
    }
    report.dpm.clear();
}

}  // namespace

/// Reads each session with re-reads, writes the raw bytes of each sector to the BIN file and its sub-channel, in
/// channel form, to the SUB file, writes the CDT and CUE files, then measures the DPM data when asked.
Result<ImageReport> rip_image(RawSectorReader& reader, const DiscInfo& disc, const AlbumMetadata& album,
                              const ImageSettings& settings, const std::function<void(f64)>& progress,
                              const std::atomic<bool>* cancel) {
    const auto& toc = disc.toc;
    if (!toc.valid()) {
        return fail(ErrorCode::invalid_argument, "The TOC of the disc is not valid");
    }
    if (settings.bin.empty()) {
        return fail(ErrorCode::invalid_argument, "The image has no file name");
    }
    const auto sessions = sessions_of(toc);
    ImageReport report;
    report.bin = settings.bin;
    report.cue = settings.bin;
    report.cue.replace_extension(".cue");
    report.first = sessions.front().first;
    for (const auto& session : sessions) {
        if (session.end <= session.first) {
            return fail(ErrorCode::invalid_argument, "A session of the disc has no sectors");
        }
        report.sessions.emplace_back(session.first, session.end - session.first);
        report.sectors += session.end - session.first;
    }
    report.read_offset = settings.read_offset;

    // The sub-channel when the drive gives it: a drive that cannot read it gives the sectors without it.
    bool with_sub = settings.write_sub;
    if (with_sub) {
        std::vector<u8> probe(raw_sector_size(cd::SubchannelMode::raw));
        if (!reader.read_raw(report.first, 1, cd::SubchannelMode::raw, probe).ok()) {
            std::vector<u8> plain(raw_sector_size(cd::SubchannelMode::none));
            if (reader.read_raw(report.first, 1, cd::SubchannelMode::none, plain).ok()) {
                with_sub = false;
                report.no_subchannel = true;
            }
        }
    }
    if (with_sub) {
        report.sub = settings.bin;
        report.sub.replace_extension(".sub");
    }
    const std::vector<u8> cd_text = image_cd_text_packs(disc, album);
    if (!cd_text.empty()) {
        report.cdt = settings.bin;
        report.cdt.replace_extension(".cdt");
    }
    if (settings.measure_dpm) {
        report.dpm = cd::dpm_file_for(settings.bin);
    }
    // The part of the progress for the rip: the DPM measure takes the rest.
    const f64 rip_part = settings.measure_dpm ? 0.75 : 1.0;
    for (const auto& p : {report.bin, report.cue, report.sub, report.cdt, report.dpm}) {
        if (!p.empty() && !settings.overwrite && std::filesystem::exists(p)) {
            return fail(ErrorCode::conflict, "The file exists: " + p.string());
        }
    }

    std::error_code ec;
    if (report.bin.has_parent_path()) {
        std::filesystem::create_directories(report.bin.parent_path(), ec);
    }
    auto bin_part = report.bin;
    bin_part += ".part";
    auto sub_part = report.sub;
    if (!sub_part.empty()) {
        sub_part += ".part";
    }
    const std::vector<std::filesystem::path> parts{bin_part, sub_part};
    std::ofstream bin(bin_part, std::ios::binary | std::ios::trunc);
    std::ofstream sub;
    if (!sub_part.empty()) {
        sub.open(sub_part, std::ios::binary | std::ios::trunc);
    }
    if (!bin || (!sub_part.empty() && !sub)) {
        remove_parts(parts);
        return fail(ErrorCode::io, "Cannot write the file " + report.bin.string());
    }

    report.modes.resize(toc.tracks.size(), ImageTrackMode::audio);
    const auto mode = with_sub ? cd::SubchannelMode::raw : cd::SubchannelMode::none;
    const usize raw_bytes = raw_sector_size(mode);
    const int min_reads = std::max(settings.min_equal_reads, 1);
    const int max_reads = std::max(settings.max_reads, min_reads);
    const u32 block = std::max<u32>(settings.block_sectors, 1);
    std::vector<u8> buffer(usize{block} * raw_bytes);
    std::vector<u8> zeros(raw_bytes, 0);
    std::vector<u8> channels(kSubchannelBytes);

    s64 done = 0;
    for (const SessionRange& session : sessions) {
        const s32 end = session.end;
        for (s32 lba = session.first; lba < end; lba += static_cast<s32>(block)) {
            if (cancel != nullptr && cancel->load()) {
                bin.close();
                sub.close();
                remove_parts(parts);
                return fail(ErrorCode::conflict, "The rip was cancelled");
            }
            const auto count = static_cast<u32>(std::min<s32>(static_cast<s32>(block), end - lba));
            std::vector<SectorVotes> votes(count);
            for (int pass = 0; pass < max_reads; ++pass) {
                // The range from the first to the last sector that needs more reads.
                u32 first = count;
                u32 last = 0;
                for (u32 i = 0; i < count; ++i) {
                    if (!votes[i].resolved) {
                        first = std::min(first, i);
                        last = i;
                    }
                }
                if (first == count) {
                    break;
                }
                if (pass > 0 && settings.defeat_cache) {
                    reader.defeat_raw_cache(lba + static_cast<s32>(first), end);
                }
                const u32 n = last - first + 1;
                const std::span<u8> out(buffer.data(), usize{n} * raw_bytes);
                if (reader.read_raw(lba + static_cast<s32>(first), n, mode, out).ok()) {
                    for (u32 i = first; i <= last; ++i) {
                        if (!votes[i].resolved) {
                            votes[i].add(out.subspan(usize{i - first} * raw_bytes, raw_bytes), min_reads);
                        }
                    }
                    continue;
                }
                // The range read failed: read each sector alone.
                for (u32 i = first; i <= last; ++i) {
                    if (votes[i].resolved) {
                        continue;
                    }
                    const std::span<u8> one(buffer.data(), raw_bytes);
                    if (reader.read_raw(lba + static_cast<s32>(i), 1, mode, one).ok()) {
                        votes[i].add(one, min_reads);
                    }
                }
            }
            for (u32 i = 0; i < count; ++i) {
                const s32 s = lba + static_cast<s32>(i);
                const auto& v = votes[i];
                report.extra_reads += std::max(v.reads - min_reads, 0);
                const auto* best = v.best();
                if (best == nullptr) {
                    report.unreadable.push_back(s);
                } else if (!v.resolved) {
                    report.suspicious.push_back(s);
                }
                const u8* raw = best != nullptr ? best->data() : zeros.data();
                bin.write(reinterpret_cast<const char*>(raw), static_cast<std::streamsize>(cd::sector_bytes));
                if (sub.is_open()) {
                    cd::symbols_to_channels(std::span<const u8>(raw + cd::sector_bytes, kSubchannelBytes), channels);
                    sub.write(reinterpret_cast<const char*>(channels.data()),
                              static_cast<std::streamsize>(channels.size()));
                }
                // The mode of a data track comes from its first sector.
                for (const usize k : session.tracks) {
                    const auto& t = toc.tracks[k];
                    if (!t.audio && t.lba == s) {
                        report.modes[k] = best != nullptr ? data_sector_mode(*best) : ImageTrackMode::mode1;
                    }
                }
            }
            done += count;
            if (progress) {
                progress(rip_part * static_cast<f64>(done) / static_cast<f64>(report.sectors));
            }
        }
    }
    bin.close();
    sub.close();
    if (!bin || (sub_part.empty() ? false : !sub)) {
        remove_parts(parts);
        return fail(ErrorCode::io, "Cannot write the file " + report.bin.string());
    }

    // The read offset correction of each run of audio tracks in a session.
    if (settings.read_offset != 0) {
        std::fstream file(bin_part, std::ios::binary | std::ios::in | std::ios::out);
        const s64 shift = s64{settings.read_offset} * 4;
        for (const SessionRange& session : sessions) {
            for (usize j = 0; j < session.tracks.size();) {
                if (!toc.tracks[session.tracks[j]].audio) {
                    ++j;
                    continue;
                }
                const s32 run_first = toc.tracks[session.tracks[j]].lba;
                while (j < session.tracks.size() && toc.tracks[session.tracks[j]].audio) {
                    ++j;
                }
                const s32 run_end = j < session.tracks.size() ? toc.tracks[session.tracks[j]].lba : session.end;
                const auto at = [&](s32 lba) {
                    return static_cast<u64>(session.file_first + (lba - session.first)) * cd::sector_bytes;
                };
                if (auto ok = shift_run(file, at(run_first), at(run_end), shift); !ok.ok() || !file) {
                    file.close();
                    remove_parts(parts);
                    return ok.ok() ? fail(ErrorCode::io, "Cannot correct the read offset of the image") : ok.error();
                }
            }
        }
    }

    if (!report.cdt.empty()) {
        std::ofstream cdt(report.cdt, std::ios::binary | std::ios::trunc);
        cdt.write(reinterpret_cast<const char*>(cd_text.data()), static_cast<std::streamsize>(cd_text.size()));
        cdt.close();
        if (!cdt) {
            remove_parts({bin_part, sub_part, report.cdt});
            return fail(ErrorCode::io, "Cannot write the file " + report.cdt.string());
        }
    }
    report.cue_text = make_image_cue_sheet(disc, album, report.modes, report.bin.filename().string(),
                                           report.cdt.empty() ? std::string{} : report.cdt.filename().string());
    {
        auto cue_part = report.cue;
        cue_part += ".part";
        std::ofstream cue(cue_part, std::ios::binary | std::ios::trunc);
        cue.write(report.cue_text.data(), static_cast<std::streamsize>(report.cue_text.size()));
        cue.close();
        if (!cue) {
            remove_parts({bin_part, sub_part, cue_part, report.cdt});
            return fail(ErrorCode::io, "Cannot write the file " + report.cue.string());
        }
        std::filesystem::rename(cue_part, report.cue, ec);
    }
    std::filesystem::rename(bin_part, report.bin, ec);
    if (!ec && !sub_part.empty()) {
        std::filesystem::rename(sub_part, report.sub, ec);
    }
    if (ec) {
        return fail(ErrorCode::io, "Cannot rename the image files: " + ec.message());
    }
    if (settings.measure_dpm) {
        measure_image_dpm(reader, sessions.back().end, settings, report, progress, rip_part, cancel);
    }
    return report;
}

}  // namespace dc::dub
