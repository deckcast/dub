// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/cd/dpm.hpp>
#include <deckcast/cd/game_disc.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/rip_log.hpp>
#include <deckcast/dub/disc_read.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <string>
#include <system_error>

namespace dc::dub {

namespace {

/// The part of the progress that the rip takes when a conversion follows it.
constexpr f64 kRipShare = 0.7;

/// Removes a file and ignores a failure.
void remove_quietly(const std::filesystem::path& file) {
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
}

/// Gives a path with its extension replaced: "disc.iso" and ".log" give "disc.log".
std::filesystem::path with_extension(std::filesystem::path file, const char* extension) {
    file.replace_extension(extension);
    return file;
}

/// Writes text to a file. It fails with io when the file cannot be written.
Result<void> write_text(const std::filesystem::path& file, const std::string& text) {
    if (!write_file_atomic(file, text)) {
        return Error{ErrorCode::io, "Cannot write " + path_to_utf8(file)};
    }
    return {};
}

/// Reads one sector up to max_reads times. Gives true when a read gave it.
bool read_one(cd::DiscReader& reader, s32 lba, int max_reads, std::span<u8> out, s64& retries) {
    for (int attempt = 0; attempt < max_reads; ++attempt) {
        ++retries;
        if (reader.read_data(lba, 1, out).ok()) {
            return true;
        }
    }
    std::fill(out.begin(), out.end(), u8{0});
    return false;
}

}  // namespace

/// Reads block after block; a failed block is read again one sector at a time.
Result<DataReadReport> read_data_image(cd::DiscReader& reader, s32 sectors, const DataReadSettings& settings,
                                       const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    if (sectors <= 0) {
        return Error{ErrorCode::invalid_argument, "The disc has no data sectors"};
    }
    if (settings.iso.empty()) {
        return Error{ErrorCode::invalid_argument, "The image has no file name"};
    }
    DataReadReport report;
    report.iso = settings.iso;
    report.sectors = sectors;
    const auto log = with_extension(settings.iso, ".log");
    if (!settings.overwrite && std::filesystem::exists(settings.iso)) {
        return Error{ErrorCode::conflict, path_to_utf8(settings.iso) + " exists"};
    }
    if (settings.iso.has_parent_path()) {
        std::error_code folder_error;
        std::filesystem::create_directories(settings.iso.parent_path(), folder_error);
    }
    auto temp = settings.iso;
    temp += ".part";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) {
        return Error{ErrorCode::io, "Cannot write " + path_to_utf8(settings.iso)};
    }
    const auto abandon = [&](Error error) -> Result<DataReadReport> {
        out.close();
        remove_quietly(temp);
        return error;
    };
    const u32 block = std::max<u32>(1, settings.block_sectors);
    const int max_reads = std::max(1, settings.max_reads);
    std::vector<u8> buffer(usize{block} * cd::data_sector_bytes);
    for (s32 lba = 0; lba < sectors;) {
        if (is_cancelled(cancel)) {
            return abandon(Error{ErrorCode::conflict, "The read was cancelled"});
        }
        const auto n = static_cast<u32>(std::min<s64>(block, sectors - lba));
        const std::span<u8> part(buffer.data(), usize{n} * cd::data_sector_bytes);
        if (!reader.read_data(lba, n, part).ok()) {
            for (u32 i = 0; i < n; ++i) {
                const s32 at = lba + static_cast<s32>(i);
                if (!read_one(reader, at, max_reads,
                              part.subspan(usize{i} * cd::data_sector_bytes, cd::data_sector_bytes), report.retries)) {
                    report.unreadable.push_back(at);
                }
            }
        }
        out.write(reinterpret_cast<const char*>(part.data()), static_cast<std::streamsize>(part.size()));
        if (!out) {
            return abandon(Error{ErrorCode::io, "Cannot write " + path_to_utf8(settings.iso)});
        }
        lba += static_cast<s32>(n);
        if (progress) {
            progress(static_cast<f64>(lba) / static_cast<f64>(sectors));
        }
    }
    out.close();
    if (!out) {
        return abandon(Error{ErrorCode::io, "Cannot write " + path_to_utf8(settings.iso)});
    }
    std::error_code ec;
    std::filesystem::rename(temp, settings.iso, ec);
    if (ec) {
        remove_quietly(temp);
        return Error{ErrorCode::io, "Cannot rename " + path_to_utf8(temp) + ": " + ec.message()};
    }
    if (settings.write_log) {
        std::vector<ReadLogFact> facts{{"Image", path_to_utf8(settings.iso.filename())},
                                       {"Sectors", std::to_string(sectors)},
                                       {"Bytes", std::to_string(s64{sectors} * 2048)},
                                       {"Retries", std::to_string(report.retries)}};
        facts.insert(facts.end(), settings.facts.begin(), settings.facts.end());
        if (auto written = write_text(log, read_log_text("DeckCast Dub read log", facts, report.unreadable, {}));
            !written.ok()) {
            return written.error();
        }
        report.log = log;
    }
    return report;
}

/// Gives the disc, and the protected sectors when there are some.
std::vector<ReadLogFact> DataDisc::facts() const {
    std::vector<ReadLogFact> out{{"Disc", name}};
    if (blank > 0) {
        out.push_back({"Protected sectors (zeros)", std::to_string(blank)});
    }
    return out;
}

/// Looks for a game disc first, because such a disc can have a wrong profile or a wrong size.
Result<std::optional<DataDisc>> open_data_disc(cd::Drive& drive) {
    auto game = cd::open_game_disc(drive);
    if (!game.ok()) {
        return game.error();
    }
    auto profile = drive.current_profile();
    const auto family = profile.ok() ? cd::media_family(profile.value()) : cd::MediaFamily::cd;
    const bool dvd_or_bd = family == cd::MediaFamily::dvd || family == cd::MediaFamily::bd;
    DataDisc disc;
    disc.profile = dvd_or_bd ? profile.value() : cd::profile::dvd_rom;
    if (game.value()) {
        auto& found = *game.value();
        disc.name = std::string(cd::game_disc_name(found.kind)) + " disc";
        disc.sectors = found.sectors;
        for (const auto& range : found.blank) {
            disc.blank += range.end - range.first;
        }
        disc.note = std::move(found.note);
        disc.reader = std::move(found.reader);
        return std::optional<DataDisc>(std::move(disc));
    }
    if (!dvd_or_bd) {
        return std::optional<DataDisc>{};
    }
    auto sectors = drive.read_capacity();
    if (!sectors.ok()) {
        return sectors.error();
    }
    disc.name = cd::profile_name(disc.profile);
    disc.sectors = sectors.value();
    disc.reader = std::make_unique<cd::DriveReader>(drive);
    return std::optional<DataDisc>(std::move(disc));
}

/// Checks the page code and the length, then sets byte 3.
Result<void> apply_read_retries(std::span<u8> page, u8 count) {
    if (page.size() < 4 || (page[0] & 0x3FU) != 0x01) {
        return Error{ErrorCode::parse, "The Read/Write Error Recovery mode page is missing"};
    }
    page[0] = static_cast<u8>(page[0] & 0x3FU);  // The PS bit is 0 in MODE SELECT.
    page[3] = count;
    return {};
}

/// Reads page 01h with MODE SENSE (10), changes the count and sends it back with MODE SELECT (10).
Result<u8> set_read_retries(cd::Drive& drive, u8 count) {
    std::vector<u8> sense(8 + 8 + 32);
    auto status =
        drive.run(cd::mode_sense10_cdb(0x01, static_cast<u16>(sense.size())), sense, cd::DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    const usize descriptors = (usize{sense[6]} << 8U) | sense[7];
    const usize at = 8 + descriptors;
    if (at + 4 > sense.size()) {
        return Error{ErrorCode::parse, "The Read/Write Error Recovery mode page is missing"};
    }
    const usize length = std::min<usize>(usize{sense[at + 1]} + 2U, sense.size() - at);
    const u8 old = sense[at + 3];
    std::vector<u8> select(8, 0);  // The mode parameter header: all fields 0 for MODE SELECT.
    select.insert(select.end(), sense.begin() + static_cast<std::ptrdiff_t>(at),
                  sense.begin() + static_cast<std::ptrdiff_t>(at + length));
    if (auto applied = apply_read_retries(std::span<u8>(select).subspan(8), count); !applied.ok()) {
        return applied.error();
    }
    status = drive.run(cd::mode_select10_cdb(static_cast<u16>(select.size())), select, cd::DataDirection::to_device);
    if (!status.ok()) {
        return status.error();
    }
    return old;
}

/// Writes the title, the facts and the sector lists.
std::string read_log_text(std::string_view title, const std::vector<ReadLogFact>& facts,
                          const std::vector<s32>& unreadable, const std::vector<s32>& suspicious) {
    std::string text(title);
    text += "\n\n";
    usize width = 0;
    for (const auto& f : facts) {
        width = std::max(width, f.name.size());
    }
    for (const auto& f : facts) {
        text += f.name + ":" + std::string(width + 1 - f.name.size(), ' ') + f.value + "\n";
    }
    const auto list = [&text](const char* name, const std::vector<s32>& lbas) {
        text += "\n" + std::string(name) + ": " + std::to_string(lbas.size()) + "\n";
        for (const s32 lba : lbas) {
            text += "  LBA " + std::to_string(lba) + " (" + cd::format_msf(lba) + ")\n";
        }
    };
    if (unreadable.empty() && suspicious.empty()) {
        text += "\nAll sectors were read.\n";
        return text;
    }
    list("Unreadable sectors (zeros in the image)", unreadable);
    if (!suspicious.empty()) {
        list("Suspicious sectors (reads that did not agree)", suspicious);
    }
    return text;
}

/// Rips to BIN/CUE; converts from a temporary rip for the other containers.
Result<CdReadReport> read_cd_image(cd::DiscReader& reader, const DiscInfo& disc, const AlbumMetadata& album,
                                   const CdReadSettings& settings, const ImageConvertProgress& progress,
                                   const std::atomic<bool>* cancel) {
    if (settings.output.empty()) {
        return Error{ErrorCode::invalid_argument, "The image has no file name"};
    }
    const bool data_only = settings.format == ImageOutput::iso || settings.format == ImageOutput::toast ||
                           settings.format == ImageOutput::cdr || settings.format == ImageOutput::dmg ||
                           settings.format == ImageOutput::dmg_raw;
    if (data_only && disc.audio_track_count() == static_cast<int>(disc.toc.tracks.size())) {
        return Error{ErrorCode::unsupported, std::string(image_output_name(settings.format)) +
                                                 " keeps only a data track, and the disc has none"};
    }
    const bool direct = settings.format == ImageOutput::bin_cue;
    const auto folder =
        settings.output.parent_path().empty() ? std::filesystem::path(".") : settings.output.parent_path();
    const auto work = folder / (".dub-read-" + path_to_utf8(settings.output.stem()));
    if (!direct) {
        if (!settings.rip.overwrite && std::filesystem::exists(settings.output)) {
            return Error{ErrorCode::conflict, path_to_utf8(settings.output) + " exists"};
        }
        std::error_code ec;
        std::filesystem::remove_all(work, ec);
        std::filesystem::create_directories(work, ec);
        if (ec) {
            return Error{ErrorCode::io, "Cannot make the folder " + path_to_utf8(work) + ": " + ec.message()};
        }
    }
    const auto clean = [&] {
        if (!direct) {
            std::error_code ignored;
            std::filesystem::remove_all(work, ignored);
        }
    };
    ImageSettings rip = settings.rip;
    rip.bin = direct ? with_extension(settings.output, ".bin") : work / "disc.bin";
    const f64 share = direct && !settings.checksums.any() ? 1.0 : kRipShare;
    auto ripped = rip_image(
        reader, disc, album, rip,
        [&](f64 f) {
            if (progress) {
                progress("Reading", f * share);
            }
        },
        cancel);
    if (!ripped.ok()) {
        clean();
        return ripped.error();
    }
    CdReadReport report;
    report.rip = std::move(ripped).value();
    if (direct) {
        report.files = {report.rip.cue, report.rip.bin};
        if (!report.rip.sub.empty()) {
            report.files.push_back(report.rip.sub);
        }
        if (!report.rip.cdt.empty()) {
            report.files.push_back(report.rip.cdt);
        }
        if (!report.rip.dpm.empty()) {
            report.files.push_back(report.rip.dpm);
        }
        if (settings.checksums.any()) {
            std::vector<FileDigests> digests;
            for (usize i = 0; i < report.files.size(); ++i) {
                auto d = digest_file(report.files[i], settings.checksums, {}, cancel);
                if (!d.ok()) {
                    return d.error();
                }
                digests.push_back(std::move(d).value());
                if (progress) {
                    progress("Checksums",
                             share + (1.0 - share) * static_cast<f64>(i + 1) / static_cast<f64>(report.files.size()));
                }
            }
            auto written = write_checksum_files(report.rip.cue, settings.checksums, digests, kGenerator);
            if (!written.ok()) {
                return written.error();
            }
            report.checksum_files = std::move(written).value();
        }
    } else {
        ImageConvertSettings convert;
        convert.input = report.rip.cue;
        convert.output = settings.output;
        convert.format = settings.format;
        convert.checksums = settings.checksums;
        convert.generator = kGenerator;
        convert.overwrite = settings.rip.overwrite;
        auto converted = ImageConvertJob(convert).run(JobControl(
            [&](std::string_view part, f64 f) {
                if (progress) {
                    progress(part, share + (1.0 - share) * f);
                }
            },
            cancel));
        if (!converted.ok()) {
            clean();
            return converted.error();
        }
        report.files = converted.value().files;
        report.checksum_files = converted.value().checksum_files;
        report.losses = converted.value().plan.losses;
        if (!report.rip.dpm.empty()) {
            // An MDS file keeps the DPM data; another container gets the DPM file next to it.
            if (settings.format == ImageOutput::alcohol) {
                report.rip.dpm = settings.output;
            } else {
                const auto dpm = formats::dpm_file_for(settings.output);
                std::error_code ec;
                std::filesystem::copy_file(report.rip.dpm, dpm, std::filesystem::copy_options::overwrite_existing, ec);
                report.rip.dpm = ec ? std::filesystem::path{} : dpm;
                if (ec) {
                    report.rip.dpm_problem = "Cannot write the DPM file: " + ec.message();
                } else {
                    report.files.push_back(dpm);
                }
            }
        }
        clean();
        report.rip.bin.clear();
        report.rip.cue.clear();
        report.rip.sub.clear();
        report.rip.cdt.clear();
    }
    if (settings.write_log) {
        const auto& r = report.rip;
        std::vector<ReadLogFact> facts{{"Image", path_to_utf8(settings.output.filename())},
                                       {"Format", image_output_name(settings.format)},
                                       {"Disc", disc.kind()},
                                       {"Sessions", std::to_string(r.sessions.size())},
                                       {"Sectors", std::to_string(r.sectors)},
                                       {"Equal reads", std::to_string(settings.rip.min_equal_reads)},
                                       {"Most reads", std::to_string(settings.rip.max_reads)},
                                       {"Extra reads", std::to_string(r.extra_reads)},
                                       {"Sub-channel", r.no_subchannel          ? "not given by the drive"
                                                       : settings.rip.write_sub ? "read"
                                                                                : "not read"}};
        if (r.read_offset != 0) {
            facts.push_back({"Read offset", std::to_string(r.read_offset) + " samples"});
        }
        if (settings.rip.measure_dpm) {
            facts.push_back({"Sector angles (DPM)",
                             !r.dpm.empty() ? "measured, passes agree within " +
                                                  std::to_string(static_cast<int>(std::lround(r.dpm_spread * 360.0))) +
                                                  " degrees on average"
                                            : "not measured: " + r.dpm_problem});
        }
        for (const auto& loss : report.losses) {
            facts.push_back({"Not kept", loss});
        }
        const auto log = with_extension(settings.output, ".log");
        if (auto written = write_text(log, read_log_text("DeckCast Dub read log", facts, r.unreadable, r.suspicious));
            !written.ok()) {
            return written.error();
        }
        report.log = log;
    }
    return report;
}

}  // namespace dc::dub
