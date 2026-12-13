// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/cd_copy.hpp"

#include "deckcast/dub/karaoke.hpp"
#include "deckcast/dub/time_format.hpp"

#include <algorithm>
#include <fstream>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// The name of the BIN file of the image.
constexpr const char* kBinName = "copy.bin";

/// The name of the CUE sheet of the image.
constexpr const char* kCueName = "copy.cue";

/// The name of the R-W data of the image.
constexpr const char* kCdgName = "copy.cdg";

/// The space that the image keeps free in the folder, for the CUE sheet and the file system.
constexpr u64 kSpareBytes = 16U * 1024U * 1024U;

/// Tells if cancel is set.
bool cancelled(const std::atomic<bool>* cancel) {
    return cancel != nullptr && cancel->load();
}

/// Gives the text of a CD-TEXT entry of the first block, or an empty text.
const cd::CdTextEntry* text_entry(const cd::DiscLayout& layout, std::optional<usize> track) {
    if (!layout.cd_text || layout.cd_text->blocks.empty()) {
        return nullptr;
    }
    const auto& block = layout.cd_text->blocks.front();
    if (!track) {
        return &block.album;
    }
    return *track < block.tracks.size() ? &block.tracks[*track] : nullptr;
}

/// Removes the image files, and ignores errors.
void remove_image(const CopyImage& image) {
    std::error_code ec;
    std::filesystem::remove(image.bin, ec);
    std::filesystem::remove(image.cue, ec);
    if (!image.cdg.empty()) {
        std::filesystem::remove(image.cdg, ec);
        std::filesystem::remove(midi_file_for(image.cdg), ec);
    }
}

/// Gives the R-W data of an open image file as a subcode source for the writer.
cd::BurnSource image_subcode(std::ifstream& in) {
    return [&in](std::span<u8> out) -> Result<void> {
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (in.gcount() != static_cast<std::streamsize>(out.size())) {
            return fail(ErrorCode::io, "The R-W data of the image is shorter than the disc");
        }
        return {};
    };
}

/// Gives the audio of an open image file as a source for the writer or the verification.
cd::BurnSource image_stream(std::ifstream& in) {
    return [&in](std::span<u8> out) -> Result<void> {
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (in.gcount() != static_cast<std::streamsize>(out.size())) {
            return fail(ErrorCode::io, "The image file is shorter than the disc");
        }
        return {};
    };
}

}  // namespace

/// Compares the free space of the folder with the bytes and the spare bytes.
Result<void> check_temp_space(const std::filesystem::path& folder, u64 bytes) {
    std::error_code ec;
    if (!std::filesystem::is_directory(folder, ec)) {
        return fail(ErrorCode::not_found, "The temporary folder " + folder.string() + " does not exist");
    }
    const auto space = std::filesystem::space(folder, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot read the free space of " + folder.string());
    }
    if (space.available < bytes + kSpareBytes) {
        return fail(ErrorCode::conflict, "The temporary folder has " + format_size(space.available) +
                                             " free, and the image of the disc needs " + format_size(bytes));
    }
    return {};
}

/// Puts each track with its indexes in one BINARY file, from LBA 0.
formats::CueSheet copy_cue_sheet(const cd::DiscLayout& layout, const std::string& bin_name) {
    formats::CueSheet sheet;
    sheet.catalog = layout.mcn;
    if (const auto* album = text_entry(layout, std::nullopt)) {
        sheet.title = album->title;
        sheet.performer = album->performer;
        sheet.songwriter = album->songwriter;
    }
    formats::CueFile file;
    file.path = bin_name;
    file.type = "BINARY";
    const auto starts = cd::layout_track_starts(layout);
    for (usize t = 0; t < layout.tracks.size(); ++t) {
        const auto& track = layout.tracks[t];
        formats::CueTrack cue;
        cue.number = static_cast<int>(t + 1);
        cue.isrc = track.isrc;
        if (track.copy_permitted) {
            cue.flags.emplace_back("DCP");
        }
        if (track.pre_emphasis) {
            cue.flags.emplace_back("PRE");
        }
        if (const auto* text = text_entry(layout, t)) {
            cue.title = text->title;
            cue.performer = text->performer;
            cue.songwriter = text->songwriter;
        }
        const auto start = static_cast<u32>(starts[t]);
        if (track.pregap > 0) {
            cue.indexes.push_back(formats::CueIndex{0, start - static_cast<u32>(track.pregap), std::nullopt});
        }
        cue.indexes.push_back(formats::CueIndex{1, start, std::nullopt});
        int number = 2;
        for (const s32 index : track.indexes) {
            cue.indexes.push_back(formats::CueIndex{number++, start + static_cast<u32>(index), std::nullopt});
        }
        file.tracks.push_back(std::move(cue));
    }
    sheet.files.push_back(std::move(file));
    return sheet;
}

/// Scans the layout, checks the space, and reads the audio stream into the BIN file.
Result<CopyImage> read_copy_image(const CopySource& source, const CopySettings& settings,
                                  const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    if (source.reader == nullptr || !source.q) {
        return fail(ErrorCode::invalid_argument, "The copy needs a reader and the Q sub-channel of the disc");
    }
    const auto part = [&](f64 from, f64 to) -> cd::CopyProgress {
        return [&progress, cancel, from, to](f64 p) {
            if (progress) {
                progress(from + p * (to - from));
            }
            return !cancelled(cancel);
        };
    };
    CopyImage image;
    auto layout = cd::scan_layout(source.toc, source.q, settings.scan, part(0.0, 0.1));
    if (!layout.ok()) {
        return layout.error().code == ErrorCode::conflict ? fail(ErrorCode::conflict, "The copy was cancelled")
                                                          : Result<CopyImage>(layout.error());
    }
    image.layout = std::move(layout.value());
    if (settings.cd_text && source.cd_text && !source.cd_text->blocks.empty()) {
        // CD-TEXT that does not fit the layout is left out.
        image.layout.cd_text = source.cd_text;
        if (!cd::validate_layout(image.layout).ok()) {
            image.layout.cd_text.reset();
        }
    }
    if (auto valid = cd::validate_layout(image.layout); !valid.ok()) {
        return valid.error();
    }
    std::optional<CdgFormat> cdg;
    if (settings.cdg && source.raw != nullptr) {
        cdg = detect_cdg(*source.raw, source.toc);
        if (cdg && !cdg->graphics()) {
            cdg.reset();
        }
    }
    const s32 sectors = cd::layout_sectors(image.layout);
    const u64 bytes = static_cast<u64>(sectors) * (cd::sector_bytes + (cdg ? cd::subcode_bytes : 0));
    if (auto space = check_temp_space(settings.temp_dir, bytes); !space.ok()) {
        return space.error();
    }

    image.bin = settings.temp_dir / kBinName;
    image.cue = settings.temp_dir / kCueName;
    {
        std::ofstream out(image.bin, std::ios::binary | std::ios::trunc);
        if (!out) {
            return fail(ErrorCode::io, "Cannot write the image file " + image.bin.string());
        }
        auto rip = cd::rip_disc(
            *source.reader, source.toc, settings.rip,
            [&out](std::span<const u8> data) -> Result<void> {
                out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
                return out ? Result<void>{} : fail(ErrorCode::io, "Cannot write the image file");
            },
            part(0.1, cdg ? 0.8 : 1.0));
        if (!rip.ok()) {
            out.close();
            remove_image(image);
            return rip.error().code == ErrorCode::conflict && cancelled(cancel)
                       ? fail(ErrorCode::conflict, "The copy was cancelled")
                       : Result<CopyImage>(rip.error());
        }
        image.rip = std::move(rip.value());
        out.close();
        if (!out) {
            remove_image(image);
            return fail(ErrorCode::io, "Cannot write the image file " + image.bin.string());
        }
    }
    if (cdg) {
        // One track file for the whole disc, from LBA 0, in the order of the audio stream.
        image.cdg = settings.temp_dir / kCdgName;
        const TrackFile whole{0, 1, 0, sectors, 0, 0};
        const std::filesystem::path outputs[] = {image.cdg};
        CdgSettings with;
        with.overwrite = true;
        auto ripped = rip_cdg(
            *source.raw, source.toc, *cdg, std::span<const TrackFile>(&whole, 1), outputs, with,
            [&progress](usize, f64 p) {
                if (progress) {
                    progress(0.8 + 0.2 * p);
                }
            },
            cancel);
        if (!ripped.ok()) {
            remove_image(image);
            return ripped.error().code == ErrorCode::conflict && cancelled(cancel)
                       ? fail(ErrorCode::conflict, "The copy was cancelled")
                       : Result<CopyImage>(ripped.error());
        }
        image.layout.rw_subcode = true;
    }
    image.cue_sheet = copy_cue_sheet(image.layout, kBinName);
    if (auto written = formats::write_cue(image.cue, image.cue_sheet); !written.ok()) {
        remove_image(image);
        return written.error();
    }
    return image;
}

/// Writes the image once for each copy, and asks for each disc that the drive does not have yet.
Result<CopyReport> write_copies(cd::Drive& target, CopyImage image, const CopySettings& settings, bool ask_first,
                                const std::function<void(f64)>& progress, const NextDisc& next_disc,
                                const std::atomic<bool>* cancel) {
    if (settings.copies < 1 || settings.copies > 99) {
        return fail(ErrorCode::invalid_argument, "The number of copies must be from 1 to 99");
    }
    if (settings.write_offset < -cd::max_write_offset || settings.write_offset > cd::max_write_offset) {
        return fail(ErrorCode::invalid_argument, "The write offset must be from -5880 to 5880 samples");
    }
    CopyReport report;
    cd::BurnOptions options;
    options.write_kbps = settings.write_kbps;
    options.test_write = settings.test_write;
    options.write_offset = settings.write_offset;
    const f64 share = 1.0 / static_cast<f64>(settings.copies);
    const bool verify = settings.verify && !settings.test_write;
    const f64 write_share = verify ? 0.5 * share : share;
    for (int copy = 1; copy <= settings.copies; ++copy) {
        if (copy > 1 || ask_first) {
            (void)target.eject(true);
            if (!next_disc || !next_disc(copy)) {
                report.stopped = true;
                break;
            }
        }
        if (cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The copy was cancelled");
        }
        std::ifstream in(image.bin, std::ios::binary);
        if (!in) {
            return fail(ErrorCode::io, "Cannot read the image file " + image.bin.string());
        }
        const f64 base = share * static_cast<f64>(copy - 1);
        const cd::BurnProgress on_write = [&](f64 p) {
            if (progress) {
                progress(base + write_share * p);
            }
            return !cancelled(cancel);
        };
        Result<void> written;
        if (!image.cdg.empty()) {
            std::ifstream rw(image.cdg, std::ios::binary);
            if (!rw) {
                return fail(ErrorCode::io, "Cannot read the image file " + image.cdg.string());
            }
            written = cd::write_disc(target, image.layout, image_stream(in), image_subcode(rw), options, on_write);
        } else {
            written = cd::write_disc(target, image.layout, image_stream(in), options, on_write);
        }
        if (!written.ok()) {
            return written.error();
        }
        ++report.copies;
        if (verify) {
            std::ifstream again(image.bin, std::ios::binary);
            if (!again) {
                return fail(ErrorCode::io, "Cannot read the image file " + image.bin.string());
            }
            cd::DriveSectorReader reader(target, false);
            auto checked = verify_against(
                reader, image.layout, image_stream(again), settings.verify_with,
                [&](f64 p) {
                    if (progress) {
                        progress(base + write_share + write_share * p);
                    }
                },
                cancel);
            if (!checked.ok()) {
                return checked.error();
            }
            report.verified.push_back(std::move(checked.value()));
        }
    }
    if (progress) {
        progress(1.0);
    }
    report.image = std::move(image);
    return report;
}

/// Reads the TOC, the CD-TEXT and the audio of a drive to an image.
Result<CopyImage> read_drive_image(cd::Drive& drive, const CopySettings& settings,
                                   const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    if (auto ready = drive.ready(); !ready.ok()) {
        return ready.error();
    }
    auto toc = drive.read_best_toc();
    if (!toc.ok()) {
        return toc.error();
    }
    CopySource from;
    from.toc = std::move(toc.value());
    from.q = cd::drive_q_source(drive);
    cd::DriveSectorReader reader(drive, settings.rip.use_c2);
    from.reader = &reader;
    DriveRawReader raw(drive);
    from.raw = &raw;
    if (settings.cd_text) {
        if (auto text = drive.read_cd_text(); text.ok()) {
            from.cd_text = std::move(text.value());
        }
    }
    return read_copy_image(from, settings, progress, cancel);
}

/// Removes the files of an image.
void remove_copy_image(const CopyImage& image) noexcept {
    remove_image(image);
}

/// Reads the source drive to the image, writes the copies, and removes the image.
Result<CopyReport> copy_cd(cd::Drive& source, cd::Drive* target, const CopySettings& settings,
                           const std::function<void(f64)>& progress, const NextDisc& next_disc,
                           const std::atomic<bool>* cancel) {
    auto image = read_drive_image(
        source, settings,
        [&progress](f64 p) {
            if (progress) {
                progress(0.5 * p);
            }
        },
        cancel);
    if (!image.ok()) {
        return image.error();
    }
    const CopyImage kept = image.value();
    auto report = write_copies(
        target != nullptr ? *target : source, std::move(image.value()), settings, target == nullptr,
        [&progress](f64 p) {
            if (progress) {
                progress(0.5 + 0.5 * p);
            }
        },
        next_disc, cancel);
    if (!settings.keep_image) {
        remove_image(kept);
    }
    if (report.ok()) {
        report.value().kept = settings.keep_image;
    }
    return report;
}

}  // namespace dc::dub
