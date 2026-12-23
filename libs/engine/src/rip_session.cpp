// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/rip_session.hpp"

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/offset.hpp>
#include <deckcast/cd/rip_log.hpp>
#include <deckcast/dub/cover_art.hpp>
#include <deckcast/dub/cue_sheet.hpp>
#include <deckcast/dub/hdcd_scan.hpp>
#include <deckcast/dub/version.hpp>
#include <deckcast/dub/wav_writer.hpp>
#include <deckcast/media/encode_queue.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

constexpr s64 kSectorBytes = static_cast<s64>(cd::sector_bytes);

/// Gives the time now in UTC as "YYYY-MM-DD HH:MM:SS UTC".
std::string utc_now() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &now);
#else
    gmtime_r(&now, &tm);
#endif
    std::array<char, 32> buffer{};
    std::strftime(buffer.data(), buffer.size(), "%Y-%m-%d %H:%M:%S UTC", &tm);
    return buffer.data();
}

/// Writes text to a file, through a temporary file, so that a failure leaves no part-written file.
Result<void> write_text(const std::filesystem::path& file, const std::string& text) {
    if (!write_file_atomic(file, text, true)) {
        return fail(ErrorCode::io, "Cannot write the file " + file.string());
    }
    return {};
}

/// The output file of one track while the rip runs.
struct FileState {
    TrackResult result;
    usize audio_index{0};  ///< The position of the track in the audio tracks.
    std::optional<WavWriter> writer;
    cd::Crc32 crc;
    cd::Crc32SkipZero crc_skip_zero;
    HdcdScan hdcd;
    bool finished{false};
};

/// Keeps the HDCD report of a file when the decoder found HDCD.
void set_hdcd(FileState& f) {
    const auto report = f.hdcd.report();
    f.result.hdcd = report.detected ? std::optional(report) : std::nullopt;
}

/// Sends the audio of the disc stream to the files of the plan, and drops audio that is in no file.
class Router {
public:
    /// The audio that is in no file, from its first byte. Kept only when keep_dropped is true.
    using Dropped = std::vector<std::pair<s64, std::vector<u8>>>;

    /// Takes the files, in disc order. With keep_dropped, it keeps the audio that is in no file.
    explicit Router(std::vector<FileState>& files, bool keep_dropped = false)
        : files_(files), keep_dropped_(keep_dropped) {}

    /// Gives the audio that is in no file.
    [[nodiscard]] Dropped& dropped() noexcept { return dropped_; }

    /// Sets the stream position to the start of a sector.
    void seek(s32 lba) { position_ = s64{lba} * kSectorBytes; }

    /// Writes the bytes at the stream position to the files that hold them, and finishes each file
    /// whose end the position reaches.
    Result<void> write(std::span<const u8> data) {
        while (!data.empty()) {
            FileState* target = nullptr;
            s64 limit = position_ + static_cast<s64>(data.size());
            for (auto& f : files_) {
                const s64 first = s64{f.result.plan.first} * kSectorBytes;
                const s64 end = s64{f.result.plan.end} * kSectorBytes;
                if (position_ >= first && position_ < end) {
                    target = &f;
                    limit = std::min(limit, end);
                    break;
                }
                if (first > position_) {
                    limit = std::min(limit, first);
                }
            }
            const auto count = static_cast<usize>(limit - position_);
            const auto part = data.first(count);
            if (target != nullptr) {
                if (auto ok = append(*target, part); !ok.ok()) {
                    return ok;
                }
                if (limit == s64{target->result.plan.end} * kSectorBytes) {
                    if (auto ok = finish(*target); !ok.ok()) {
                        return ok;
                    }
                }
            } else if (keep_dropped_) {
                if (dropped_.empty() ||
                    dropped_.back().first + static_cast<s64>(dropped_.back().second.size()) != position_) {
                    dropped_.emplace_back(position_, std::vector<u8>{});
                }
                dropped_.back().second.insert(dropped_.back().second.end(), part.begin(), part.end());
            }
            position_ = limit;
            data = data.subspan(count);
        }
        return {};
    }

    /// Opens the WAV file of a track when it is not open, and closes it with its CRCs.
    static Result<void> finish(FileState& f) {
        if (f.finished) {
            return {};
        }
        if (!f.writer) {
            auto made = WavWriter::create(f.result.wav);
            if (!made.ok()) {
                return made.error();
            }
            f.writer.emplace(std::move(made).value());
        }
        if (auto ok = f.writer->finish(); !ok.ok()) {
            return ok;
        }
        f.writer.reset();
        f.result.file_crc32 = f.crc.value();
        f.result.file_crc32_skip_zero = f.crc_skip_zero.value();
        set_hdcd(f);
        f.finished = true;
        return {};
    }

private:
    /// Adds bytes to the file of a track and to its CRCs.
    static Result<void> append(FileState& f, std::span<const u8> data) {
        if (!f.writer) {
            auto made = WavWriter::create(f.result.wav);
            if (!made.ok()) {
                return made.error();
            }
            f.writer.emplace(std::move(made).value());
        }
        f.crc.update(data);
        f.crc_skip_zero.update(data);
        f.hdcd.add(data);
        return f.writer->write(data);
    }

    std::vector<FileState>& files_;
    bool keep_dropped_;
    Dropped dropped_;
    s64 position_{0};
};

/// The audio of the disc after the rip, from the WAV files and the audio that is in no file. The
/// positions are bytes from the start of LBA 0, with the read offset corrected.
class DiscAudio {
public:
    /// Takes the files and the audio that is in no file.
    DiscAudio(std::vector<FileState>& files, Router::Dropped& dropped) : files_(files), dropped_(dropped) {}

    /// Reads bytes at a position. Bytes that are in no file and were not kept are 0.
    Result<void> read(s64 position, std::span<u8> out) {
        std::fill(out.begin(), out.end(), u8{0});
        const s64 end = position + static_cast<s64>(out.size());
        for (const auto& f : files_) {
            const s64 first = s64{f.result.plan.first} * kSectorBytes;
            const s64 last = s64{f.result.plan.end} * kSectorBytes;
            const s64 a = std::max(first, position);
            const s64 b = std::min(last, end);
            if (a >= b) {
                continue;
            }
            std::ifstream in(f.result.wav, std::ios::binary);
            in.seekg(static_cast<std::streamoff>(kWavHeader + a - first));
            in.read(reinterpret_cast<char*>(out.data() + (a - position)), static_cast<std::streamsize>(b - a));
            if (!in) {
                return fail(ErrorCode::io, "Cannot read the file " + f.result.wav.string());
            }
        }
        for (const auto& [first, data] : dropped_) {
            const s64 a = std::max(first, position);
            const s64 b = std::min(first + static_cast<s64>(data.size()), end);
            if (a < b) {
                std::copy_n(data.begin() + (a - first), b - a, out.begin() + (a - position));
            }
        }
        return {};
    }

    /// Adds (XOR) a 16-bit little-endian value to the word at a position.
    Result<void> add_word(s64 position, u16 value) {
        for (const auto& f : files_) {
            const s64 first = s64{f.result.plan.first} * kSectorBytes;
            const s64 last = s64{f.result.plan.end} * kSectorBytes;
            if (position < first || position + 2 > last) {
                continue;
            }
            std::fstream io(f.result.wav, std::ios::binary | std::ios::in | std::ios::out);
            const auto at = static_cast<std::streamoff>(kWavHeader + position - first);
            std::array<char, 2> word{};
            io.seekg(at);
            io.read(word.data(), 2);
            word[0] = static_cast<char>(static_cast<u8>(word[0]) ^ (value & 0xFFU));
            word[1] = static_cast<char>(static_cast<u8>(word[1]) ^ (value >> 8U));
            io.seekp(at);
            io.write(word.data(), 2);
            if (!io) {
                return fail(ErrorCode::io, "Cannot repair the file " + f.result.wav.string());
            }
            return {};
        }
        for (auto& [first, data] : dropped_) {
            if (position >= first && position + 2 <= first + static_cast<s64>(data.size())) {
                const auto i = static_cast<usize>(position - first);
                data[i] = static_cast<u8>(data[i] ^ (value & 0xFFU));
                data[i + 1] = static_cast<u8>(data[i + 1] ^ (value >> 8U));
            }
        }
        return {};
    }

private:
    static constexpr s64 kWavHeader = 44;
    std::vector<FileState>& files_;
    Router::Dropped& dropped_;
};

/// Calculates the CRCs and the HDCD report of each file, and the CRCs and the AccurateRip checksums of the TOC range of
/// each track, from the audio after a repair. Then it checks the AccurateRip result again.
Result<void> recalculate(DiscAudio& audio, std::vector<FileState>& files, const DiscInfo& disc,
                         const std::optional<AccurateRipData>& accuraterip) {
    const auto& toc = disc.toc;
    const auto tracks = toc.audio_tracks();
    std::vector<u8> buffer(256 * cd::sector_bytes);
    // Gives the bytes of a range to a function, part by part.
    const auto each_part = [&](s64 first, s64 end, const auto& use) -> Result<void> {
        for (s64 p = first; p < end;) {
            const auto n = static_cast<usize>(std::min<s64>(end - p, std::ssize(buffer)));
            const auto part = std::span<u8>(buffer).first(n);
            if (auto ok = audio.read(p, part); !ok.ok()) {
                return ok;
            }
            use(std::span<const u8>(part));
            p += static_cast<s64>(n);
        }
        return {};
    };
    for (auto& f : files) {
        cd::Crc32 crc;
        cd::Crc32SkipZero crc_skip_zero;
        f.hdcd.reset();
        auto ok = each_part(s64{f.result.plan.first} * kSectorBytes, s64{f.result.plan.end} * kSectorBytes,
                            [&](std::span<const u8> part) {
                                crc.update(part);
                                crc_skip_zero.update(part);
                                f.hdcd.add(part);
                            });
        if (!ok.ok()) {
            return ok;
        }
        f.result.file_crc32 = crc.value();
        f.result.file_crc32_skip_zero = crc_skip_zero.value();
        set_hdcd(f);

        auto& rip = f.result.rip;
        const usize index = f.result.plan.toc_index;
        const s64 first = s64{rip.first_lba} * kSectorBytes;
        const s64 bytes = s64{rip.sectors} * kSectorBytes;
        cd::AccurateRipChecksum checksum(static_cast<u64>(bytes / 4), index == tracks.front(), index == tracks.back());
        cd::Crc32 rip_crc;
        cd::Crc32SkipZero rip_crc_skip_zero;
        ok = each_part(first, first + bytes, [&](std::span<const u8> part) {
            checksum.update(part);
            rip_crc.update(part);
            rip_crc_skip_zero.update(part);
        });
        if (!ok.ok()) {
            return ok;
        }
        rip.accuraterip_v1 = checksum.v1();
        rip.accuraterip_v2 = checksum.v2();
        rip.crc32 = rip_crc.value();
        rip.crc32_skip_zero = rip_crc_skip_zero.value();
        if (accuraterip && accuraterip->found) {
            f.result.accurate = cd::match_accuraterip(accuraterip->entries, disc.accuraterip, f.audio_index,
                                                      rip.accuraterip_v1, rip.accuraterip_v2);
        }
    }
    return {};
}

/// Calculates the CTDB checksums of the audio of all tracks again, after a repair.
Result<cd::CtdbAccumulator> accumulate_again(DiscAudio& audio, const cd::Toc& toc) {
    cd::CtdbAccumulator sum(toc);
    const auto tracks = toc.audio_tracks();
    s64 p = s64{toc.tracks[tracks.front()].lba} * kSectorBytes;
    std::vector<u8> buffer(256 * cd::sector_bytes);
    while (!sum.complete()) {
        if (auto ok = audio.read(p, buffer); !ok.ok()) {
            return ok.error();
        }
        sum.add(buffer);
        p += std::ssize(buffer);
    }
    return sum;
}

/// Finds the entry that matches the rip best with the syndromes: an entry with no errors first,
/// then the entry with the most confidence. Gives nothing when no entry matches.
std::optional<std::pair<cd::CtdbEntry, cd::CtdbCheck>> best_ctdb_check(const cd::CtdbAccumulator& sum,
                                                                       const cd::CtdbData& ctdb) {
    std::optional<std::pair<cd::CtdbEntry, cd::CtdbCheck>> best;
    for (const auto& e : ctdb.entries) {
        auto check = sum.check(e);
        if (!check.ok() || !check.value().found) {
            continue;
        }
        const auto& c = check.value();
        const bool better = !best || (best->second.has_errors && !c.has_errors) ||
                            (best->second.has_errors == c.has_errors && e.confidence > best->first.confidence);
        if (better) {
            best.emplace(e, c);
        }
    }
    return best;
}

/// Repairs the rip with the repair data of an entry that matches with errors: gets 4, 8, then 16
/// rows, until the repair gives the checksum of the entry. Then it changes the words of the audio.
CtdbRepairReport repair_rip(const cd::CtdbAccumulator& sum, const cd::CtdbEntry& entry, const cd::CtdbCheck& check,
                            const RipSettings& settings, const cd::Toc& toc, DiscAudio& audio) {
    CtdbRepairReport r;
    r.entry_id = entry.id;
    r.confidence = entry.confidence;
    r.shift = check.shift;
    if (!entry.has_parity || entry.parity_url.empty()) {
        r.error = "the entry has no repair data";
        return r;
    }
    const int most = entry.npar > 0 ? std::min(entry.npar, cd::ctdb_max_parity) : cd::ctdb_max_parity;
    std::optional<cd::CtdbRepair> found;
    for (int npar = std::min(4, most);; npar = std::min(npar * 2, most)) {
        auto parity = settings.ctdb_parity(entry, npar);
        if (!parity.ok()) {
            r.error = "the repair data could not be read: " + parity.error().message;
            return r;
        }
        auto repair = sum.repair(entry, check.shift, parity.value());
        if (!repair.ok()) {
            r.error = repair.error().message;
            return r;
        }
        r.npar = npar;
        if (repair.value().can_recover && repair.value().crc_ok) {
            found = std::move(repair).value();
            break;
        }
        if (npar >= most) {
            break;
        }
    }
    if (!found) {
        r.error = "too many errors for " + std::to_string(r.npar) + " rows of repair data";
        return r;
    }
    const s32 first_lba = toc.tracks[toc.audio_tracks().front()].lba;
    const s64 base = s64{first_lba} * kSectorBytes;
    for (const auto& fix : found->fixes) {
        if (auto ok = audio.add_word(base + fix.byte, fix.value); !ok.ok()) {
            r.error = ok.error().message;
            return r;
        }
    }
    r.words = found->fixes.size();
    for (const auto s : found->sectors()) {
        r.sectors.push_back(first_lba + s);
    }
    r.repaired = true;
    return r;
}

/// Gives the codec name for the log.
const char* codec_name(const std::optional<media::Codec>& codec) {
    if (!codec) {
        return "WAV";
    }
    switch (*codec) {
        case media::Codec::flac: return "FLAC";
        case media::Codec::alac: return "ALAC";
        case media::Codec::mp3: return "MP3";
        case media::Codec::aac: return "AAC";
        case media::Codec::opus: return "Opus";
        case media::Codec::vorbis: return "Vorbis";
    }
    return "unknown";
}

/// Gives the CTDB lines of the log: the result of each track, or why there is none.
std::string ctdb_log(const std::optional<cd::CtdbData>& ctdb, const RipReport& report) {
    if (!ctdb) {
        return "CTDB: not checked\n";
    }
    if (!ctdb->found) {
        return "CTDB: the disc is not in the database\n";
    }
    if (!report.ctdb_found) {
        return "CTDB: not checked, because the rip does not have all tracks\n";
    }
    std::string out = "CTDB: " + std::to_string(ctdb->entries.size()) + " entries\n";
    for (const auto& t : report.tracks) {
        if (!t.ctdb) {
            continue;
        }
        std::array<char, 16> crc{};
        std::snprintf(crc.data(), crc.size(), "%08X", static_cast<unsigned>(t.ctdb->crc));
        std::string line = "  Track " + std::to_string(t.number) + ": CRC " + crc.data() + ", ";
        if (!t.ctdb->checked) {
            line += "too short to check";
        } else if (t.ctdb->accurate()) {
            line += "accurate (confidence " + std::to_string(t.ctdb->confidence) + " of " +
                    std::to_string(t.ctdb->total) + ")";
            if (t.ctdb->shift != 0) {
                line += " with a shift of " + std::to_string(t.ctdb->shift) + " samples";
            }
        } else {
            line += "not accurate (" + std::to_string(t.ctdb->total) + " rips in the database)";
        }
        out += line + "\n";
    }
    return out;
}

/// Gives the HDCD lines of the log: the tracks with HDCD and their decoded files.
std::string hdcd_log(const RipReport& report, const std::filesystem::path& folder) {
    const auto found = std::count_if(report.tracks.begin(), report.tracks.end(),
                                     [](const TrackResult& t) { return t.hdcd.has_value(); });
    if (found == 0) {
        return "HDCD: not found\n";
    }
    std::string out = "HDCD: found in " + std::to_string(found) + " of " + std::to_string(report.tracks.size()) +
                      " tracks. The files hold the audio of the disc without a change\n";
    for (const auto& t : report.tracks) {
        if (!t.hdcd) {
            continue;
        }
        out += "  Track " + std::to_string(t.number) + ": " + hdcd_summary(*t.hdcd) + "\n";
        if (!t.hdcd_output.empty()) {
            out += "  Track " + std::to_string(t.number) +
                   " decoded: " + t.hdcd_output.lexically_relative(folder).generic_string() + "\n";
        }
        if (!t.hdcd_error.empty()) {
            out += "  Track " + std::to_string(t.number) + " decode failed: " + t.hdcd_error + "\n";
        }
    }
    return out;
}

/// Gives the test and copy lines of the log: both CRCs of each track.
std::string test_log(const RipReport& report) {
    const auto tested =
        std::count_if(report.tracks.begin(), report.tracks.end(), [](const TrackResult& t) { return t.test; });
    if (tested == 0) {
        return "Test and copy: off\n";
    }
    const auto same = std::count_if(report.tracks.begin(), report.tracks.end(),
                                    [](const TrackResult& t) { return t.test && t.test->matches(); });
    std::string out = "Test and copy: " + std::to_string(same) + " of " + std::to_string(tested) +
                      " tracks gave the same CRC in both reads\n";
    for (const auto& t : report.tracks) {
        if (!t.test) {
            continue;
        }
        std::array<char, 80> line{};
        std::snprintf(line.data(), line.size(), "  Track %d: test read CRC %08X, second read CRC %08X, %s\n", t.number,
                      static_cast<unsigned>(t.test->test_crc), static_cast<unsigned>(t.test->copy_crc),
                      t.test->matches() ? "same" : "different");
        out += line.data();
    }
    return out;
}

/// Gives the CTDB repair and submission lines of the log.
std::string ctdb_repair_log(const RipReport& report) {
    std::string out;
    if (report.ctdb_repair) {
        const auto& r = *report.ctdb_repair;
        if (r.repaired) {
            out += "CTDB repair: " + ctdb_repair_summary(r) + " with entry " + std::to_string(r.entry_id) + " (" +
                   std::to_string(r.npar) + " rows of repair data)\n";
            std::string list;
            for (const auto lba : r.sectors) {
                list += (list.empty() ? "" : ", ") + cd::format_msf(lba);
            }
            out += "  Repaired sectors: " + list + "\n";
        } else {
            out += "CTDB repair: " + ctdb_repair_summary(r) + "\n";
        }
    }
    if (report.ctdb_submission) {
        out += "CTDB submission: ready\n";
    } else if (!report.ctdb_submit_note.empty()) {
        out += "CTDB submission: none, " + report.ctdb_submit_note + "\n";
    }
    return out;
}

/// Makes the CTDB submission of the rip when it may go to CTDB: all tracks, all secure, not
/// repaired, and either an entry that matches with no errors or an accurate AccurateRip result.
void make_submission(RipReport& report, const cd::CtdbAccumulator& sum, const cd::CtdbData& lookup,
                     const std::optional<std::pair<cd::CtdbEntry, cd::CtdbCheck>>& best, const RipSettings& settings,
                     const DiscInfo& disc, const AlbumMetadata& album, bool all_tracks) {
    if (!all_tracks || !sum.complete()) {
        report.ctdb_submit_note = "the rip does not have all tracks";
        return;
    }
    if (report.ctdb_repair && report.ctdb_repair->repaired) {
        report.ctdb_submit_note = "the rip was repaired";
        return;
    }
    if (!sum.has_syndromes()) {
        report.ctdb_submit_note = "the disc is too short";
        return;
    }
    if (!std::all_of(report.tracks.begin(), report.tracks.end(), [](const TrackResult& t) { return t.secure(); })) {
        report.ctdb_submit_note = "a track is not secure";
        return;
    }
    if (std::any_of(report.tracks.begin(), report.tracks.end(),
                    [](const TrackResult& t) { return t.test && !t.test->matches(); })) {
        report.ctdb_submit_note = "a test read is different from its copy";
        return;
    }
    cd::CtdbSubmitInfo info;
    info.user_id = settings.ctdb_user_id;
    info.drive_name = disc.drive.vendor.empty() ? std::string{} : cd::accuraterip_drive_name(disc.drive);
    info.barcode = disc.mcn;
    info.artist = album.artist;
    info.title = album.title;
    info.npar = cd::ctdb_max_parity;
    info.parity_file = true;
    if (best && !best->second.has_errors) {
        info.confirm_id = best->first.id;
        info.shift = best->second.shift;
    } else {
        const bool accurate = std::all_of(report.tracks.begin(), report.tracks.end(),
                                          [](const TrackResult& t) { return t.accurate && t.accurate->accurate(); });
        if (!accurate) {
            report.ctdb_submit_note = "the rip matches no CTDB entry and is not accurate in AccurateRip";
            return;
        }
    }
    auto made = sum.submission(lookup, info);
    if (!made.ok()) {
        report.ctdb_submit_note = made.error().message;
        return;
    }
    report.ctdb_submission = std::move(made).value();
}

}  // namespace

/// Counts the words and the sectors, or gives the error.
std::string ctdb_repair_summary(const CtdbRepairReport& repair) {
    if (!repair.repaired) {
        return "not done, " + repair.error;
    }
    return std::to_string(repair.words) + " words in " + std::to_string(repair.sectors.size()) + " sectors repaired";
}

/// Checks each track.
bool RipReport::ok() const noexcept {
    if (!cdg_error.empty() || (cdg && cdg->dropped() > 0)) {
        return false;
    }
    return std::all_of(tracks.begin(), tracks.end(), [](const TrackResult& t) {
        return t.secure() && t.encoded && t.hdcd_error.empty() && (!t.test || t.test->matches()) &&
               (!t.accurate || t.accurate->accurate()) && (!t.ctdb || !t.ctdb->checked || t.ctdb->accurate());
    });
}

/// Plans the files, rips the TOC tracks that the files need in order, queues each encode when its
/// track is ripped, then waits for the encodes and writes the CUE sheet and the log.
Result<RipReport> rip_album(cd::SectorReader& reader, const DiscInfo& disc, const AlbumMetadata& album,
                            const RipSettings& settings, const std::optional<AccurateRipData>& accuraterip,
                            const RipEvents& events, const std::atomic<bool>* cancel,
                            const std::optional<cd::CtdbData>& ctdb) {
    const auto& toc = disc.toc;
    const auto audio = toc.audio_tracks();
    if (audio.empty()) {
        return fail(ErrorCode::invalid_argument, "The disc has no audio track");
    }
    const int track_total = static_cast<int>(audio.size());
    const media::Codec name_codec = settings.codec.value_or(media::Codec::flac);

    // The files of the selected tracks.
    const auto plan = plan_track_files(toc, disc.pregaps, settings.gap_mode);
    std::vector<FileState> files;
    for (usize k = 0; k < plan.size(); ++k) {
        const int number = plan[k].number;
        if (!settings.tracks.empty() &&
            std::find(settings.tracks.begin(), settings.tracks.end(), number) == settings.tracks.end()) {
            continue;
        }
        FileState f;
        f.audio_index = k;
        f.result.number = number;
        f.result.plan = plan[k];
        auto relative =
            media::expand_output_template(settings.name_pattern, track_tags(album, number, track_total), name_codec);
        if (!relative.ok()) {
            return relative.error();
        }
        const auto output = settings.output_dir / relative.value();
        f.result.wav = output;
        f.result.wav.replace_extension(".wav");
        f.result.output = settings.codec ? output : f.result.wav;
        if (!settings.overwrite) {
            for (const auto& p : {f.result.output, f.result.wav}) {
                if (std::filesystem::exists(p)) {
                    return fail(ErrorCode::conflict, "The file exists: " + p.string());
                }
            }
        }
        files.push_back(std::move(f));
    }
    if (files.empty()) {
        return fail(ErrorCode::invalid_argument, "No selected track is an audio track of the disc");
    }

    // The TOC tracks whose sectors the files need. The TOC range of a track ends at the next track,
    // or at the end of the audio for the last audio track.
    std::set<usize> needed;
    for (usize k = 0; k < plan.size(); ++k) {
        const usize index = plan[k].toc_index;
        const s32 first = toc.tracks[index].lba;
        const s32 end =
            k + 1 == plan.size() ? std::min(toc.track_end(index), toc.audio_leadout()) : toc.track_end(index);
        for (const auto& f : files) {
            if (first < f.result.plan.end && f.result.plan.first < end) {
                needed.insert(k);
            }
        }
    }

    // The encode queue. Its callback finds the track of a job from the output file. The names of the
    // decoded HDCD files are known before the queue starts, so the callback only reads the maps.
    std::map<std::filesystem::path, int> number_of_output;
    std::map<std::filesystem::path, int> number_of_hdcd;
    for (const auto& f : files) {
        number_of_output[f.result.output] = f.result.number;
        if (settings.hdcd_decode && settings.codec) {
            number_of_hdcd[hdcd_output_for(f.result.output, ".flac")] = f.result.number;
        }
    }
    std::mutex encode_mutex;
    std::map<int, std::string> encode_errors;
    std::map<int, std::string> hdcd_errors;
    media::EncodeQueue queue(settings.encode_threads, [&](const media::JobStatus& status) {
        if (const auto h = number_of_hdcd.find(status.output); h != number_of_hdcd.end()) {
            if (media::is_finished(status.state)) {
                const std::lock_guard lock(encode_mutex);
                hdcd_errors[h->second] = status.state == media::JobState::done ? std::string{}
                                         : status.error.empty()                ? std::string("The encode failed")
                                                                               : status.error;
            }
            return;
        }
        const auto it = number_of_output.find(status.output);
        if (it == number_of_output.end()) {
            return;
        }
        const bool done = media::is_finished(status.state);
        std::string error;
        if (status.state == media::JobState::failed) {
            error = status.error.empty() ? "The encode failed" : status.error;
        } else if (status.state == media::JobState::cancelled) {
            error = "The encode was cancelled";
        }
        if (done) {
            const std::lock_guard lock(encode_mutex);
            encode_errors[it->second] = error;
        }
        if (events.on_encode) {
            events.on_encode(it->second, status.progress, done, error);
        }
    });

    // The CTDB check needs the audio of all tracks, in order. The repair and the submission also need
    // the syndromes. A repair changes the files, so the encodes wait for it.
    std::optional<cd::CtdbAccumulator> ctdb_sum;
    const bool all_needed = needed.size() == plan.size();
    const bool may_repair = ctdb && ctdb->found && all_needed && static_cast<bool>(settings.ctdb_parity);
    const bool may_submit = ctdb && all_needed && settings.ctdb_submit;
    if ((ctdb && ctdb->found && all_needed) || may_submit) {
        ctdb_sum.emplace(toc, may_repair || may_submit);
    }
    std::vector<FileState*> deferred;
    std::set<int> hdcd_queued;

    // Queues the encode of a track file, with the HDCD tag when the file has HDCD. With hdcd_decode,
    // it also writes the decoded 24-bit WAV file of a file with HDCD, and queues its FLAC encode.
    const auto queue_track = [&](FileState& f) {
        auto tags = track_tags(album, f.result.number, track_total);
        if (settings.codec) {
            media::EncodeJob job;
            job.input = f.result.wav;
            job.output = f.result.output;
            job.overwrite = settings.overwrite;
            job.options.codec = *settings.codec;
            job.options.compression_level = settings.compression_level;
            job.options.bit_rate = settings.bit_rate;
            job.options.tags = tags;
            if (f.result.hdcd) {
                job.options.tags.emplace_back(kHdcdTag, kHdcdTagEncoded);
            }
            queue.submit(std::move(job));
        }
        if (!f.result.hdcd || !settings.hdcd_decode) {
            return;
        }
        const auto wav = hdcd_output_for(f.result.output, ".wav");
        const auto decoded = settings.codec ? hdcd_output_for(f.result.output, ".flac") : wav;
        if (!settings.overwrite && (std::filesystem::exists(wav) || std::filesystem::exists(decoded))) {
            f.result.hdcd_error = "The file exists: " + decoded.string();
            return;
        }
        if (auto made = write_hdcd_wav(f.result.wav, wav); !made.ok()) {
            f.result.hdcd_error = made.error().message;
            return;
        }
        if (!settings.codec) {
            f.result.hdcd_output = wav;
            return;
        }
        media::EncodeJob job;
        job.input = wav;
        job.output = decoded;
        job.overwrite = settings.overwrite;
        job.options.codec = media::Codec::flac;
        job.options.compression_level = settings.codec == media::Codec::flac ? settings.compression_level : -1;
        job.options.bits_per_sample = 24;
        job.options.tags = std::move(tags);
        job.options.tags.emplace_back(kHdcdTag, kHdcdTagDecoded);
        hdcd_queued.insert(f.result.number);
        queue.submit(std::move(job));
    };

    Router router(files, may_repair);
    for (const usize k : needed) {
        const usize toc_index = plan[k].toc_index;
        const int number = plan[k].number;
        router.seek(toc.tracks[toc_index].lba);
        // Makes the progress function of a read: it tells the event of the read, and stops the read on a cancel.
        const auto progress_to = [&](const std::function<void(int, f64)>& event) {
            return [&event, cancel, number](f64 p) {
                if (is_cancelled(cancel)) {
                    return false;
                }
                if (event) {
                    event(number, p);
                }
                return true;
            };
        };

        // The test read. A track that is read only for the pregap of the next track has no result, so no test.
        std::optional<u32> test_crc;
        if (settings.test_and_copy &&
            std::any_of(files.begin(), files.end(), [k](const FileState& f) { return f.audio_index == k; })) {
            auto tested = cd::rip_track(
                reader, toc, toc_index, settings.rip, [](std::span<const u8>) { return Result<void>{}; },
                progress_to(events.on_test_progress));
            if (!tested.ok()) {
                return tested.error();
            }
            test_crc = tested.value().crc32;
            if (settings.rip.defeat_cache) {
                // A short track can fit in the cache of the drive. The copy must come from the disc.
                reader.defeat_cache(toc.tracks[toc_index].lba, toc.audio_leadout());
            }
        }
        auto ripped = cd::rip_track(
            reader, toc, toc_index, settings.rip,
            [&](std::span<const u8> data) {
                if (ctdb_sum) {
                    ctdb_sum->add(data);
                }
                return router.write(data);
            },
            progress_to(events.on_rip_progress));
        if (!ripped.ok()) {
            return ripped.error();
        }
        // The file of this TOC track is complete now: its end is in the TOC range of the track.
        for (auto& f : files) {
            if (f.audio_index != k) {
                continue;
            }
            if (auto ok = Router::finish(f); !ok.ok()) {
                return ok.error();
            }
            f.result.rip = ripped.value();
            if (test_crc) {
                f.result.test = TestRead{*test_crc, f.result.rip.crc32};
            }
            if (accuraterip && accuraterip->found) {
                f.result.accurate = cd::match_accuraterip(accuraterip->entries, disc.accuraterip, k,
                                                          f.result.rip.accuraterip_v1, f.result.rip.accuraterip_v2);
            }
            if (!settings.codec) {
                f.result.encoded = true;
            }
            if (may_repair) {
                deferred.push_back(&f);
            } else {
                queue_track(f);
            }
            if (events.on_track_ripped) {
                events.on_track_ripped(f.result);
            }
        }
    }
    RipReport report;
    const bool ctdb_complete = ctdb_sum && ctdb_sum->complete();
    std::optional<std::pair<cd::CtdbEntry, cd::CtdbCheck>> best;
    if (ctdb_complete && ctdb_sum->has_syndromes() && ctdb && ctdb->found) {
        best = best_ctdb_check(*ctdb_sum, *ctdb);
    }
    if (may_repair && best && best->second.has_errors) {
        DiscAudio disc_audio(files, router.dropped());
        report.ctdb_repair = repair_rip(*ctdb_sum, best->first, best->second, settings, toc, disc_audio);
        if (report.ctdb_repair->repaired) {
            if (auto ok = recalculate(disc_audio, files, disc, accuraterip); !ok.ok()) {
                return ok.error();
            }
            auto again = accumulate_again(disc_audio, toc);
            if (!again.ok()) {
                return again.error();
            }
            ctdb_sum.emplace(std::move(again).value());
        }
    }
    for (auto* f : deferred) {
        queue_track(*f);
    }
    queue.wait_all();

    for (auto& f : files) {
        if (settings.codec) {
            const std::lock_guard lock(encode_mutex);
            const auto it = encode_errors.find(f.result.number);
            f.result.encode_error = it == encode_errors.end() ? "The encode did not run" : it->second;
            f.result.encoded = f.result.encode_error.empty();
            if (f.result.encoded && !settings.keep_wav) {
                std::error_code ignored;
                std::filesystem::remove(f.result.wav, ignored);
            }
            if (hdcd_queued.contains(f.result.number)) {
                const auto h = hdcd_errors.find(f.result.number);
                f.result.hdcd_error = h == hdcd_errors.end() ? "The encode did not run" : h->second;
                if (f.result.hdcd_error.empty()) {
                    f.result.hdcd_output = hdcd_output_for(f.result.output, ".flac");
                    if (!settings.keep_wav) {
                        std::error_code ignored;
                        std::filesystem::remove(hdcd_output_for(f.result.output, ".wav"), ignored);
                    }
                }
            }
        }
        report.tracks.push_back(std::move(f.result));
    }

    if (ctdb_complete && ctdb && ctdb->found) {
        report.ctdb_found = true;
        for (const auto& m : ctdb_sum->match(*ctdb)) {
            for (auto& t : report.tracks) {
                if (t.number == m.number) {
                    t.ctdb = m;
                }
            }
        }
    }

    // The CUE sheet and the log go into the folder of the first file, named after the album.
    const auto folder = report.tracks.front().output.parent_path();
    auto stem = media::expand_output_template("{album}", track_tags(album, report.tracks.front().number, track_total),
                                              name_codec);
    const std::string base = stem.ok() ? stem.value().stem().string() : std::string("Rip");

    // The cover: in the tags of each encoded file, and as a file in the folder.
    if (album.cover && !album.cover->data.empty()) {
        if (settings.codec) {
            for (const auto& t : report.tracks) {
                if (!t.encoded || !t.encode_error.empty()) {
                    continue;
                }
                if (auto ok = embed_cover(t.output, *album.cover); !ok.ok() && report.cover_error.empty()) {
                    report.cover_error = ok.error().message;
                }
            }
        }
        if (auto file = write_cover_file(folder, *album.cover, settings.overwrite); file.ok()) {
            report.cover = file.value();
        } else if (report.cover_error.empty()) {
            report.cover_error = file.error().message;
        }
    }
    const bool all_tracks = static_cast<int>(report.tracks.size()) == track_total;

    if (may_submit) {
        make_submission(report, *ctdb_sum, *ctdb, best, settings, disc, album, all_tracks);
    }

    if (settings.write_cue && all_tracks) {
        std::vector<CueTrackFile> cue_files;
        for (const auto& t : report.tracks) {
            CueTrackFile c;
            c.plan = t.plan;
            c.file_name = t.output.lexically_relative(folder).generic_string();
            c.isrc = t.plan.toc_index < toc.tracks.size() && t.plan.number - disc.first_audio_track() >= 0 &&
                             static_cast<usize>(t.plan.number - disc.first_audio_track()) < disc.isrcs.size()
                         ? disc.isrcs[static_cast<usize>(t.plan.number - disc.first_audio_track())]
                         : std::string{};
            c.pre_emphasis = toc.tracks[t.plan.toc_index].pre_emphasis;
            c.copy_permitted = toc.tracks[t.plan.toc_index].copy_permitted;
            cue_files.push_back(std::move(c));
        }
        report.cue = folder / (base + ".cue");
        const auto text = make_cue_sheet(album, cue_files, settings.gap_mode, disc.mcn, std::string(program_name()));
        if (auto ok = write_text(report.cue, text); !ok.ok()) {
            return ok.error();
        }
    }

    cd::RipLog log;
    log.program = std::string(program_name());
    log.date = settings.date.empty() ? utc_now() : settings.date;
    log.artist = album.artist;
    log.album = album.title;
    log.drive = disc.drive;
    log.options = settings.rip;
    log.c2_used = settings.rip.use_c2 && reader.has_c2();
    log.toc = toc;
    log.accuraterip = disc.accuraterip;
    log.accuraterip_found = accuraterip && accuraterip->found;
    for (const auto& t : report.tracks) {
        cd::RipLogTrack lt;
        lt.rip = t.rip;
        // The CRCs of the log cover the audio in the file, so that they can be checked against the file.
        lt.rip.crc32 = t.file_crc32;
        lt.rip.crc32_skip_zero = t.file_crc32_skip_zero;
        lt.accuraterip = t.accurate;
        lt.file = t.output.lexically_relative(folder).generic_string();
        log.tracks.push_back(std::move(lt));
    }
    report.log_text = cd::format_rip_log(log);
    report.log_text += "\nGap handling: " + std::string(to_string(settings.gap_mode)) + "\n";
    report.log_text +=
        std::string("Gaps: ") + (disc.gaps_scanned ? "found from the Q sub-channel" : disc.scan_note) + "\n";
    if (!disc.mcn.empty()) {
        report.log_text += "Catalogue number: " + disc.mcn + "\n";
    }
    if (disc.cdg) {
        report.log_text += "Sub-channel data: " + disc.cdg->kind() + "\n";
    }
    report.log_text += "Output format: " + std::string(codec_name(settings.codec)) + "\n";
    report.log_text += test_log(report);
    report.log_text += hdcd_log(report, folder);
    report.log_text += ctdb_log(ctdb, report);
    report.log_text += ctdb_repair_log(report);
    if (!report.cover.empty()) {
        report.log_text += "Cover: " + report.cover.filename().string() + "\n";
    }
    if (!report.cover_error.empty()) {
        report.log_text += "Cover failed: " + report.cover_error + "\n";
    }
    for (const auto& t : report.tracks) {
        if (!t.encode_error.empty()) {
            report.log_text += "Track " + std::to_string(t.number) + " encode failed: " + t.encode_error + "\n";
        }
    }
    if (settings.write_log) {
        report.log = folder / (base + ".log");
        if (auto ok = write_text(report.log, report.log_text); !ok.ok()) {
            return ok.error();
        }
    }
    return report;
}

/// Maps each track of the rip to its .cdg file, then rips the packs of the sectors of its file into
/// the .cdg and .mid files.
Result<CdgReport> rip_cdg_files(RawSectorReader& reader, const DiscInfo& disc, const RipReport& rip,
                                const RipSettings& settings, const std::function<void(int, f64)>& progress,
                                const std::atomic<bool>* cancel) {
    if (!disc.cdg) {
        return fail(ErrorCode::invalid_argument, "The disc has no CD+G, CD+EG or CD+MIDI data");
    }
    if (rip.tracks.empty()) {
        return fail(ErrorCode::invalid_argument, "The rip has no track");
    }
    std::vector<TrackFile> files;
    std::vector<std::filesystem::path> outputs;
    for (const auto& t : rip.tracks) {
        files.push_back(t.plan);
        outputs.push_back(cdg_file_for(t.output));
    }
    CdgSettings cdg;
    cdg.overwrite = settings.overwrite;
    std::function<void(usize, f64)> each;
    if (progress) {
        each = [&](usize f, f64 p) { progress(files[f].number, p); };
    }
    return rip_cdg(reader, disc.toc, *disc.cdg, files, outputs, cdg, each, cancel);
}

/// Expands the folder part of the name pattern, then adds the album title (or the disc kind and a
/// TOC number) as the name.
Result<std::filesystem::path> image_path(const RipSettings& settings, const AlbumMetadata& album,
                                         const DiscInfo& disc) {
    AlbumMetadata named = album;
    if (named.title.empty()) {
        u32 id = 2166136261U;  // FNV-1a of the track starts and the lead-out.
        auto mix = [&id](s32 v) {
            for (int b = 0; b < 4; ++b) {
                id = (id ^ ((static_cast<u32>(v) >> (8 * b)) & 0xFFU)) * 16777619U;
            }
        };
        for (const auto& t : disc.toc.tracks) {
            mix(t.lba);
        }
        mix(disc.toc.leadout);
        std::array<char, 16> hex{};
        std::snprintf(hex.data(), hex.size(), "%08X", static_cast<unsigned>(id));
        named.title = disc.kind() + " " + hex.data();
    }
    const int first = disc.toc.tracks.empty() ? 1 : disc.toc.tracks.front().number;
    const auto tags = track_tags(named, first, static_cast<int>(disc.toc.tracks.size()));
    const auto pattern = std::filesystem::path(settings.name_pattern).parent_path();
    std::filesystem::path folder = settings.output_dir;
    if (!pattern.empty()) {
        auto expanded = media::expand_output_template(pattern.generic_string() + "/x", tags, media::Codec::flac);
        if (!expanded.ok()) {
            return expanded.error();
        }
        folder /= expanded.value().parent_path();
    }
    auto name = media::expand_output_template("{album}", tags, media::Codec::flac);
    if (!name.ok()) {
        return name.error();
    }
    return folder / (name.value().stem().string() + ".bin");
}

}  // namespace dc::dub
