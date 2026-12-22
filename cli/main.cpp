// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// deckcast-dub-cli: rips an audio CD from the command line with the rip engine of Dub.
// It is for scripts, for servers without a window system, and for tests on real drives.

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/dub/accuraterip_db.hpp>
#include <deckcast/dub/album.hpp>
#include <deckcast/dub/cd_copy.hpp>
#include <deckcast/dub/cd_project.hpp>
#include <deckcast/dub/checksum_files.hpp>
#include <deckcast/dub/ctdb.hpp>
#include <deckcast/dub/cue_burn.hpp>
#include <deckcast/dub/dat_verify.hpp>
#include <deckcast/dub/data_build.hpp>
#include <deckcast/dub/data_session.hpp>
#include <deckcast/dub/disc.hpp>
#include <deckcast/dub/disc_image.hpp>
#include <deckcast/dub/disc_read.hpp>
#include <deckcast/dub/disk_maker.hpp>
#include <deckcast/dub/drive_image.hpp>
#include <deckcast/dub/drive_offset.hpp>
#include <deckcast/dub/drive_tools.hpp>
#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/dvd_encode.hpp>
#include <deckcast/dub/dvd_image.hpp>
#include <deckcast/dub/dvd_import.hpp>
#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dub/emu_samples.hpp>
#include <deckcast/dub/file_erase.hpp>
#include <deckcast/dub/file_list.hpp>
#include <deckcast/dub/file_manager_menus.hpp>
#include <deckcast/dub/floppy_batch.hpp>
#include <deckcast/dub/floppy_drive.hpp>
#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/dub/folder_scan.hpp>
#include <deckcast/dub/forensic_image.hpp>
#include <deckcast/dub/image_browse.hpp>
#include <deckcast/dub/image_burn.hpp>
#include <deckcast/dub/image_convert.hpp>
#include <deckcast/dub/media_state.hpp>
#include <deckcast/dub/partition_plan.hpp>
#include <deckcast/dub/partition_tools.hpp>
#include <deckcast/dub/photo_cd_copy.hpp>
#include <deckcast/dub/photo_cd_make.hpp>
#include <deckcast/dub/rip_catalog.hpp>
#include <deckcast/dub/rip_session.hpp>
#include <deckcast/dub/sacd_copy.hpp>
#include <deckcast/dub/time_format.hpp>
#include <deckcast/dub/usb_write.hpp>
#include <deckcast/dub/user_dirs.hpp>
#include <deckcast/dub/version.hpp>
#include <deckcast/dub/volume_change.hpp>
#include <deckcast/dvd/check.hpp>
#include <deckcast/dvd/navigation.hpp>
#include <deckcast/dvd/project_file.hpp>
#include <deckcast/dvd/script_text.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/file_drive.hpp>
#include <deckcast/fs/mount_block.hpp>
#include <deckcast/net/http.hpp>
#include <deckcast/net/musicbrainz.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "about_info.hpp"
#include "dsd_command.hpp"
#include "dvda_command.hpp"
#include "options.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

using dc::f64;
using dc::lower_extension;
using dc::s32;
using dc::s64;
using dc::u16;
using dc::usize;

namespace {

namespace dub = dc::dub;
namespace mastering = dc::mastering;

/// Set by Ctrl+C: the rip stops at the next block.
std::atomic<bool> g_cancel{false};

/// Asks the rip to stop.
extern "C" void on_interrupt(int /*signal*/) {
    g_cancel = true;
}

/// Reads the password of an image from standard input. A terminal does not show the typed characters. It gives an
/// empty string at the end of the input.
std::string ask_password(const std::filesystem::path& image) {
    std::fprintf(stderr, "Password of %s: ", dc::path_to_utf8(image.filename()).c_str());
    std::fflush(stderr);
#ifdef _WIN32
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    const bool console = GetConsoleMode(input, &mode) != 0;
    if (console) {
        SetConsoleMode(input, mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
    }
#else
    termios old{};
    const bool terminal = isatty(STDIN_FILENO) != 0 && tcgetattr(STDIN_FILENO, &old) == 0;
    if (terminal) {
        termios quiet = old;
        quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
    }
#endif
    std::string password;
    std::getline(std::cin, password);
#ifdef _WIN32
    if (console) {
        SetConsoleMode(input, mode);
    }
#else
    if (terminal) {
        tcsetattr(STDIN_FILENO, TCSANOW, &old);
    }
#endif
    std::fprintf(stderr, "\n");
    if (!password.empty() && password.back() == '\r') {
        password.pop_back();
    }
    return password;
}

/// Gives the password of an image: the given one, else the one that the user types when the image needs one.
std::string password_of(const std::filesystem::path& image, const std::string& given) {
    if (!given.empty() || !dc::fs::image_needs_password(image)) {
        return given;
    }
    return ask_password(image);
}

/// Writes a line to the standard error stream.
void note(const std::string& text) {
    std::fprintf(stderr, "%s\n", text.c_str());
}

/// Gives the drive of the options, or the first drive.
dc::Result<std::string> pick_drive(const dub::cli::Options& o) {
    if (!o.drive.empty()) {
        return o.drive;
    }
    const auto drives = dc::cd::list_cd_drives();
    if (drives.empty()) {
        return dc::fail(dc::ErrorCode::not_found, "No CD drive found");
    }
    return drives.front();
}

/// Writes the facts of the disc and the album data.
void print_info(const dub::DiscInfo& disc, const dub::AlbumMetadata& album,
                const std::vector<dc::net::ReleaseInfo>& releases) {
    std::printf("Drive: %s %s %s\n", disc.drive.vendor.c_str(), disc.drive.product.c_str(),
                disc.drive.revision.c_str());
    std::printf("Disc: %s (TOC disc type: %s)\n", disc.kind().c_str(), dc::cd::to_string(disc.toc.disc_type));
    if (disc.cdg) {
        std::printf("%s: %s, %s\n", disc.cdg->kind().c_str(),
                    disc.cdg->subchannel == dc::cd::SubchannelMode::raw ? "raw sub-channel" : "R-W data",
                    dc::cd::to_string(disc.cdg->layout));
    }
    if (disc.needs_image()) {
        std::printf("This disc needs a disc image rip (BIN, CUE and SUB).\n");
    }
    std::printf("MusicBrainz disc ID: %s\n", disc.musicbrainz_id.c_str());
    std::printf("AccurateRip disc: %s\n", disc.accuraterip.file_name().c_str());
    std::printf("freedb ID: %08x\n", static_cast<unsigned>(disc.freedb_id));
    if (!disc.mcn.empty()) {
        std::printf("Catalogue number: %s\n", disc.mcn.c_str());
    }
    std::printf("Gaps: %s\n", disc.gaps_scanned ? "found from the Q sub-channel" : disc.scan_note.c_str());
    std::printf("Album: %s - %s %s\n", album.artist.c_str(), album.title.c_str(), album.date.c_str());
    std::printf("CTDB TOC: %s\n", dc::cd::ctdb_toc(disc.toc).c_str());
    std::printf("\nTrack  Start      Length     Pregap     ISRC          Title\n");
    const auto audio = disc.toc.audio_tracks();
    for (usize k = 0; k < audio.size(); ++k) {
        const auto& t = disc.toc.tracks[audio[k]];
        const auto* meta = album.track(t.number);
        std::printf("%5d  %-9s  %-9s  %-9s  %-12s  %s\n", t.number, dub::format_sector_time(t.lba).c_str(),
                    dub::format_sector_time(disc.toc.track_sectors(audio[k])).c_str(),
                    dub::format_sector_time(k < disc.pregaps.size() ? disc.pregaps[k] : 0).c_str(),
                    k < disc.isrcs.size() && !disc.isrcs[k].empty() ? disc.isrcs[k].c_str() : "-",
                    meta != nullptr ? meta->title.c_str() : "");
    }
    if (!releases.empty()) {
        std::printf("\nMusicBrainz releases (use --release N):\n");
        for (usize i = 0; i < releases.size(); ++i) {
            const auto& r = releases[i];
            std::printf("%3zu. %s - %s (%s %s, %s) %.0f%%\n", i + 1, r.artist.c_str(), r.title.c_str(), r.date.c_str(),
                        r.country.c_str(), r.label.c_str(), r.score * 100.0);
        }
    }
}

/// Opens the shared DeckCast library, or a SQLite file that exists.
dc::Result<std::unique_ptr<dub::RipCatalog>> open_database(const std::string& database) {
    if (database == dub::cli::kSharedLibrary) {
        return dub::RipCatalog::open_shared();
    }
    dc::db::Config config;
    config.file = dc::path_from_utf8(database);
    config.create = false;
    auto connection = dc::db::Connection::open(config);
    if (!connection.ok()) {
        return connection.error();
    }
    auto catalog = dub::RipCatalog::open(std::move(connection).value());
    if (catalog.ok()) {
        catalog.value()->set_name(dc::path_to_utf8(config.file.filename()));
    }
    return catalog;
}

/// Adds the files of the rip to the library of the database and records the rip. Gives false when that failed.
bool add_to_library(const std::string& database, const dub::DiscInfo& disc, const dub::AlbumMetadata& album,
                    const dub::RipSettings& settings, const dub::RipReport& report, bool quiet) {
    auto catalog = open_database(database);
    if (!catalog.ok()) {
        note("Library: cannot open the database: " + catalog.error().message);
        return false;
    }
    auto added = catalog.value()->add_rip(dub::make_rip_record(disc, album, settings, report, 0));
    if (!added.ok()) {
        note("Library: " + added.error().message);
        return false;
    }
    for (const auto& n : added.value().notes) {
        note("Library: " + n);
    }
    if (!quiet) {
        note("Library: " + std::to_string(added.value().added) + " new, " + std::to_string(added.value().updated) +
             " updated, in " + catalog.value()->name());
    }
    return added.value().notes.empty();
}

/// Rips a disc image of the first session with re-reads. Gives the exit status.
int rip_disc_image(dc::cd::Drive& drive, const dub::DiscInfo& disc, const dub::AlbumMetadata& album,
                   const dub::cli::Options& o) {
    auto bin = dub::image_path(o.settings, album, disc);
    if (!bin.ok()) {
        note("deckcast-dub-cli: " + bin.error().message);
        return 1;
    }
    dub::ImageSettings image;
    image.bin = bin.value();
    image.write_sub = o.image_sub;
    image.read_offset = o.settings.rip.read_offset;
    image.min_equal_reads = o.settings.rip.min_reads;
    image.max_reads = o.settings.rip.max_reads;
    image.overwrite = o.settings.overwrite;
    dub::DriveRawReader reader(drive);
    std::function<void(f64)> progress;
    if (!o.quiet) {
        note("Ripping a disc image (" + disc.kind() + ") to " + bin.value().string());
        progress = [](f64 p) { std::fprintf(stderr, "\rImage: %3.0f%%", p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto report = dub::rip_image(reader, disc, album, image, progress, &g_cancel);
    if (!report.ok()) {
        note("\ndeckcast-dub-cli: " + report.error().message);
        return 1;
    }
    const auto& r = report.value();
    if (!o.quiet) {
        note("\rImage: " + std::to_string(r.sectors) + " sectors, " +
             (r.secure() ? std::string("secure")
                         : std::to_string(r.suspicious.size()) + " suspicious and " +
                               std::to_string(r.unreadable.size()) + " unreadable sectors"));
        if (r.sessions.size() > 1) {
            note("The image has " + std::to_string(r.sessions.size()) + " sessions.");
        }
        if (r.no_subchannel) {
            note("The drive does not give the sub-channel, so the image has no SUB file.");
        }
        if (r.read_offset != 0) {
            note("The audio has the read offset correction of " + std::to_string(r.read_offset) + " samples.");
        }
        if (!r.cdt.empty()) {
            note("The CD-TEXT of the disc is in " + r.cdt.string() + ".");
        }
    }
    std::printf("%s\n%s\n", r.bin.string().c_str(), r.cue.string().c_str());
    if (!r.sub.empty()) {
        std::printf("%s\n", r.sub.string().c_str());
    }
    return r.secure() ? 0 : 2;
}

/// Gives the read offset of the drive from the AccurateRip drive offset list (with its cache file),
/// or nothing when the drive is not in the list or there is no list.
std::optional<s32> listed_offset(dc::net::HttpClient& http, const dc::cd::DriveIdentity& drive, bool quiet) {
    auto list = dub::load_drive_offsets(&http, dub::drive_offsets_file());
    if (!list.ok()) {
        if (!quiet) {
            note("Drive offset list: " + list.error().message);
        }
        return std::nullopt;
    }
    return dub::drive_offset_of(list.value(), drive);
}

/// Writes a signed offset, for example "+30" or "-1164".
std::string signed_text(s32 value) {
    return (value > 0 ? "+" : "") + std::to_string(value);
}

/// Finds the read offset of the drive: the drive offset list, then the frame 450 search with the
/// disc in the drive. The votes of each disc go into a file, so that more discs give a decision.
int run_offset(dc::cd::Drive& drive, const dub::DiscInfo& disc, dc::net::HttpClient& http) {
    const auto name = dc::cd::accuraterip_drive_name(disc.drive);
    std::printf("Drive: %s\n", name.c_str());
    if (const auto listed = listed_offset(http, disc.drive, false)) {
        std::printf("Drive offset list: %s samples\n", signed_text(*listed).c_str());
    } else {
        std::printf("Drive offset list: the drive is not in the list\n");
    }
    if (disc.audio_track_count() == 0) {
        note("The disc has no audio track, so it cannot check the offset.");
        return 2;
    }
    auto accuraterip = dub::fetch_accuraterip(http, disc.accuraterip);
    if (!accuraterip.ok()) {
        note("AccurateRip: " + accuraterip.error().message);
        return 1;
    }
    if (!accuraterip.value().found) {
        std::printf("Key disc: AccurateRip does not have this disc. Use a disc that it has.\n");
        return 2;
    }
    dc::cd::DriveSectorReader reader(drive, false);
    auto votes = dub::detect_offset_with_disc(reader, disc.toc, accuraterip.value());
    if (!votes.ok()) {
        note("deckcast-dub-cli: " + votes.error().message);
        return 1;
    }
    if (votes.value().empty()) {
        std::printf("Key disc: no offset from %s to %s samples matches this disc\n",
                    signed_text(-dc::cd::offset_search_range).c_str(),
                    signed_text(dc::cd::offset_search_range).c_str());
    }
    for (const auto& v : votes.value()) {
        std::printf("Key disc: %s samples (%d tracks, confidence %d)\n", signed_text(v.offset).c_str(), v.tracks,
                    v.confidence);
    }
    auto all =
        dub::add_key_disc(dub::config_dir() / "offset-votes.txt", name, disc.accuraterip.file_name(), votes.value());
    if (!all.ok()) {
        note("deckcast-dub-cli: " + all.error().message);
        return 1;
    }
    const auto& d = all.value().decision;
    if (d.found) {
        std::printf("Read offset: %s samples (%d tracks on %d discs). Rip with --offset %d.\n",
                    signed_text(d.offset).c_str(), d.tracks, d.discs, d.offset);
        return 0;
    }
    std::printf("Read offset: not certain after %d discs. Run this command with another key disc.\n",
                all.value().discs);
    return 2;
}

/// Sends the CTDB submission of a rip, and writes the answer.
void submit_to_ctdb(dc::net::HttpClient& http, const dub::RipReport& report, bool quiet) {
    if (!report.ctdb_submission) {
        if (!quiet && !report.ctdb_submit_note.empty()) {
            note("CTDB submission: none, " + report.ctdb_submit_note);
        }
        return;
    }
    auto sent = dub::submit_ctdb(http, *report.ctdb_submission);
    if (!sent.ok()) {
        note("CTDB submission failed: " + sent.error().message);
        return;
    }
    if (!quiet) {
        const auto& r = sent.value().result;
        note("CTDB submission: " + r.status +
             (r.message.empty() || r.message == r.status ? "" : " (" + r.message + ")"));
    }
}

/// Writes the log of the verification of a disc. A disc number of 0 writes no number.
void print_verify(const dub::DiscVerify& result, int disc) {
    for (const auto& line : dub::verify_log(result)) {
        note(disc > 0 ? "Disc " + std::to_string(disc) + ": " + line : line);
    }
}

/// Writes the logs of the verifications of the discs of a job, and tells if all discs are the same as
/// the image.
bool print_verifies(const std::vector<dub::DiscVerify>& results) {
    bool all_ok = true;
    for (usize i = 0; i < results.size(); ++i) {
        print_verify(results[i], results.size() > 1 ? static_cast<int>(i) + 1 : 0);
        all_ok = all_ok && results[i].ok();
    }
    return all_ok;
}

/// Asks for the disc of a copy on the terminal: a blank disc, after the read of the original in the same
/// drive. End of input stops the copies.
bool ask_copy_disc(int copy) {
    std::fprintf(stderr, "\nPut a blank disc in the drive for copy %d and press Enter (Ctrl+D stops): ", copy);
    std::array<char, 64> line{};
    return std::fgets(line.data(), static_cast<int>(line.size()), stdin) != nullptr && !g_cancel.load();
}

/// Copies the audio CD in the drive: reads it to an image, then writes the copies with the same drive
/// or with the target drive.
int run_copy(dc::cd::Drive& drive, const dub::cli::Options& o) {
    std::optional<dc::cd::Drive> target;
    if (!o.copy_target.empty()) {
        auto opened = dc::cd::Drive::open(o.copy_target);
        if (!opened.ok()) {
            note("deckcast-dub-cli: " + o.copy_target + ": " + opened.error().message);
            return 1;
        }
        target.emplace(std::move(opened.value()));
    }
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 p) { std::fprintf(stderr, "\r%s: %3.0f%%", p < 0.5 ? "Reading" : "Writing", p * 100.0); };
        note("Reading the disc to " + dc::path_to_utf8(o.copy.temp_dir / "copy.bin") + "...");
    }
    std::signal(SIGINT, on_interrupt);
    auto report = dub::copy_cd(drive, target ? &*target : nullptr, o.copy, progress, ask_copy_disc, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    const auto& r = report.value();
    usize suspicious = 0;
    for (const auto& t : r.image.rip.tracks) {
        suspicious += t.suspicious.size();
    }
    if (suspicious > 0) {
        note("The read has " + std::to_string(suspicious) +
             " suspicious sectors: the copies can have clicks where the original is damaged");
    }
    if (r.kept) {
        note("The image is in " + dc::path_to_utf8(r.image.cue));
    }
    note(std::string(o.copy.test_write ? "Simulated " : "Wrote ") + std::to_string(r.copies) + " of " +
         std::to_string(o.copy.copies) + " disc(s): " + std::to_string(r.image.layout.tracks.size()) + " tracks, " +
         dub::format_sector_time(dc::cd::layout_sectors(r.image.layout)) + (r.image.layout.cd_text ? ", CD-TEXT" : ""));
    const bool verified = print_verifies(r.verified);
    return r.stopped || suspicious > 0 || !verified ? 2 : 0;
}

/// Reads the disc, gets the album data and the AccurateRip data, and rips or writes the facts.
int run(const dub::cli::Options& options) {
    auto o = options;
    auto device = pick_drive(o);
    if (!device.ok()) {
        note("deckcast-dub-cli: " + device.error().message);
        return 1;
    }
    auto opened = dc::cd::Drive::open(device.value());
    if (!opened.ok()) {
        note("deckcast-dub-cli: " + device.value() + ": " + opened.error().message);
        return 1;
    }
    auto& drive = opened.value();
    if (o.read_speed) {
        if (auto ok = drive.set_speed(static_cast<u16>(*o.read_speed)); !ok.ok()) {
            note("The drive kept its own speed: " + ok.error().message);
        }
    }
    if (!o.quiet) {
        note("Reading the disc in " + device.value() + "...");
    }
    auto disc = dub::read_disc(drive);
    if (!disc.ok()) {
        note("deckcast-dub-cli: " + disc.error().message);
        return 1;
    }

    dc::net::CurlClientOptions http_options;
    http_options.user_agent = std::string(dub::user_agent());
    auto http = dc::net::make_curl_client(http_options);
    if (o.command == dub::cli::Command::offset) {
        return run_offset(drive, disc.value(), *http);
    }
    if ((o.command == dub::cli::Command::rip || o.command == dub::cli::Command::copy) && !o.offset_given &&
        o.offset_list) {
        if (const auto listed = listed_offset(*http, disc.value().drive, o.quiet)) {
            o.settings.rip.read_offset = *listed;
            if (!o.quiet) {
                note("Read offset: " + signed_text(*listed) + " samples, from the drive offset list");
            }
        } else if (!o.quiet) {
            note("Read offset: the drive is not in the drive offset list. Run the offset command, then use --offset.");
        }
    }
    if (o.command == dub::cli::Command::copy) {
        o.copy.rip.read_offset = o.settings.rip.read_offset;
        if (!o.verify_offset_given && o.copy_target.empty()) {
            o.copy.verify_with.read_offset = o.settings.rip.read_offset;
        }
        return run_copy(drive, o);
    }
    std::vector<dc::net::ReleaseInfo> releases;
    const bool has_audio = disc.value().audio_track_count() > 0;
    if (o.musicbrainz && has_audio) {
        dc::net::MusicBrainzOptions mb_options;
        mb_options.user_agent = http_options.user_agent;
        dc::net::MusicBrainzClient mb(*http, mb_options);
        auto found = mb.lookup_disc(dub::to_disc_toc(disc.value().toc));
        if (found.ok()) {
            releases = std::move(found).value();
        } else if (!o.quiet) {
            note("MusicBrainz: " + found.error().message);
        }
    }
    const auto album = dub::choose_album(disc.value(), releases, releases.empty() ? -1 : o.release);
    if (o.command == dub::cli::Command::info) {
        print_info(disc.value(), album, releases);
        return 0;
    }

    if (o.image || disc.value().needs_image()) {
        return rip_disc_image(drive, disc.value(), album, o);
    }

    std::optional<dub::AccurateRipData> accuraterip;
    if (o.accuraterip) {
        auto data = dub::fetch_accuraterip(*http, disc.value().accuraterip);
        if (data.ok()) {
            accuraterip = std::move(data).value();
            if (!o.quiet) {
                note(accuraterip->found ? "AccurateRip: the disc is in the database"
                                        : "AccurateRip: the disc is not in the database");
            }
        } else if (!o.quiet) {
            note("AccurateRip: " + data.error().message);
        }
    }

    std::optional<dc::cd::CtdbData> ctdb;
    if (o.ctdb) {
        auto data = dub::fetch_ctdb(*http, disc.value().toc);
        if (data.ok()) {
            ctdb = std::move(data).value();
            if (!o.quiet) {
                note(ctdb->found
                         ? "CTDB: the disc is in the database (" + std::to_string(ctdb->entries.size()) + " entries)"
                         : "CTDB: the disc is not in the database");
            }
        } else if (!o.quiet) {
            note("CTDB: " + data.error().message);
        }
    }

    auto settings = o.settings;
    if (o.ctdb_repair) {
        settings.ctdb_parity = [&http](const dc::cd::CtdbEntry& entry, int npar) {
            return dub::fetch_ctdb_parity(*http, entry, npar);
        };
    }
    if (o.ctdb_submit) {
        settings.ctdb_submit = true;
        settings.ctdb_user_id = dub::ctdb_user_id(dub::config_dir() / "ctdb-user-id");
    }
    const bool c2 = settings.rip.use_c2 && dub::drive_has_c2(drive, disc.value().toc.tracks.front().lba);
    if (settings.rip.use_c2 && !c2 && !o.quiet) {
        note("The drive gives no C2 error pointers. The rip uses repeated reads only.");
    }
    dc::cd::DriveSectorReader reader(drive, c2);

    std::mutex print_mutex;
    dub::RipEvents events;
    if (!o.quiet) {
        events.on_rip_progress = [&](int track, f64 p) {
            const std::lock_guard lock(print_mutex);
            std::fprintf(stderr, "\rTrack %2d: %3.0f%%", track, p * 100.0);
        };
        events.on_track_ripped = [&](const dub::TrackResult& t) {
            const std::lock_guard lock(print_mutex);
            std::string state = t.secure() ? "secure" : std::to_string(t.rip.suspicious.size()) + " suspicious sectors";
            if (t.accurate) {
                state += t.accurate->accurate()
                             ? ", accurate (confidence " +
                                   std::to_string(std::max(t.accurate->confidence_v1, t.accurate->confidence_v2)) + ")"
                             : ", not accurate";
            }
            std::array<char, 16> crc{};
            std::snprintf(crc.data(), crc.size(), "%08X", static_cast<unsigned>(t.file_crc32));
            if (t.hdcd) {
                state += ", HDCD";
            }
            std::fprintf(stderr, "\rTrack %2d: CRC %s, %s\n", t.number, crc.data(), state.c_str());
        };
    }
    std::signal(SIGINT, on_interrupt);
    auto report = dub::rip_album(reader, disc.value(), album, settings, accuraterip, events, &g_cancel, ctdb);
    if (!report.ok()) {
        note("\ndeckcast-dub-cli: " + report.error().message);
        return 1;
    }
    if (report.value().ctdb_found && !o.quiet) {
        for (const auto& t : report.value().tracks) {
            if (t.ctdb && t.ctdb->checked) {
                note("Track " + std::to_string(t.number) + ": CTDB " +
                     (t.ctdb->accurate() ? "accurate (confidence " + std::to_string(t.ctdb->confidence) + ")"
                                         : std::string("not accurate")));
            }
        }
    }
    if (report.value().ctdb_repair && !o.quiet) {
        const auto& r = *report.value().ctdb_repair;
        note(r.repaired ? "CTDB repair: " + std::to_string(r.words) + " words in " + std::to_string(r.sectors.size()) +
                              " sectors repaired"
                        : "CTDB repair: not done, " + r.error);
    }
    if (o.ctdb_submit) {
        submit_to_ctdb(*http, report.value(), o.quiet);
    }
    bool cdg_ok = true;
    if (disc.value().cdg && settings.write_cdg) {
        dub::DriveRawReader raw(drive);
        std::function<void(int, f64)> cdg_progress;
        if (!o.quiet) {
            cdg_progress = [](int track, f64 p) {
                std::fprintf(stderr, "\rSub-channel track %2d: %3.0f%%", track, p * 100.0);
            };
        }
        auto cdg = dub::rip_cdg_files(raw, disc.value(), report.value(), settings, cdg_progress, &g_cancel);
        if (!cdg.ok()) {
            note("\n" + disc.value().cdg->kind() + ": " + cdg.error().message);
            cdg_ok = false;
        } else {
            for (const auto& t : cdg.value().tracks) {
                if (!t.file.empty()) {
                    std::printf("%s\n", t.file.string().c_str());
                }
                if (!t.midi_file.empty()) {
                    std::printf("%s\n", t.midi_file.string().c_str());
                }
            }
            if (cdg.value().dropped() > 0) {
                note("\n" + disc.value().cdg->kind() + ": " + std::to_string(cdg.value().dropped()) +
                     " sub-channel packs could not be read");
                cdg_ok = false;
            }
        }
    }
    for (const auto& t : report.value().tracks) {
        std::printf("%s\n", t.output.string().c_str());
        if (!t.encode_error.empty()) {
            note("Track " + std::to_string(t.number) + ": " + t.encode_error);
        }
        if (!t.hdcd_output.empty()) {
            std::printf("%s\n", t.hdcd_output.string().c_str());
        }
        if (!t.hdcd_error.empty()) {
            note("Track " + std::to_string(t.number) + ": HDCD decode failed, " + t.hdcd_error);
        }
    }
    if (!report.value().log.empty()) {
        std::printf("%s\n", report.value().log.string().c_str());
    }
    bool library_ok = true;
    if (o.database) {
        library_ok = add_to_library(*o.database, disc.value(), album, settings, report.value(), o.quiet);
    }
    return report.value().ok() && library_ok && cdg_ok ? 0 : 2;
}

}  // namespace

/// Copies the tracks of an SACD image, with the progress of each track, and writes each output file.
int run_sacd(const dub::cli::Options& o) {
    std::function<void(int, f64)> progress;
    if (!o.quiet) {
        progress = [](int track, f64 p) { std::fprintf(stderr, "\rTrack %2d: %3.0f%%", track, p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto report = dub::copy_sacd_file(o.sacd_image, o.sacd, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    const auto& r = report.value();
    if (!o.quiet) {
        const auto& area = r.multichannel ? *r.disc.multichannel : *r.disc.stereo;
        note(std::string(r.multichannel ? "Multi-channel" : "Stereo") + " area, " + std::to_string(area.channels) +
             " channels, " + (r.dst ? "DST" : "plain DSD") + ", " + std::to_string(r.tracks.size()) + " tracks");
    }
    bool missing = false;
    for (const auto& t : r.tracks) {
        std::printf("%s\n", t.output.string().c_str());
        if (t.missing_frames > 0) {
            note("Track " + std::to_string(t.number) + ": " + std::to_string(t.missing_frames) +
                 " frames are not in the image");
            missing = true;
        }
        if (t.bad_frames > 0) {
            note("Track " + std::to_string(t.number) + ": " + std::to_string(t.bad_frames) +
                 " DST frames did not decode (silence in their place)");
            missing = true;
        }
    }
    return missing ? 2 : 0;
}

/// Lists the folders of pictures, makes the Photo CD disc image, and writes the BIN and CUE files.
int run_photo_cd_make(const dub::cli::Options& o) {
    dub::PhotoCdMakeSettings settings = o.photo_cd_make;
    for (const auto& source : o.photo_cd_sources) {
        std::error_code ec;
        if (std::filesystem::is_directory(source, ec)) {
            auto files = dub::list_photo_cd_sources(source);
            if (!files.ok()) {
                note("deckcast-dub-cli: " + files.error().message);
                return 1;
            }
            settings.pictures.insert(settings.pictures.end(), files.value().begin(), files.value().end());
        } else {
            settings.pictures.push_back(source);
        }
    }
    std::function<void(int, f64)> progress;
    if (!o.quiet) {
        progress = [](int picture, f64 p) {
            if (picture > 0) {
                std::fprintf(stderr, "\rPicture %4d: %3.0f%%", picture, p * 100.0);
            } else {
                std::fprintf(stderr, "\rDisc image:   %3.0f%%", p * 100.0);
            }
        };
    }
    std::signal(SIGINT, on_interrupt);
    auto report = dub::make_photo_cd(settings, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    std::printf("%s\n%s\n", report.value().bin.string().c_str(), report.value().cue.string().c_str());
    if (!o.quiet) {
        note("Photo CD " + report.value().serial + ", " + std::to_string(report.value().pictures) + " pictures, " +
             std::to_string(report.value().sectors) + " sectors" +
             (report.value().cdi_viewer ? ", with the CD-i viewer" : ""));
    }
    return 0;
}

/// Copies the pictures of a Photo CD image, or converts one Image Pac file, and writes each output file.
int run_photo_cd(const dub::cli::Options& o) {
    std::string extension = lower_extension(o.photo_cd_input);
    std::vector<dub::PhotoCdPictureResult> pictures;
    if (extension == ".pcd") {
        dub::PhotoCdPicture one;
        one.name = o.photo_cd_input.filename().string();
        const auto out = o.photo_cd.output_dir / dub::picture_file_name(one, o.photo_cd.format);
        auto result = dub::convert_image_pac(o.photo_cd_input, out, o.photo_cd);
        if (!result.ok()) {
            note("deckcast-dub-cli: " + result.error().message);
            return 1;
        }
        pictures.push_back(std::move(result).value());
    } else {
        std::function<void(int, f64)> progress;
        if (!o.quiet) {
            progress = [](int picture, f64 p) { std::fprintf(stderr, "\rPicture %3d: %3.0f%%", picture, p * 100.0); };
        }
        std::signal(SIGINT, on_interrupt);
        auto report = dub::copy_photo_cd_file(o.photo_cd_input, o.photo_cd, progress, &g_cancel);
        if (!o.quiet) {
            std::fprintf(stderr, "\n");
        }
        if (!report.ok()) {
            note("deckcast-dub-cli: " + report.error().message);
            return 1;
        }
        if (!o.quiet && report.value().disc.info) {
            note("Photo CD " + report.value().disc.info->serial + ", " +
                 std::to_string(report.value().disc.pictures.size()) + " pictures");
        }
        pictures = std::move(report.value().pictures);
    }
    bool damaged = false;
    for (const auto& p : pictures) {
        std::printf("%s\n", p.output.string().c_str());
        if (!o.quiet) {
            note("Picture " + std::to_string(p.number) + ": " + dc::fs::to_string(p.level) + ", " +
                 std::to_string(p.width) + " x " + std::to_string(p.height));
        }
        if (p.bad_rows > 0) {
            note("Picture " + std::to_string(p.number) + ": " + std::to_string(p.bad_rows) +
                 " rows did not decode (the lower resolution is in their place)");
            damaged = true;
        }
    }
    return damaged ? 2 : 0;
}

/// Opens a CD mastering project (a project file, a CUE sheet or audio files), shows its track list and
/// the disc check, then exports and saves it as the options ask.
int run_cd_project(const dub::cli::Options& o) {
    const auto& c = o.cd_project;
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 p) { std::fprintf(stderr, "\rLoading: %3.0f%%", p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    dub::CdProject project;
    dc::Result<void> loaded;
    if (c.inputs.size() == 1 && lower_extension(c.inputs[0]) == dub::kCdProjectExtension) {
        auto opened = dub::CdProject::open(c.inputs[0], progress, &g_cancel);
        if (opened.ok()) {
            project = std::move(opened).value();
        } else {
            loaded = opened.error();
        }
    } else {
        auto disc = project.timeline().disc();
        if (c.pause_s) {
            disc.default_pause = static_cast<s64>(*c.pause_s * 75.0 + 0.5);
        }
        if (auto r = project.timeline().set_disc(disc); !r.ok()) {
            loaded = r.error();
        } else if (c.inputs.size() == 1 && lower_extension(c.inputs[0]) == ".cue") {
            loaded = project.import_cue(c.inputs[0], progress, &g_cancel);
        } else {
            loaded = project.append_files(c.inputs, progress, &g_cancel);
        }
    }
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!loaded.ok()) {
        note("deckcast-dub-cli: " + loaded.error().message);
        return 1;
    }
    if (c.cd_minutes) {
        auto disc = project.timeline().disc();
        disc.cd_minutes = *c.cd_minutes;
        (void)project.timeline().set_disc(disc);
    }
    std::printf("%s", dub::format_track_list(project, c.time_format).c_str());
    std::printf("%s\n", project.time_remaining_text().c_str());
    bool errors = false;
    for (const auto& issue : mastering::check_disc(project.timeline().state())) {
        const bool error = issue.level == mastering::DiscIssueLevel::error;
        errors = errors || error;
        note(std::string(error ? "Error: " : "Warning: ") + issue.message);
    }
    if (c.save) {
        if (auto r = project.save(*c.save); !r.ok()) {
            note("deckcast-dub-cli: " + r.error().message);
            return 1;
        }
        std::printf("%s\n", c.save->string().c_str());
    }
    if (!c.ddp_dir && !c.wav_dir) {
        return errors ? 2 : 0;
    }
    if (errors) {
        note("deckcast-dub-cli: the disc has errors, so it was not exported");
        return 2;
    }
    mastering::DiscExportOptions options;
    options.check_clips = c.check_clips;
    if (c.master_lufs) {
        mastering::MasteringSettings m;
        m.target_lufs = *c.master_lufs;
        m.cd_encoding = c.hdcd ? mastering::CdEncoding::hdcd : mastering::CdEncoding::dither;
        options.audio.master = m;
    }
    std::function<bool(f64)> export_progress = [&o](f64 p) {
        if (!o.quiet) {
            std::fprintf(stderr, "\rExporting: %3.0f%%", p * 100.0);
        }
        return !g_cancel.load();
    };
    /// Prints the result of one export.
    const auto finish = [&](const dc::Result<mastering::DiscExportReport>& r) {
        if (!o.quiet) {
            std::fprintf(stderr, "\n");
        }
        if (!r.ok()) {
            note("deckcast-dub-cli: " + r.error().message);
            return false;
        }
        for (const auto& f : r.value().files) {
            std::printf("%s\n", f.string().c_str());
        }
        if (r.value().mastering) {
            const auto& m = *r.value().mastering;
            std::array<char, 160> line{};
            std::snprintf(line.data(), line.size(), "Loudness %.1f LUFS, true peak %.1f dBTP, gain %+.1f dB",
                          m.output_lufs, m.output_true_peak_db, m.gain_db);
            note(line.data());
            if (m.hdcd) {
                note(dub::hdcd_check_summary(m));
            }
        }
        return true;
    };
    bool ok = true;
    if (c.ddp_dir) {
        ok = finish(project.export_ddp(*c.ddp_dir, options, export_progress)) && ok;
    }
    if (c.wav_dir && ok) {
        ok = finish(project.export_wav_cue(*c.wav_dir, c.wav_name, options, export_progress)) && ok;
    }
    return ok ? 0 : 1;
}

/// Masters the audio files to a CD master and writes the files, the loudness and the HDCD check.
int run_master(const dub::cli::Options& o) {
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 p) { std::fprintf(stderr, "\rMastering: %3.0f%%", p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto report = dub::master_cd(o.master, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    const auto& r = report.value();
    for (const auto& t : r.tracks) {
        std::printf("%s\n", t.output.string().c_str());
    }
    std::printf("%s\n", r.cue.string().c_str());
    if (r.ddp) {
        std::printf("%s\n", r.ddp->string().c_str());
    }
    std::array<char, 160> line{};
    std::snprintf(line.data(), line.size(), "Loudness %.1f LUFS, true peak %.1f dBTP, gain %+.1f dB",
                  r.mastering.output_lufs, r.mastering.output_true_peak_db, r.mastering.gain_db);
    note(line.data());
    bool problem = !r.mastering.target_reached || r.clipped > 0;
    if (r.mastering.hdcd) {
        note(dub::hdcd_check_summary(r.mastering));
        const auto& h = *r.mastering.hdcd;
        problem = problem || !h.detected || h.decoder_errors > 0 || h.clipped > 0;
    }
    if (!r.mastering.target_reached) {
        note("The limiter could not reach the loudness target");
    }
    return problem ? 2 : 0;
}

/// Asks for the next blank disc on the terminal. End of input stops the copies.
bool ask_next_disc(int copy) {
    std::fprintf(stderr, "\nPut a blank disc in the drive for copy %d and press Enter (Ctrl+D stops): ", copy);
    std::array<char, 64> line{};
    return std::fgets(line.data(), static_cast<int>(line.size()), stdin) != nullptr && !g_cancel.load();
}

/// Writes a data image (.iso or .udf) to the disc in the drive, once for each copy.
int run_burn_data(const dub::cli::Options& o, dc::cd::Drive& drive) {
    dub::DataBurnSettings settings;
    settings.write_kbps = o.burn.write_kbps;
    settings.test_write = o.burn.test_write;
    settings.mode = o.data_mode;
    settings.keep_appendable = o.keep_open;
    settings.layer_break = o.layer_break;
    settings.copies = o.burn.copies;
    settings.eject_when_done = o.burn.eject_when_done;
    settings.verify = o.burn.verify;
    std::function<void(f64)> progress;
    if (!o.quiet) {
        const char* verb = o.burn.test_write ? "Simulating" : "Writing";
        progress = [verb](f64 p) { std::fprintf(stderr, "\r%s: %3.0f%%", verb, p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto result = dub::burn_data_image(drive, o.burn_cue, settings, progress, ask_next_disc, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!result.ok()) {
        note("deckcast-dub-cli: " + result.error().message);
        return 1;
    }
    const auto& r = result.value();
    if (!r.image.label.empty()) {
        note("Volume: " + r.image.label);
    }
    for (const auto& disc : r.discs) {
        note(dub::describe_data_disc(disc, o.burn.test_write));
    }
    bool same = true;
    for (const auto& checked : r.verified) {
        note(dub::describe_data_verify(checked));
        same = same && checked.ok();
    }
    note(std::string(o.burn.test_write ? "Simulated " : "Wrote ") + std::to_string(r.copies) + " of " +
         std::to_string(o.burn.copies) + " disc(s)");
    return r.stopped || !same ? 2 : 0;
}

/// Writes a disc image with all its sessions and tracks (CloneCD, Alcohol 120%, Nero, DiscJuggler, DMG,
/// or a CUE sheet with data tracks) to the CD in the drive, once for each copy.
int run_burn_image(const dub::cli::Options& o, dc::cd::Drive& drive) {
    dub::ImageBurnSettings settings;
    settings.write_kbps = o.burn.write_kbps;
    settings.copies = o.burn.copies;
    settings.test_write = o.burn.test_write;
    settings.keep_open = o.keep_open;
    settings.eject_when_done = o.burn.eject_when_done;
    settings.verify = o.burn.verify;
    std::function<void(f64)> progress;
    if (!o.quiet) {
        const char* verb = o.burn.test_write ? "Simulating" : "Writing";
        progress = [verb](f64 p) { std::fprintf(stderr, "\r%s: %3.0f%%", verb, p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto result = dub::burn_image(drive, o.burn_cue, settings, progress, ask_next_disc, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!result.ok()) {
        note("deckcast-dub-cli: " + result.error().message);
        return 1;
    }
    const auto& r = result.value();
    for (const auto& line : r.notes) {
        note(line);
    }
    note(dub::describe_image_burn(r, o.burn.copies, o.burn.test_write));
    bool same = true;
    for (const auto& checked : r.verified) {
        note(dub::describe_data_verify(checked));
        same = same && checked.ok();
    }
    return r.stopped || !same ? 2 : 0;
}

/// Builds the image of a new session with the files of the last session of the disc, then writes it.
int run_append(const dub::cli::Options& o, const dub::DataBuildSettings& build) {
    auto device = pick_drive(o);
    if (!device.ok()) {
        note("deckcast-dub-cli: " + device.error().message);
        return 1;
    }
    auto opened = dc::cd::Drive::open(device.value());
    if (!opened.ok()) {
        note("deckcast-dub-cli: " + device.value() + ": " + opened.error().message);
        return 1;
    }
    dub::DataBurnSettings burn;
    burn.write_kbps = o.burn.write_kbps;
    burn.test_write = o.burn.test_write;
    burn.mode = o.data_mode;
    burn.keep_appendable = o.keep_open;
    burn.verify = o.burn.verify;
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 p) { std::fprintf(stderr, "\rNew session: %3.0f%%", p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto result = dub::append_data_session(opened.value(), build, burn, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!result.ok()) {
        note("deckcast-dub-cli: " + result.error().message);
        return 1;
    }
    const auto& r = result.value();
    std::printf("%s\n", dc::path_to_utf8(r.build.image).c_str());
    bool same = true;
    if (!o.quiet) {
        note("Session " + std::to_string(r.target.sessions + 1) + " of volume " + r.build.label + " at sector " +
             std::to_string(r.build.session_start) + ": " + std::to_string(r.build.files - r.build.kept_files) +
             " new files, " + std::to_string(r.build.kept_files) + " kept, " + std::to_string(r.build.replaced) +
             " replaced, " + std::to_string(r.build.sectors) + " sectors");
        for (const auto& disc : r.burn.discs) {
            note(dub::describe_data_disc(disc, o.burn.test_write));
        }
    }
    for (const auto& checked : r.burn.verified) {
        note(dub::describe_data_verify(checked));
        same = same && checked.ok();
    }
    return same ? 0 : 2;
}

/// Writes an audio CD from a CUE sheet, a data image (.iso or .udf) or another disc image, one or more times.
int run_burn(const dub::cli::Options& o) {
    auto device = pick_drive(o);
    if (!device.ok()) {
        note("deckcast-dub-cli: " + device.error().message);
        return 1;
    }
    auto opened = dc::cd::Drive::open(device.value());
    if (!opened.ok()) {
        note("deckcast-dub-cli: " + device.value() + ": " + opened.error().message);
        return 1;
    }
    auto route = dub::burn_route(o.burn_cue);
    if (!route.ok()) {
        note("deckcast-dub-cli: " + route.error().message);
        return 1;
    }
    if (route.value() == dub::BurnRoute::data) {
        return run_burn_data(o, opened.value());
    }
    if (route.value() == dub::BurnRoute::image) {
        return run_burn_image(o, opened.value());
    }
    std::function<void(f64)> progress;
    if (!o.quiet) {
        const char* verb = o.burn.test_write ? "Simulating" : "Writing";
        progress = [verb](f64 p) { std::fprintf(stderr, "\r%s: %3.0f%%", verb, p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto report = dub::burn_cue(opened.value(), o.burn_cue, o.burn, progress, ask_next_disc, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    const auto& r = report.value();
    for (const auto& line : r.notes) {
        note(line);
    }
    std::array<char, 160> line{};
    std::snprintf(line.data(), line.size(), "%s %d of %d disc(s): %d tracks, %s%s%s",
                  o.burn.test_write ? "Simulated" : "Wrote", r.copies, o.burn.copies, r.tracks,
                  dub::format_sector_time(r.sectors).c_str(), r.cd_text ? ", CD-TEXT" : "", r.cdg ? ", CD+G" : "");
    note(line.data());
    const bool verified = print_verifies(r.verified);
    return r.stopped || !verified ? 2 : 0;
}

/// Compares the disc in the drive with a CUE sheet and writes the log.
int run_verify(const dub::cli::Options& o) {
    auto device = pick_drive(o);
    if (!device.ok()) {
        note("deckcast-dub-cli: " + device.error().message);
        return 1;
    }
    auto opened = dc::cd::Drive::open(device.value());
    if (!opened.ok()) {
        note("deckcast-dub-cli: " + device.value() + ": " + opened.error().message);
        return 1;
    }
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 p) { std::fprintf(stderr, "\rVerifying: %3.0f%%", p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto result = dub::verify_cue(opened.value(), o.burn_cue, o.burn.verify_with, o.burn.plan, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!result.ok()) {
        note("deckcast-dub-cli: " + result.error().message);
        return 1;
    }
    print_verify(result.value(), 0);
    return result.value().ok() ? 0 : 2;
}

/// Writes the state of the writable disc, or erases a CD-RW after a question.
int run_media(const dub::cli::Options& o) {
    auto device = pick_drive(o);
    if (!device.ok()) {
        note("deckcast-dub-cli: " + device.error().message);
        return 1;
    }
    auto opened = dc::cd::Drive::open(device.value());
    if (!opened.ok()) {
        note("deckcast-dub-cli: " + device.value() + ": " + opened.error().message);
        return 1;
    }
    auto state = dub::read_media_state(opened.value());
    if (!state.ok()) {
        note("deckcast-dub-cli: " + state.error().message);
        return 1;
    }
    std::printf("%s\n", dub::describe_media(state.value()).c_str());
    if (o.command != dub::cli::Command::erase) {
        return 0;
    }
    if (!state.value().erasable) {
        note("deckcast-dub-cli: The disc is not rewritable: only a CD-RW can be erased");
        return 1;
    }
    if (!o.yes) {
        std::fprintf(stderr, "Erase %s the disc in %s? All data on it is lost. Type yes: ",
                     o.erase_full ? "all of" : "the table of contents of", device.value().c_str());
        std::array<char, 16> answer{};
        if (std::fgets(answer.data(), static_cast<int>(answer.size()), stdin) == nullptr ||
            std::string(answer.data()).rfind("yes", 0) != 0) {
            note("The disc was not erased");
            return 1;
        }
    }
    if (!o.quiet) {
        note(o.erase_full ? "Erasing the whole disc. This takes as long as a write..."
                          : "Erasing the table of contents. This takes about a minute...");
    }
    if (auto erased = dub::erase_media(opened.value(), o.erase_full); !erased.ok()) {
        note("deckcast-dub-cli: " + erased.error().message);
        return 1;
    }
    note("The disc is blank");
    return 0;
}

/// Reads one line of the user from the standard input, without the line end.
std::string read_answer() {
    std::array<char, 32> answer{};
    if (std::fgets(answer.data(), static_cast<int>(answer.size()), stdin) == nullptr) {
        return {};
    }
    std::string text(answer.data());
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
    }
    return text;
}

/// Runs one drive tool and writes its lines. A tool that cannot be undone asks first: set-region always
/// asks for the region again, the others ask for "yes" unless --yes is given.
int run_drive(const dub::cli::Options& o) {
    auto device = pick_drive(o);
    if (!device.ok()) {
        note("deckcast-dub-cli: " + device.error().message);
        return 1;
    }
    auto opened = dc::cd::Drive::open(device.value());
    if (!opened.ok()) {
        note("deckcast-dub-cli: " + device.value() + ": " + opened.error().message);
        return 1;
    }
    const auto& request = o.drive_tool;
    if (request.tool == dub::DriveTool::set_region) {
        std::fprintf(stderr,
                     "Change the DVD region of %s to %lld? The drive allows only a few changes, and after the "
                     "last one the region stays. Type the region again: ",
                     device.value().c_str(), static_cast<long long>(request.value));
        if (read_answer() != std::to_string(request.value)) {
            note("The region was not changed");
            return 1;
        }
    } else if (dub::drive_tool_is_permanent(request.tool) && !o.yes) {
        std::fprintf(stderr, "%s in %s? This cannot be undone. Type yes: ",
                     std::string(dub::drive_tool_label(request.tool)).c_str(), device.value().c_str());
        if (read_answer() != "yes") {
            note("Nothing was changed");
            return 1;
        }
    }
    auto lines = dub::run_drive_tool(opened.value(), request);
    if (!lines.ok()) {
        note("deckcast-dub-cli: " + lines.error().message);
        return 1;
    }
    for (const auto& line : lines.value()) {
        std::printf("%s\n", line.c_str());
    }
    return 0;
}

/// Gives the progress function of a drive job on stderr, or an empty function with --quiet.
std::function<void(f64)> drive_job_progress(const dub::cli::Options& o, const char* verb) {
    if (o.quiet) {
        return {};
    }
    return  /// Writes the percent of the job.
        [verb](f64 p) { std::fprintf(stderr, "\r%s: %3.0f%%", verb, p * 100.0); };
}

/// Reads the drive of --from into the image (usb IMAGE --from DEV).
int run_usb_read(const dub::cli::Options& o, const std::vector<dc::fs::RemovableDrive>& drives) {
    const bool listed =
        std::any_of(drives.begin(), drives.end(),
                    /// Tells if the drive is the one of --from.
                    [&o](const auto& d) { return d.device == o.usb_from || "/dev/" + d.device == o.usb_from; });
    if (!listed) {
        note("deckcast-dub-cli: " + o.usb_from + " is not a USB drive or memory card. Run 'deckcast-dub-cli usb'");
        return 1;
    }
    const auto format = o.usb_format.value_or(dub::drive_image_format_of(o.usb_image));
    std::signal(SIGINT, on_interrupt);
    auto result = dub::read_drive_device(o.usb_from, o.usb_image, format, o.usb_verify,
                                         drive_job_progress(o, "Reading"), &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!result.ok()) {
        note("deckcast-dub-cli: " + result.error().message);
        return 1;
    }
    const auto& r = result.value();
    std::printf("Drive: %s, %llu bytes, MD5 %s\n", o.usb_from.c_str(), static_cast<unsigned long long>(r.bytes),
                r.drive_md5.c_str());
    const std::string check = !o.usb_verify ? std::string()
                              : r.verified  ? std::string(", verified")
                                            : ", VERIFY FAILED (MD5 " + r.image_md5 + ")";
    std::printf("Image: %s, %s%s\n", dc::path_to_utf8(o.usb_image).c_str(), dub::drive_image_format_name(format),
                check.c_str());
    return !o.usb_verify || r.verified ? 0 : 2;
}

/// Lists the USB drives, writes the image to the drives of --to after a question and verifies them, or reads the
/// drive of --from into the image.
int run_usb(const dub::cli::Options& o) {
    const auto drives = dc::fs::list_removable_drives();
    if (o.usb_image.empty()) {
        if (drives.empty()) {
            note("No USB drive or memory card");
        }
        for (const auto& d : drives) {
            std::printf("%s\n", dub::describe_removable_drive(d).c_str());
        }
        return 0;
    }
    if (!o.usb_from.empty()) {
        return run_usb_read(o, drives);
    }
    for (const auto& target : o.usb_targets) {
        const bool listed = std::any_of(drives.begin(), drives.end(), [&](const auto& d) {
            return d.device == target || "/dev/" + d.device == target;
        });
        if (!listed) {
            note("deckcast-dub-cli: " + target + " is not a USB drive or memory card. Run 'deckcast-dub-cli usb'");
            return 1;
        }
    }
    if (!o.yes) {
        std::fprintf(stderr, "All data on these drives is lost:\n");
        for (const auto& d : drives) {
            if (std::find(o.usb_targets.begin(), o.usb_targets.end(), d.device) != o.usb_targets.end()) {
                std::fprintf(stderr, "  %s\n", dub::describe_removable_drive(d).c_str());
            }
        }
        std::fprintf(stderr, "Write %s to them? Type yes: ", dc::path_to_utf8(o.usb_image).c_str());
        if (read_answer() != "yes") {
            note("Nothing was written");
            return 1;
        }
    }
    auto facts = dub::inspect_usb_image(o.usb_image);
    if (!facts.ok()) {
        note("deckcast-dub-cli: " + facts.error().message);
        return 1;
    }
    dub::UsbWriteSettings settings;
    settings.verify = o.usb_verify;
    settings.ntfs = o.usb_ntfs;
    settings.split_wim = o.usb_split_wim;
    settings.mode = o.usb_mode.value_or(facts.value().suggested_mode());
    if (!o.quiet) {
        std::fprintf(stderr, "%s\nMode: %s\n", dub::describe_usb_image(facts.value()).c_str(),
                     dub::usb_write_mode_name(settings.mode));
    }
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 p) { std::fprintf(stderr, "\rWriting: %3.0f%%", p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto result = dub::write_usb_devices(o.usb_image, o.usb_targets, settings, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!result.ok()) {
        note("deckcast-dub-cli: " + result.error().message);
        return 1;
    }
    std::printf("Image: %s, %s, MD5 %s%s\n", dc::path_to_utf8(o.usb_image).c_str(),
                dub::usb_write_mode_name(settings.mode), result.value().image_md5.c_str(),
                settings.mode == dub::UsbWriteMode::uefi ? " (of the files)" : "");
    if (result.value().bios_boot) {
        std::printf("Boot: UEFI and BIOS (bootmgr)\n");
    }
    if (result.value().wim_parts > 0) {
        std::printf("sources/install.wim: %zu .swm parts\n", result.value().wim_parts);
    } else if (result.value().split) {
        std::printf("Partitions: FAT32 boot partition and NTFS partition\n");
    }
    for (const auto& d : result.value().drives) {
        std::printf("%s\n", dub::describe_usb_drive(d, o.usb_verify).c_str());
    }
    return result.value().ok() ? 0 : 2;
}

/// Examines a folder and writes what it holds, the checks, the notes, the tasks and the build command line.
int run_scan(const dub::cli::Options& o) {
    auto scan = dub::scan_folder(o.scan_folder);
    if (!scan.ok()) {
        note("deckcast-dub-cli: " + scan.error().message);
        return 1;
    }
    const auto& s = scan.value();
    std::printf("Folder: %s\nKind: %s\nFiles: %zu, %s", dc::path_to_utf8(s.folder).c_str(),
                dub::folder_kind_name(s.kind), s.files, dub::format_size(s.bytes).c_str());
    if (s.audio_files > 0 || s.video_files > 0) {
        std::printf(" (%zu audio, %zu video)", s.audio_files, s.video_files);
    }
    std::printf("\n");
    for (const auto& cue : s.cue_sheets) {
        std::printf("CUE sheet: %s\n", dc::path_to_utf8(cue).c_str());
    }
    for (const auto& check : s.video_ts) {
        std::printf("%s: %s\n", check.name.c_str(), check.problem.empty() ? "good" : check.problem.c_str());
    }
    for (const auto& n : s.notes) {
        std::printf("Note: %s\n", n.c_str());
    }
    for (const auto offer : s.offers) {
        std::printf("Task: %s\n", dub::folder_offer_label(offer));
    }
    if (s.kind != dub::FolderKind::empty && s.kind != dub::FolderKind::cd_image) {
        const auto build = dub::folder_build_settings(s);
        std::printf("Image: deckcast-dub-cli build \"%s\" --fs %s --udf %s --label \"%s\"\n",
                    dc::path_to_utf8(s.folder).c_str(), std::string(dub::file_systems_name(build.systems)).c_str(),
                    build.udf == dc::fs::UdfRevision::r2_50 ? "2.50" : "1.02", build.label.c_str());
    }
    return s.video_ts_ok() ? 0 : 2;
}

/// Converts a disc image: writes the tracks of the input and what the output does not keep, then converts it and
/// writes the output files and their digests.
int run_convert(const dub::cli::Options& o) {
    auto settings = o.convert;
    settings.password = password_of(settings.input, settings.password);
    auto plan = dub::plan_image_convert(settings.input, settings.format, settings.password);
    if (!plan.ok()) {
        note("deckcast-dub-cli: " + plan.error().message);
        return 1;
    }
    const auto& p = plan.value();
    if (!o.quiet) {
        note(std::string("Input: ") + dc::fs::to_string(p.input_format) + ", " +
             std::to_string(p.layout.sessions.size()) + " session(s), " + std::to_string(p.layout.tracks.size()) +
             " track(s)" + (p.subchannel ? ", sub-channel" : ""));
        note(std::string("Output: ") + dub::image_output_name(settings.format));
        for (const auto& loss : p.losses) {
            note("Note: " + loss);
        }
    }
    dub::ImageConvertProgress progress;
    if (!o.quiet) {
        progress = [](std::string_view part, f64 f) {
            std::fprintf(stderr, "\r%-10s %3.0f%%", std::string(part).c_str(), f * 100.0);
        };
    }
    std::signal(SIGINT, on_interrupt);
    auto report = dub::convert_image(settings, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    for (const auto& f : report.value().files) {
        std::printf("%s\n", dc::path_to_utf8(f).c_str());
    }
    for (const auto& f : report.value().checksum_files) {
        std::printf("%s\n", dc::path_to_utf8(f).c_str());
    }
    return 0;
}

/// Reads the disc in the drive to an image file: a CD through the disc image rip and the conversion, a DVD or a BD
/// to an ISO file. Gives 0, 2 when sectors were unreadable or suspicious, or 1 for a failure.
int run_read(const dub::cli::Options& o) {
    auto device = pick_drive(o);
    if (!device.ok()) {
        note("deckcast-dub-cli: " + device.error().message);
        return 1;
    }
    auto opened = dc::cd::Drive::open(device.value());
    if (!opened.ok()) {
        note("deckcast-dub-cli: " + device.value() + ": " + opened.error().message);
        return 1;
    }
    auto& drive = opened.value();
    if (o.read_speed) {
        if (auto ok = drive.set_speed(static_cast<u16>(*o.read_speed)); !ok.ok()) {
            note("The drive kept its own speed: " + ok.error().message);
        }
    }
    std::optional<dc::u8> old_retries;
    if (o.hardware_retries) {
        auto old = dub::set_read_retries(drive, static_cast<dc::u8>(*o.hardware_retries));
        if (old.ok()) {
            old_retries = old.value();
        } else {
            note("The drive kept its own retry count: " + old.error().message);
        }
    }
    const auto restore = [&] {
        if (old_retries) {
            (void)dub::set_read_retries(drive, *old_retries);
        }
    };
    auto profile = drive.current_profile();
    const auto family = profile.ok() ? dc::cd::media_family(profile.value()) : dc::cd::MediaFamily::cd;
    std::signal(SIGINT, on_interrupt);
    const auto& output = o.convert.output;
    if (family == dc::cd::MediaFamily::dvd || family == dc::cd::MediaFamily::bd) {
        if (o.convert.format != dub::ImageOutput::iso) {
            restore();
            note("deckcast-dub-cli: A DVD or a BD gives an ISO file only");
            return 1;
        }
        auto sectors = dub::read_capacity(drive);
        if (!sectors.ok()) {
            restore();
            note("deckcast-dub-cli: " + sectors.error().message);
            return 1;
        }
        dub::DataReadSettings settings;
        settings.iso = output;
        settings.max_reads = o.read_retries + 1;
        settings.write_log = o.settings.write_log;
        settings.overwrite = o.settings.overwrite;
        std::function<void(f64)> progress;
        if (!o.quiet) {
            note(std::string("Reading the ") + dc::cd::profile_name(profile.value()) + " (" +
                 std::to_string(sectors.value()) + " sectors) to " + dc::path_to_utf8(output));
            progress = [](f64 p) { std::fprintf(stderr, "\rReading %3.0f%%", p * 100.0); };
        }
        dub::DriveDataReader reader(drive);
        auto report = dub::read_data_image(reader, sectors.value(), settings, progress, &g_cancel);
        restore();
        if (!o.quiet) {
            std::fprintf(stderr, "\n");
        }
        if (!report.ok()) {
            note("deckcast-dub-cli: " + report.error().message);
            return 1;
        }
        const auto& r = report.value();
        std::printf("%s\n", dc::path_to_utf8(r.iso).c_str());
        if (o.convert.checksums.any()) {
            auto digest = dub::digest_file(r.iso, o.convert.checksums, {}, &g_cancel);
            if (!digest.ok()) {
                note("deckcast-dub-cli: " + digest.error().message);
                return 1;
            }
            auto files = dub::write_checksum_files(r.iso, o.convert.checksums, {digest.value()});
            if (!files.ok()) {
                note("deckcast-dub-cli: " + files.error().message);
                return 1;
            }
            for (const auto& f : files.value()) {
                std::printf("%s\n", dc::path_to_utf8(f).c_str());
            }
        }
        if (!r.log.empty()) {
            std::printf("%s\n", dc::path_to_utf8(r.log).c_str());
        }
        if (!r.complete()) {
            note(std::to_string(r.unreadable.size()) + " sectors were unreadable. They are zeros in the image.");
            return 2;
        }
        return 0;
    }
    auto disc = dub::read_disc(drive);
    if (!disc.ok()) {
        restore();
        note("deckcast-dub-cli: " + disc.error().message);
        return 1;
    }
    dub::CdReadSettings settings;
    settings.output = output;
    settings.format = o.convert.format;
    settings.checksums = o.convert.checksums;
    settings.write_log = o.settings.write_log;
    settings.rip.write_sub = o.image_sub;
    settings.rip.read_offset = o.settings.rip.read_offset;
    settings.rip.min_equal_reads = o.settings.rip.min_reads;
    settings.rip.max_reads = o.settings.rip.max_reads;
    settings.rip.overwrite = o.settings.overwrite;
    dub::ImageConvertProgress progress;
    if (!o.quiet) {
        note("Reading the disc (" + disc.value().kind() + ") to " + dc::path_to_utf8(output) + " as " +
             dub::image_output_name(settings.format));
        progress = [](std::string_view part, f64 f) {
            std::fprintf(stderr, "\r%-10s %3.0f%%", std::string(part).c_str(), f * 100.0);
        };
    }
    dub::DriveRawReader reader(drive);
    const auto album = dub::choose_album(disc.value(), {}, -1);
    auto report = dub::read_cd_image(reader, disc.value(), album, settings, progress, &g_cancel);
    restore();
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    const auto& r = report.value();
    if (!o.quiet) {
        for (const auto& loss : r.losses) {
            note("Note: " + loss);
        }
        if (r.rip.no_subchannel) {
            note("The drive does not give the sub-channel.");
        }
    }
    for (const auto& f : r.files) {
        std::printf("%s\n", dc::path_to_utf8(f).c_str());
    }
    for (const auto& f : r.checksum_files) {
        std::printf("%s\n", dc::path_to_utf8(f).c_str());
    }
    if (!r.log.empty()) {
        std::printf("%s\n", dc::path_to_utf8(r.log).c_str());
    }
    if (!r.rip.secure()) {
        note(std::to_string(r.rip.suspicious.size()) + " suspicious and " + std::to_string(r.rip.unreadable.size()) +
             " unreadable sectors. The log names them.");
        return 2;
    }
    return 0;
}

/// Gives the text of a file system date, for example "2026-12-14 09:30", or 16 spaces when it is not set.
std::string browse_date(const dc::fs::DateTime& d) {
    if (!d.valid()) {
        return std::string(16, ' ');
    }
    char text[32];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d", d.year, d.month, d.day, d.hour, d.minute);
    return text;
}

/// Writes the entries of a folder of the image, and of the folders below with recursive.
bool print_folder(dub::ImageBrowser& browser, const std::string& path, bool recursive) {
    auto items = browser.list(path);
    if (!items.ok()) {
        note("deckcast-dub-cli: " + items.error().message);
        return false;
    }
    const std::string base = path == "/" ? std::string() : path;
    if (recursive) {
        std::printf("%s:\n", path.c_str());
    }
    for (const auto& e : items.value()) {
        const auto size = e.folder ? std::string("<folder>") : std::to_string(e.size);
        std::printf("%s  %14s  %s%s%s\n", browse_date(e.modified).c_str(), size.c_str(), e.name.c_str(),
                    e.folder ? "/" : "", e.link.empty() ? "" : (" -> " + e.link).c_str());
    }
    bool ok = true;
    if (recursive) {
        for (const auto& e : items.value()) {
            if (e.folder) {
                std::printf("\n");
                ok = print_folder(browser, base + "/" + e.name, true) && ok;
            }
        }
    }
    return ok;
}

/// Opens the file system of the image, or with --disc, of the disc in the drive.
dc::Result<std::unique_ptr<dub::ImageBrowser>> open_browser(const dub::cli::Options& o) {
    if (!o.browse_disc) {
        auto options = o.browse;
        options.password = password_of(o.browse_image, options.password);
        return dub::open_image_browser(o.browse_image, options);
    }
    auto device = pick_drive(o);
    if (!device.ok()) {
        return device.error();
    }
    auto opened = dc::cd::Drive::open(device.value());
    if (!opened.ok()) {
        return dc::Error{opened.error().code, device.value() + ": " + opened.error().message};
    }
    return dub::open_drive_browser(std::make_unique<dc::cd::Drive>(std::move(opened.value())), o.browse);
}

/// Lists a folder of a disc image: the facts of the file system, then the entries.
int run_files(const dub::cli::Options& o) {
    auto browser = open_browser(o);
    if (!browser.ok()) {
        note("deckcast-dub-cli: " + browser.error().message);
        return 1;
    }
    const auto& info = browser.value()->info();
    if (!o.quiet) {
        note(std::string(info.disc ? "Disc" : dc::fs::to_string(info.format)) + ", session " +
             std::to_string(info.session) + " of " + std::to_string(info.sessions) + ", track " +
             std::to_string(info.track) +
             (info.partition != 0 ? ", " + info.partition_scheme + " partition " + std::to_string(info.partition) +
                                        " of " + std::to_string(info.partitions.size())
                                  : std::string()) +
             ", " + dub::to_string(info.file_system) + (info.label.empty() ? std::string() : ", label " + info.label));
        for (const auto& p : info.partitions) {
            note("  Partition " + std::to_string(p.number) + ": " + p.type +
                 (p.file_system.empty() ? std::string() : ", " + p.file_system) +
                 (p.name.empty() ? std::string() : ", " + p.name) + ", " + dub::format_size(p.bytes) +
                 (p.number == info.partition ? " (open)" : ""));
        }
    }
    const auto path = o.browse_paths.empty() ? std::string("/") : o.browse_paths.front();
    if (!o.browse_list.empty()) {
        const auto title = o.browse_disc ? (info.label.empty() ? std::string("Disc") : info.label)
                                         : dc::path_to_utf8(o.browse_image.filename());
        auto saved = dub::save_file_list(*browser.value(), path, title, o.browse_list, o.settings.overwrite);
        if (!saved.ok()) {
            note("deckcast-dub-cli: " + saved.error().message);
            return 1;
        }
        if (!o.quiet) {
            note("Wrote the list of " + std::to_string(saved.value().size()) + " entries to " +
                 dc::path_to_utf8(o.browse_list));
        }
        return 0;
    }
    return print_folder(*browser.value(), path, o.browse_recursive) ? 0 : 1;
}

/// Extracts files and folders of a disc image into the folder of --out (default: the current folder).
int run_extract(const dub::cli::Options& o) {
    auto browser = open_browser(o);
    if (!browser.ok()) {
        note("deckcast-dub-cli: " + browser.error().message);
        return 1;
    }
    const auto to = o.out_given ? o.settings.output_dir : std::filesystem::current_path();
    const auto paths = o.browse_paths.empty() ? std::vector<std::string>{"/"} : o.browse_paths;
    dub::ExtractProgress progress;
    if (!o.quiet) {
        progress = [](dc::u64 done, dc::u64 total, const std::string&) {
            std::fprintf(stderr, "\rExtract: %3.0f%%",
                         total == 0 ? 100.0 : static_cast<double>(done) * 100.0 / static_cast<double>(total));
        };
    }
    std::signal(SIGINT, on_interrupt);
    int status = 0;
    for (const auto& path : paths) {
        auto report = browser.value()->extract(path, to, progress, &g_cancel);
        if (!o.quiet) {
            std::fprintf(stderr, "\n");
        }
        if (!report.ok()) {
            note("deckcast-dub-cli: " + report.error().message);
            return report.error().code == dc::ErrorCode::conflict ? 2 : 1;
        }
        const auto& r = report.value();
        for (const auto& failed : r.failed) {
            note("Not extracted: " + failed);
        }
        if (!o.quiet) {
            note(path + ": " + std::to_string(r.files) + " files, " + std::to_string(r.folders) + " folders, " +
                 std::to_string(r.bytes) + " bytes" +
                 (r.links == 0 ? std::string() : ", " + std::to_string(r.links) + " links as text files"));
        }
        if (!r.failed.empty()) {
            status = 2;
        }
    }
    return status;
}

/// Gives the checksums of each track of a disc image (or of an ISO file) and checks them against the DAT files.
/// The exit status is 0 when the disc is verified or no DAT is given, 2 when DAT files are given and the disc is not
/// verified, and 1 on an error.
int run_check_image(const dub::cli::Options& o) {
    auto dats = dub::read_dats(o.dats);
    if (!dats.ok()) {
        note("deckcast-dub-cli: " + dats.error().message);
        return 1;
    }
    const dub::DatIndex index(std::move(dats.value()));
    if (!o.quiet && !o.dats.empty()) {
        note("DAT files: " + std::to_string(index.dats().size()) + ", games: " + std::to_string(index.games()));
    }
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 f) { std::fprintf(stderr, "\rChecksums %3.0f%%", f * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    const auto password = password_of(o.check_image, o.browse.password);
    auto check = dub::check_disc_image(o.check_image, o.check_kinds, index, progress, &g_cancel, password);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!check.ok()) {
        note("deckcast-dub-cli: " + check.error().message);
        return 1;
    }
    const auto& c = check.value();
    auto kinds = o.check_kinds;
    kinds.mask |= dub::dat_checksums().mask;
    for (usize i = 0; i < c.items.size(); ++i) {
        const auto& item = c.items[i];
        std::string head = item.label;
        if (item.track != 0) {
            head += std::string("  ") + dc::fs::to_string(item.mode);
        }
        std::printf("%s  %llu bytes\n", head.c_str(), static_cast<unsigned long long>(item.bytes));
        for (const auto kind : dub::kChecksumKinds) {
            if (kinds.has(kind)) {
                std::printf("  %-12s %s\n", dub::checksum_name(kind), item.of(kind).c_str());
            }
        }
        if (!o.dats.empty()) {
            const auto& rom = c.verdict.item_roms[i];
            std::printf("  %-12s %s\n", "DAT", rom.empty() ? "(no match)" : rom.c_str());
        }
    }
    if (o.dats.empty()) {
        return 0;
    }
    const auto& v = c.verdict;
    if (v.status == dub::DatVerdict::Status::unknown) {
        std::printf("%s\n", dub::to_string(v.status));
        return 2;
    }
    std::printf("%s: %s (%s), %zu of %zu files\n", dub::to_string(v.status), v.game.c_str(), v.dat.c_str(), v.matched,
                v.expected);
    return v.status == dub::DatVerdict::Status::verified ? 0 : 2;
}

/// Writes a disc image, a folder or a file as a forensic image (E01, Ex01 or L01) and writes the segment files and
/// the digests. The exit status is 0 on success and 1 on an error.
int run_forensic(const dub::cli::Options& o) {
    auto options = o.forensic;
    if (!o.forensic_format_given) {
        options.format = dub::forensic_format_of(o.forensic_output).value_or(dub::ForensicFormat::e01);
    }
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 f) { std::fprintf(stderr, "\rWrite %3.0f%%", f * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto made = dub::make_forensic_image(o.forensic_source, o.forensic_output, options, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!made.ok()) {
        note("deckcast-dub-cli: " + made.error().message);
        return 1;
    }
    const auto& r = made.value();
    for (const auto& file : r.files) {
        std::printf("%s\n", dc::path_to_utf8(file).c_str());
    }
    std::printf("Format  %s\n", dub::to_string(r.format));
    if (r.format == dub::ForensicFormat::l01) {
        std::printf("Entries %llu\n", static_cast<unsigned long long>(r.entries));
    }
    std::printf("Bytes   %llu\nMD5     %s\nSHA-1   %s\n", static_cast<unsigned long long>(r.media_bytes), r.md5.c_str(),
                r.sha1.c_str());
    return 0;
}

/// Gives "agrees", "DOES NOT AGREE" or "not stored" for the result of a digest compare.
const char* digest_verdict(const std::optional<bool>& match) {
    if (!match) {
        return "not stored";
    }
    return *match ? "agrees" : "DOES NOT AGREE";
}

/// Checks a forensic image against its stored digests and writes the result. The exit status is 0 when the image is
/// good, 2 when a chunk, a digest or a file is bad, and 1 on an error.
int run_forensic_verify(const dub::cli::Options& o) {
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 f) { std::fprintf(stderr, "\rVerify %3.0f%%", f * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto checked = dub::verify_forensic_image(o.forensic_output, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!checked.ok()) {
        note("deckcast-dub-cli: " + checked.error().message);
        return 1;
    }
    const auto& r = checked.value();
    const auto& info = r.info;
    std::printf("Format    %s%s\n", info.logical ? "L" : "E", info.version == 2 ? "x01" : "01");
    std::printf("Segments  %zu\n", info.segments);
    std::printf("Bytes     %llu\n", static_cast<unsigned long long>(info.media_bytes));
    if (!info.info.case_number.empty()) {
        std::printf("Case      %s\n", info.info.case_number.c_str());
    }
    if (!info.info.evidence_number.empty()) {
        std::printf("Evidence  %s\n", info.info.evidence_number.c_str());
    }
    if (!info.info.examiner.empty()) {
        std::printf("Examiner  %s\n", info.info.examiner.c_str());
    }
    std::printf("Chunks    %llu, bad %llu\n", static_cast<unsigned long long>(r.chunks),
                static_cast<unsigned long long>(r.bad_chunks));
    if (r.bad_chunks != 0) {
        std::printf("First bad chunk %llu\n", static_cast<unsigned long long>(r.first_bad_chunk));
    }
    std::printf("MD5       %s  %s\n", r.md5.c_str(), digest_verdict(r.md5_match));
    std::printf("SHA-1     %s  %s\n", r.sha1.c_str(), digest_verdict(r.sha1_match));
    if (info.logical) {
        std::printf("Files     %llu, checked %llu\n", static_cast<unsigned long long>(r.files),
                    static_cast<unsigned long long>(r.files_checked));
        for (const auto& path : r.mismatch) {
            std::printf("MISMATCH  %s\n", path.c_str());
        }
        for (const auto& path : r.failed) {
            std::printf("FAILED    %s\n", path.c_str());
        }
    }
    if (!r.has_stored_digest()) {
        std::printf("The image keeps no digest of its data: only the chunk checksums were checked\n");
    }
    std::printf("%s\n", r.ok() ? "Verified" : "NOT VERIFIED");
    return r.ok() ? 0 : 2;
}

/// Writes the checksum files of the items, or checks the files of the checksum files. A check writes "name: OK" or
/// "name: FAILED" for each line, as md5sum -c does. The exit status is 0 when all is well, 2 when a file failed or is
/// missing, and 1 on an error.
int run_checksum(const dub::cli::Options& o) {
    std::function<void(const dub::ChecksumProgress&)> progress;
    if (!o.quiet) {
        progress = [](const dub::ChecksumProgress& p) {
            const f64 f = p.total == 0 ? 1.0 : static_cast<f64>(p.done) / static_cast<f64>(p.total);
            std::fprintf(stderr, "\rFile %zu of %zu %3.0f%%", std::min(p.file + 1, p.files), p.files, f * 100.0);
        };
    }
    std::signal(SIGINT, on_interrupt);
    if (!o.checksum_check) {
        auto plan = dub::plan_checksums(o.checksum_items, o.checksum_output);
        if (!plan.ok()) {
            note("deckcast-dub-cli: " + plan.error().message);
            return 1;
        }
        auto run = dub::make_checksums(plan.value(), o.checksum_kinds, progress, &g_cancel);
        if (!o.quiet) {
            std::fprintf(stderr, "\n");
        }
        if (!run.ok()) {
            note("deckcast-dub-cli: " + run.error().message);
            return 1;
        }
        for (const auto& f : run.value().written) {
            std::printf("%s\n", dc::path_to_utf8(f).c_str());
        }
        return 0;
    }
    int status = 0;
    for (const auto& list : o.checksum_items) {
        auto check = dub::check_checksum_file(list, progress, &g_cancel);
        if (!o.quiet) {
            std::fprintf(stderr, "\n");
        }
        if (!check.ok()) {
            note("deckcast-dub-cli: " + check.error().message);
            if (check.error().code == dc::ErrorCode::conflict) {
                return 1;
            }
            status = 1;
            continue;
        }
        const auto& c = check.value();
        for (const auto& e : c.entries) {
            std::printf("%s: %s\n", e.entry.name.c_str(), dub::entry_status_text(e.status));
        }
        if (!c.all_ok()) {
            note(dc::path_to_utf8(list) + ": " + std::to_string(c.entries.size() - c.count(dub::EntryStatus::ok)) +
                 " of " + std::to_string(c.entries.size()) + " files did not match");
            status = status == 0 ? 2 : status;
        }
    }
    return status;
}

/// Shows, adds or removes the file manager menu items of this user. Writes one line for each item.
int run_menus(const dub::cli::Options& o) {
    const auto place = dub::default_menu_place();
    if (o.menus_action == "status") {
        const auto lines = dub::installed_file_manager_menus(place);
        if (lines.empty()) {
            std::printf("No file manager menu items. Add them with: deckcast-dub-cli menus install\n");
        }
        for (const auto& line : lines) {
            std::printf("%s\n", line.c_str());
        }
        return 0;
    }
    auto program = o.menus_program.empty() ? dub::window_program() : std::filesystem::absolute(o.menus_program);
    auto lines = o.menus_action == "install" ? dub::install_file_manager_menus(program, place)
                                             : dub::remove_file_manager_menus(place);
    if (!lines.ok()) {
        note("deckcast-dub-cli: " + lines.error().message +
             (program.empty() && o.menus_action == "install" ? ". Give it with --program." : ""));
        return 1;
    }
    for (const auto& line : lines.value()) {
        std::printf("%s\n", line.c_str());
    }
    if (lines.value().empty()) {
        note(o.menus_action == "install" ? "No file manager found" : "No items to remove");
    }
    return 0;
}

/// Converts the audio files one after the other, and writes the path of each output file. A file that fails gets a
/// message, and the exit status is 1 when a file failed.
int run_convert_audio(const dub::cli::Options& o) {
    const auto& settings = o.audio_convert;
    dub::AudioConvertProgress progress;
    if (!o.quiet) {
        note(std::string("Output: ") + dub::audio_output_name(settings.format) + ", " +
             std::to_string(settings.inputs.size()) + " file(s)");
        progress = [count = settings.inputs.size()](usize file, f64 f) {
            std::fprintf(stderr, "\rFile %zu of %zu %3.0f%%", std::min(file + 1, count), count, f * 100.0);
        };
    }
    std::signal(SIGINT, on_interrupt);
    auto report = dub::convert_audio(settings, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    for (const auto& f : report.value().files) {
        if (f.ok) {
            std::printf("%s\n", dc::path_to_utf8(f.output).c_str());
        } else {
            note("deckcast-dub-cli: " + dc::path_to_utf8(f.input) + ": " + f.error);
        }
    }
    return report.value().failed() == 0 ? 0 : 1;
}

/// Builds a data image from the files and folders, and writes the path of the image.
int run_build(const dub::cli::Options& o) {
    dub::DataBuildSettings settings = o.data_build;
    settings.program = std::string(dub::program_name());
    if (o.data_append) {
        return run_append(o, settings);
    }
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 p) { std::fprintf(stderr, "\rBuilding: %3.0f%%", p * 100.0); };
    }
    std::signal(SIGINT, on_interrupt);
    auto report = dub::build_data_image(settings, progress, &g_cancel);
    if (!o.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    const auto& r = report.value();
    std::printf("%s\n", dc::path_to_utf8(r.image).c_str());
    if (!o.quiet) {
        note(std::string(dub::file_systems_name(settings.systems)) + " volume " + r.label + ": " +
             std::to_string(r.files) + " files, " + std::to_string(r.folders) + " folders, " +
             std::to_string(r.sectors) + " sectors");
    }
    if (r.mp3) {
        for (const auto& issue : r.mp3->issues) {
            note("Warning: " + dub::describe_mp3_issue(issue));
        }
    }
    return 0;
}

/// Saves the samples of each E-mu file as WAV files in the folder of --out (default: the current folder).
int run_samples(const dub::cli::Options& o) {
    const auto to = o.out_given ? o.settings.output_dir : std::filesystem::current_path();
    int status = 0;
    for (const auto& file : o.sample_files) {
        auto report = dub::save_emu_samples(file, to, o.settings.overwrite);
        if (!report.ok()) {
            note("deckcast-dub-cli: " + dc::path_to_utf8(file) + ": " + report.error().message);
            return report.error().code == dc::ErrorCode::conflict ? 2 : 1;
        }
        for (const auto& missing : report.value().missing) {
            note("Missing sample file: " + missing);
            status = 2;
        }
        if (!o.quiet) {
            note(dc::path_to_utf8(file) + ": " + std::to_string(report.value().written.size()) + " WAV files");
        }
    }
    return status;
}

/// Prints the entries of a folder of a floppy image: the kind, the size, the date and the name.
void print_floppy_folder(const std::vector<dc::fs::Entry>& entries) {
    for (const auto& e : entries) {
        const auto& d = e.modified;
        char date[32] = "";
        if (d.valid()) {
            std::snprintf(date, sizeof(date), "%04d-%02d-%02d %02d:%02d", d.year, d.month, d.day, d.hour, d.minute);
        }
        std::printf("%s %10s  %-16s  %s\n", e.folder ? "d" : "-", e.folder ? "" : std::to_string(e.size).c_str(), date,
                    e.name.c_str());
    }
}

/// Gives the drive settings of the floppy options.
dub::FloppyDriveSettings floppy_drive_settings(const dub::cli::Options& o) {
    dub::FloppyDriveSettings settings;
    settings.port = o.floppy_port;
    settings.device = o.floppy_device;
    settings.stop_on_error = o.floppy_stop_on_error;
    if (o.floppy_format_given) {
        settings.format = o.floppy_format;
    }
    settings.drive.bus = o.floppy_shugart ? dc::fs::FloppyBus::shugart : dc::fs::FloppyBus::ibm_pc;
    settings.drive.unit = static_cast<dc::u8>(o.floppy_unit);
    settings.drive.double_step = o.floppy_double_step;
    settings.revolutions = o.floppy_revs;
    settings.verify = o.floppy_verify;
    if (o.floppy_retries >= 0) {
        settings.retries = static_cast<dc::u32>(o.floppy_retries);
    } else if (o.floppy_action == "write") {
        settings.retries = 2;
    }
    return settings;
}

/// Reads a disk into an image file or writes an image file to a disk with a Greaseweazle adapter. It gives 2 when
/// sectors stay bad.
int run_floppy_drive(const dub::cli::Options& o) {
    const auto settings = floppy_drive_settings(o);
    const auto kind = dub::floppy_file_kind(o.floppy_image);
    /// Shows the track side that the drive works on.
    const auto progress = [&o](dc::u32 cylinder, dc::u32 head) {
        if (!o.quiet) {
            std::fprintf(stderr, "\rCylinder %2u, head %u", unsigned{cylinder}, unsigned{head});
            std::fflush(stderr);
        }
    };
    /// Ends the progress line and prints the bad sectors. It gives the exit code.
    const auto finish = [&o](const dc::fs::FloppyReport& report) {
        if (!o.quiet) {
            std::fprintf(stderr, "\n");
        }
        for (const auto& line : dub::describe_bad_sectors(report)) {
            note(line);
        }
        return report.bad.empty() ? 0 : 2;
    };
    if (o.floppy_action == "read") {
        std::error_code ec;
        if (std::filesystem::exists(o.floppy_image, ec) && !o.settings.overwrite) {
            note("deckcast-dub-cli: " + dc::path_to_utf8(o.floppy_image) + " is there already (use --overwrite)");
            return 2;
        }
        auto read = dub::read_floppy_drive(settings, progress);
        if (!read.ok()) {
            note("deckcast-dub-cli: " + read.error().message);
            return read.error().code == dc::ErrorCode::conflict ? 2 : 1;
        }
        const int code = finish(read.value().report);
        auto image = dub::FloppyImage::from_sectors(read.value().report.image, o.floppy_image);
        dc::Result<void> saved;
        if (image.ok()) {
            saved = image.value().save(o.floppy_image);
        } else if (kind == dub::FloppyFileKind::sectors) {
            // A disk without a FAT volume (for example an Ensoniq disk) is saved as its sectors.
            std::ofstream out(o.floppy_image, std::ios::binary | std::ios::trunc);
            const auto& bytes = read.value().report.image;
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            saved = out ? dc::Result<void>{} : dc::fail(dc::ErrorCode::io, "Cannot write the image file");
        } else {
            saved = image.error();
        }
        if (!saved.ok()) {
            note("deckcast-dub-cli: " + saved.error().message);
            return 1;
        }
        if (!o.quiet) {
            note(dc::path_to_utf8(o.floppy_image) + ": " + read.value().format_name + ", " +
                 std::to_string(read.value().report.bad.size()) + " bad sectors");
        }
        return code;
    }
    std::vector<dc::u8> bytes;
    auto opened = dub::FloppyImage::open(o.floppy_image);
    if (opened.ok()) {
        bytes = opened.value().bytes();
    } else if (kind == dub::FloppyFileKind::sectors) {
        std::ifstream in(o.floppy_image, std::ios::binary);
        if (!in) {
            note("deckcast-dub-cli: Cannot open " + dc::path_to_utf8(o.floppy_image));
            return 1;
        }
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    } else {
        note("deckcast-dub-cli: " + opened.error().message);
        return 1;
    }
    auto written = dub::write_floppy_drive(settings, bytes, progress);
    if (!written.ok()) {
        note("deckcast-dub-cli: " + written.error().message);
        return written.error().code == dc::ErrorCode::conflict ? 2 : 1;
    }
    return finish(written.value());
}

/// Reads many disks into image files with names from the pattern. Before each disk it asks the user to put the disk
/// in the drive. It gives 2 when a disk was not saved or has bad sectors.
int run_floppy_batch(const dub::cli::Options& o) {
    dub::FloppyBatchSettings settings;
    settings.drive = floppy_drive_settings(o);
    settings.pattern = o.floppy_image;
    settings.first = o.floppy_first;
    settings.count = o.floppy_count;
    settings.overwrite = o.settings.overwrite;
    bool all_good = true;
    /// Asks for the next disk and waits for Enter. "q" or the end of the input stops the batch.
    const auto next = [](dc::u32 number) {
        std::fprintf(stderr, "Put disk %u in the drive and press Enter (q to stop): ", unsigned{number});
        std::fflush(stderr);
        const auto answer = read_answer();
        if (answer.empty() && std::feof(stdin)) {
            return false;
        }
        return answer != "q" && answer != "Q";
    };
    /// Prints the result of one disk.
    const auto done = [&o, &all_good](const dub::FloppyBatchDisk& disk) {
        if (!o.quiet) {
            std::fprintf(stderr, "\n");
        }
        all_good = all_good && disk.ok();
        note(dub::describe_batch_disk(disk));
    };
    /// Shows the track side that the drive works on.
    const auto progress = [&o](dc::u32 cylinder, dc::u32 head) {
        if (!o.quiet) {
            std::fprintf(stderr, "\rCylinder %2u, head %u", unsigned{cylinder}, unsigned{head});
            std::fflush(stderr);
        }
    };
    auto result = dub::run_floppy_batch(settings, next, done, progress);
    if (!result.ok()) {
        note("deckcast-dub-cli: " + result.error().message);
        return result.error().code == dc::ErrorCode::conflict ? 2 : 1;
    }
    return all_good ? 0 : 2;
}

/// Asks the user to type yes before a change of the partitions, unless --yes was given. Gives true for yes.
bool confirm_partition_change(const dub::cli::Options& o, const std::string& what) {
    if (o.yes) {
        return true;
    }
    std::fprintf(stderr, "%s\nType yes to go on: ", what.c_str());
    if (read_answer() != "yes") {
        note("Nothing was written");
        return false;
    }
    return true;
}

/// Reads a partition number argument. Gives 0 for text that is not a number from 1.
dc::u32 partition_number(const std::string& text) {
    dc::u32 n = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    return ec == std::errc{} && end == text.data() + text.size() ? n : 0;
}

/// Runs partition check N (read-only) or partition repair N (after the data-loss question, unless --yes), and writes
/// the report as text or JSON. The exit code is 0 for a clean file system, 4 for one with problems, 1 for an error.
int check_partition(const dub::cli::Options& o, dub::PartitionEditor& editor) {
    const dc::u32 number = partition_number(o.partition_args[0]);
    auto fail_with = [](const dc::Error& e) {
        note("deckcast-dub-cli: " + e.message);
        return 1;
    };
    if (o.partition_action == "check") {
        dc::fs::CheckOptions options;
        if (!o.quiet) {
            options.progress = [](f64 p) { std::fprintf(stderr, "\rChecking: %3.0f%%", p * 100.0); };
        }
        auto report = editor.check(number, options);
        if (!o.quiet) {
            std::fprintf(stderr, "\n");
        }
        if (!report.ok()) {
            return fail_with(report.error());
        }
        const std::string text = o.partition_json ? dc::fs::consistency_report_json(report.value()) + "\n"
                                                  : dc::fs::consistency_report_text(report.value());
        std::fwrite(text.data(), 1, text.size(), stdout);
        return report.value().clean() ? 0 : 4;
    }
    if (!editor.can_repair(number)) {
        note("deckcast-dub-cli: Dub repairs only FAT, exFAT, ext, HFS+ and NTFS file systems; partition " +
             o.partition_args[0] + " has none");
        return 1;
    }
    const std::string question = std::string(dc::fs::repair_warning_text()) + "\nDub repairs the file system of " +
                                 "partition " + o.partition_args[0] + " on " + o.partition_target + ".";
    if (!confirm_partition_change(o, question)) {
        return 1;
    }
    auto report = editor.repair(number);
    if (!report.ok()) {
        return fail_with(report.error());
    }
    const std::string text = o.partition_json ? dc::fs::repair_report_json(report.value()) + "\n"
                                              : dc::fs::repair_report_text(report.value());
    std::fwrite(text.data(), 1, text.size(), stdout);
    return report.value().repaired() ? 0 : 4;
}

/// Gives the new size of a partition for resize, grow and shrink, and the limits of its file system when Dub can
/// resize it. grow without a size takes the free space after the partition, and shrink without a size the smallest
/// size of the file system (rounded up to the alignment of the table).
dc::Result<std::pair<dc::u64, std::optional<dc::fs::ResizeLimits>>> new_partition_size(
    dub::PartitionEditor& editor, const dc::fs::PartitionLayout& layout, const dc::fs::LayoutEntry& entry,
    const std::string& act, const std::string& text) {
    const dc::u64 sector = layout.sector_bytes();
    std::optional<dc::fs::ResizeLimits> limits;
    if (auto l = editor.volume_limits(entry); l.ok()) {
        limits = std::move(l).value();
    }
    dc::u64 sectors = 0;
    if (!text.empty()) {
        auto value = dub::parse_partition_size(text, static_cast<dc::u32>(sector));
        if (!value.ok() || value.value() == 0) {
            return dc::fail(dc::ErrorCode::invalid_argument, act + " needs a size, for example 4G or 2048s");
        }
        sectors = value.value();
    } else if (act == "grow") {
        sectors = dub::end_of_space_after(layout, entry.number, entry.end(), entry.logical) - entry.first;
        if (limits) {
            sectors = std::min(sectors, limits->max_bytes / sector);
        }
    } else if (act == "shrink") {
        if (!limits) {
            return dc::fail(dc::ErrorCode::unsupported,
                            "shrink without a size needs a FAT, exFAT, NTFS, ext, HFS+ or Linux swap file system");
        }
        const dc::u64 align = std::max<dc::u64>(layout.alignment(), 1);
        sectors = ((limits->min_bytes + sector - 1) / sector + align - 1) / align * align;
    } else {
        return dc::fail(dc::ErrorCode::invalid_argument, "resize needs a size, for example 4G or 2048s");
    }
    if (act == "grow" && sectors <= entry.sectors) {
        return dc::fail(dc::ErrorCode::invalid_argument,
                        "grow needs a size larger than the partition, and free space "
                        "after it");
    }
    if (act == "shrink" && sectors >= entry.sectors) {
        return dc::fail(dc::ErrorCode::invalid_argument, "shrink needs a size smaller than the partition");
    }
    if (limits && sectors * sector < limits->min_bytes) {
        return dc::fail(dc::ErrorCode::invalid_argument, "The " + limits->file_system + " file system needs at least " +
                                                             std::to_string(limits->min_bytes) + " bytes");
    }
    if (limits && sectors * sector > limits->max_bytes) {
        return dc::fail(dc::ErrorCode::invalid_argument, "The " + limits->file_system + " file system can be at most " +
                                                             std::to_string(limits->max_bytes) + " bytes");
    }
    return std::make_pair(sectors, limits);
}

/// Runs the partition command: kinds, report and show read; new, add, delete, resize, grow, shrink, move, copy, name,
/// boot, format and erase change the drive or the image (after a question, unless --yes) through a
/// dc::dub::PartitionPlan.
int run_partition(const dub::cli::Options& o) {
    const auto& act = o.partition_action;
    const auto& args = o.partition_args;
    auto fail_with = [](const dc::Error& e) {
        note("deckcast-dub-cli: " + e.message);
        return e.code == dc::ErrorCode::conflict ? 2 : 1;
    };
    if (act == "kinds") {
        for (const auto& k : dc::fs::partition_kinds()) {
            std::printf("%-10s %-24s MBR %02Xh  GPT %s\n", std::string(k.key).c_str(), std::string(k.name).c_str(),
                        unsigned{k.mbr_type}, std::string(k.gpt_type).c_str());
        }
        return 0;
    }
    const bool reads = act == "report" || act == "mbr" || act == "show" || act == "check";
    if (act == "new" && !o.partition_create.empty()) {
        auto bytes = dub::parse_partition_size(o.partition_create, 512);
        if (!bytes.ok() || bytes.value() == 0) {
            return fail_with(bytes.ok() ? dc::Error{dc::ErrorCode::invalid_argument, "--create needs a size"}
                                        : bytes.error());
        }
        std::error_code ec;
        const auto file = dc::path_from_utf8(o.partition_target);
        if (std::filesystem::exists(file, ec) && !o.settings.overwrite) {
            note("deckcast-dub-cli: " + o.partition_target + " is there already (use --overwrite)");
            return 2;
        }
        if (auto made = dc::fs::FileDrive::create(file, bytes.value() * 512); !made.ok()) {
            return fail_with(made.error());
        }
    }
    auto editor = dub::PartitionEditor::open_target(
        o.partition_target, reads ? dc::fs::DriveAccess::read_only : dc::fs::DriveAccess::read_write);
    if (!editor.ok()) {
        return fail_with(editor.error());
    }
    auto& ed = editor.value();
    if (act == "report") {
        dc::fs::PartitionScanOptions options;
        options.deep = o.partition_deep;
        if (!o.quiet) {
            options.progress = [](f64 p) { std::fprintf(stderr, "\rScanning: %3.0f%%", p * 100.0); };
        }
        auto report = ed.report(options);
        if (!o.quiet) {
            std::fprintf(stderr, "\n");
        }
        if (!report.ok()) {
            return fail_with(report.error());
        }
        const std::string text = o.partition_json ? dc::fs::partition_report_json(report.value())
                                                  : dc::fs::partition_report_text(report.value());
        std::fwrite(text.data(), 1, text.size(), stdout);
        return 0;
    }
    if (act == "mbr") {
        auto view = ed.mbr_view();
        if (!view.ok()) {
            return fail_with(view.error());
        }
        const std::string text =
            o.partition_json ? dc::fs::mbr_view_json(view.value()) + "\n" : dc::fs::mbr_view_text(view.value());
        std::fwrite(text.data(), 1, text.size(), stdout);
        return 0;
    }
    if (act == "check" || act == "repair") {
        return check_partition(o, ed);
    }
    std::optional<dc::fs::PartitionLayout> disk;
    if (auto read = ed.layout(); read.ok()) {
        disk = std::move(read).value();
    } else if (act != "new" && !(act == "erase" && args[0] == "all")) {
        return fail_with(read.error());
    }
    if (act == "show") {
        std::printf("%s", dub::partition_layout_text(*disk).c_str());
        return 0;
    }
    // Each change is one operation of a PartitionPlan, which also copies the data of a move.
    dub::PartitionPlan plan(disk, ed.drive().size(), ed.drive().sector_size());
    const dc::u32 sector = ed.drive().sector_size();
    dc::Result<dc::u32> pushed = dc::u32{0};
    std::string warning;
    const dc::u32 number = act == "new" || act == "add" ? 0 : partition_number(args[0]);
    const dc::fs::LayoutEntry* entry = disk && number != 0 ? disk->find(number) : nullptr;
    const bool whole_drive = act == "erase" && args[0] == "all";
    if (act != "new" && act != "add" && !whole_drive && entry == nullptr) {
        note("deckcast-dub-cli: there is no partition " + args[0]);
        return 1;
    }
    if (act == "new") {
        auto scheme = dub::parse_partition_scheme(args[0]);
        if (!scheme.ok()) {
            return fail_with(scheme.error());
        }
        pushed = plan.push(dub::PartitionOp::new_table(scheme.value()));
        if (o.partition_create.empty()) {
            warning = " The partitions of the old table can no longer be opened.";
        }
    } else if (act == "add") {
        const auto* kind = dc::fs::find_partition_kind(args[0]);
        if (kind == nullptr) {
            note("deckcast-dub-cli: unknown partition kind " + args[0] + ". Run 'deckcast-dub-cli partition kinds'");
            return 1;
        }
        auto sectors = dub::parse_partition_size(args.size() > 1 ? args[1] : "", sector);
        if (!sectors.ok()) {
            return fail_with(sectors.error());
        }
        dc::fs::LayoutEntry e;
        e.sectors = sectors.value();
        e.mbr_type = kind->mbr_type;
        e.logical = o.partition_logical;
        e.type_guid = dc::fs::parse_guid(kind->gpt_type).value_or(std::array<dc::u8, 16>{});
        pushed = plan.push(dub::PartitionOp::create(e));
    } else if (act == "delete") {
        pushed = plan.push(dub::PartitionOp::remove(number));
    } else if (act == "move") {
        auto value = dub::parse_partition_size(args[1], sector);
        if (!value.ok() || value.value() == 0) {
            note("deckcast-dub-cli: move needs a first sector, for example 64M or 131072s");
            return 1;
        }
        pushed = plan.push(dub::PartitionOp::move(number, value.value(), entry->sectors));
        warning = " Dub copies the data of the partition to its new place.";
    } else if (act == "resize" || act == "grow" || act == "shrink") {
        auto size = new_partition_size(ed, *disk, *entry, act, args.size() > 1 ? args[1] : std::string());
        if (!size.ok()) {
            return fail_with(size.error());
        }
        const auto& [sectors, limits] = size.value();
        pushed = plan.push(dub::PartitionOp::move(number, entry->first, sectors, limits.has_value()));
        warning =
            limits ? " Dub also makes the " + limits->file_system +
                         " file system larger or smaller. Make a copy of the data first: if the resize stops "
                         "(a power cut, a removed drive), the file system can be damaged."
                   : " The file system in it does not change (Dub can resize only FAT, exFAT, NTFS, ext2, ext3, ext4, "
                     "HFS+, XFS and Linux swap).";
    } else if (act == "copy") {
        dc::u64 first = 0;
        if (args.size() > 1) {
            auto value = dub::parse_partition_size(args[1], sector);
            if (!value.ok() || value.value() == 0) {
                note("deckcast-dub-cli: copy needs a first sector, for example 64M or 131072s");
                return 1;
            }
            first = value.value();
        }
        pushed = plan.push(dub::PartitionOp::copy(number, first));
        warning = " Dub copies the data of the partition to the new partition.";
    } else if (act == "erase") {
        auto mode = dub::parse_erase_mode(args.size() > 1 ? args[1] : "quick");
        if (!mode.ok()) {
            return fail_with(mode.error());
        }
        pushed = plan.push(dub::PartitionOp::erase(whole_drive ? 0 : number, mode.value()));
        warning = mode.value() == dub::EraseMode::signatures
                      ? " The data in the middle stays, and tools can find files in it."
                      : " The data cannot be recovered. On flash memory, the controller can keep old copies of "
                        "sectors.";
    } else if (act == "name" || act == "boot") {
        auto fields = *entry;
        if (act == "name") {
            fields.name = args[1];
        } else if (args[1] == "on" || args[1] == "off") {
            fields.bootable = args[1] == "on";
        } else {
            note("deckcast-dub-cli: boot takes on or off");
            return 1;
        }
        pushed = plan.push(dub::PartitionOp::change(number, fields));
    } else {
        auto kind = dc::fs::parse_volume_kind(args[1]);
        if (!kind.ok()) {
            return fail_with(kind.error());
        }
        dc::fs::FormatOptions options;
        options.kind = kind.value();
        options.label = o.partition_label;
        pushed = plan.push(dub::PartitionOp::format_as(number, options));
        warning = " All data on the partition is removed.";
    }
    if (!pushed.ok()) {
        return fail_with(pushed.error());
    }
    const std::string question = "Dub does this on " + o.partition_target + ": " + plan.operations().front().text +
                                 "." + warning +
                                 (plan.preview() ? " The new table:\n" + dub::partition_layout_text(*plan.preview())
                                                 : std::string(" The drive then has no partition table."));
    if (!(act == "new" && !o.partition_create.empty()) && !confirm_partition_change(o, question)) {
        return 1;
    }
    std::function<void(f64)> progress;
    if (!o.quiet && (act == "format" || act == "move" || act == "copy" || act == "erase" || act == "resize" ||
                     act == "grow" || act == "shrink")) {
        progress = [](f64 p) { std::fprintf(stderr, "\rWorking: %3.0f%%", p * 100.0); };
    }
    auto applied = plan.apply(ed, progress);
    if (progress) {
        std::fprintf(stderr, "\n");
    }
    if (!applied.ok()) {
        return fail_with(applied.error());
    }
    if (plan.preview()) {
        std::printf("%s", dub::partition_layout_text(*plan.preview()).c_str());
    } else {
        std::printf("The drive is erased. It has no partition table.\n");
    }
    return 0;
}

/// Runs the wipe command: opens the drive or the image for writes, plans the erase with the image browser (files and
/// folders, the deleted files of a scan, or the free space), asks (unless --yes), and writes the plan.
int run_wipe(const dub::cli::Options& o) {
    const auto fail_with = [](const dc::Error& e) {
        note("deckcast-dub-cli: " + e.message);
        return 1;
    };
    auto mode = dub::parse_erase_mode(o.wipe_mode);
    if (!mode.ok()) {
        return fail_with(mode.error());
    }
    auto editor = dub::PartitionEditor::open_target(o.wipe_target, dc::fs::DriveAccess::read_write);
    if (!editor.ok()) {
        return fail_with(editor.error());
    }
    auto& drive = editor.value().drive();
    dub::BrowseOptions options;
    options.partition = o.browse.partition;
    auto browser = dub::open_disk_browser(
        std::make_unique<dc::fs::RawDriveSource>(std::make_unique<dc::fs::BorrowedDrive>(drive)), options);
    if (!browser.ok()) {
        return fail_with(browser.error());
    }
    auto& b = *browser.value();
    dc::Result<dc::fs::ErasePlan> plan = dc::fs::ErasePlan{};
    std::string what;
    if (o.wipe_deleted) {
        dub::RecoverScan scan;
        scan.sessions = false;
        auto found = b.find_recoverable(scan);
        if (!found.ok()) {
            return fail_with(found.error());
        }
        std::vector<dc::usize> all(found.value().entries.size());
        for (dc::usize i = 0; i < all.size(); ++i) {
            all[i] = i;
        }
        plan = b.plan_recovered_erase(all);
        what = "the deleted files and folders that the scan found (" + std::to_string(all.size()) + ")";
    } else if (o.wipe_free_space) {
        plan = b.plan_free_space_erase();
        what = "the free space";
    } else {
        plan = b.plan_erase(o.wipe_paths);
        what =
            std::to_string(o.wipe_paths.size()) + (o.wipe_paths.size() == 1 ? " file or folder" : " files and folders");
    }
    if (!plan.ok()) {
        return fail_with(plan.error());
    }
    dc::u64 bytes = 0;
    for (const auto& r : plan.value().data) {
        bytes += r.length;
    }
    const bool ntfs = b.info().file_system == dub::BrowseFileSystem::ntfs;
    const std::string question =
        "Dub writes over " + what + " (" + dub::format_size(bytes) + ") on " + o.wipe_target + " with " +
        dub::to_string(mode.value()) +
        (o.wipe_paths.empty() ? std::string(".")
         : ntfs               ? std::string(". NTFS keeps the files and folders, with the new data.")
                              : std::string(", then deletes the files and folders and their names.")) +
        " The data cannot be recovered. On flash memory, the controller can keep old copies of sectors.";
    if (!confirm_partition_change(o, question)) {
        return 1;
    }
    browser.value().reset();
    std::function<void(f64)> progress;
    if (!o.quiet) {
        progress = [](f64 p) { std::fprintf(stderr, "\rWorking: %3.0f%%", p * 100.0); };
    }
    auto report = dub::write_erase_plan(drive, plan.value(), mode.value(), progress);
    if (progress) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        return fail_with(report.error());
    }
    const auto& r = report.value();
    /// Gives a count with its noun, for example "1 file" or "3 files".
    const auto count = [](dc::u64 n, const char* noun) { return std::to_string(n) + " " + noun + (n == 1 ? "" : "s"); };
    std::printf("Wrote over %s: %s and %s%s.\n", dub::format_size(r.overwritten).c_str(),
                count(r.files, "file").c_str(), count(r.folders, "folder").c_str(), r.removed ? ", now deleted" : "");
    for (const auto& k : r.kept) {
        std::printf("Not erased: %s\n", k.c_str());
    }
    return 0;
}

/// Gives the file that keeps the restore data of the mount block between "forensic-mode on" and "off".
std::filesystem::path forensic_state_file() {
    return dub::config_dir() / "forensic-mode.txt";
}

/// Reads the restore data of the state file, or empty text when there is no file.
std::string read_forensic_state() {
    std::ifstream in(forensic_state_file(), std::ios::binary);
    std::string data;
    std::getline(in, data);
    return data;
}

/// Runs the forensic-mode command. on: starts the mount block and keeps its restore data in the state file (macOS:
/// holds the block until Enter). off: puts back the settings from the state file, then removes it. status: tells
/// if the state file has restore data.
int run_forensic_mode(const dub::cli::Options& o) {
    const auto file = forensic_state_file();
    const std::string saved = read_forensic_state();
    if (o.forensic_action == "status") {
        if (!dc::fs::can_block_mounts()) {
            std::printf("This system cannot stop the mounts of drives\n");
        } else if (saved.empty()) {
            std::printf("Forensic mode is off\n");
        } else {
            std::printf("Forensic mode is on (%s)\n", saved.c_str());
        }
        return 0;
    }
    std::error_code ec;
    if (o.forensic_action == "off") {
        if (saved.empty()) {
            note("Forensic mode is off");
            return 0;
        }
        if (auto restored = dc::fs::restore_mount_block(saved); !restored.ok()) {
            note("deckcast-dub-cli: " + restored.error().message);
            return 1;
        }
        std::filesystem::remove(file, ec);
        note(
            "Forensic mode is off. The system mounts new drives again. On Windows, put a disk that stays offline "
            "online in Disk Management");
        return 0;
    }
    if (!saved.empty()) {
        note("Forensic mode is already on");
        return 0;
    }
    auto block = dc::fs::start_mount_block();
    if (!block.ok()) {
        note("deckcast-dub-cli: " + block.error().message);
        return 1;
    }
    const std::string restore = block.value()->restore_data();
    const char* method = dc::fs::mount_block_method_name(block.value()->method());
    if (restore.empty()) {
        // macOS: the block lives only while this process runs.
        note(std::string("Forensic mode is on (") + method +
             "). The system does not mount external drives that you connect now. Press Enter to stop");
        (void)std::getchar();
        (void)block.value()->stop();
        note("Forensic mode is off");
        return 0;
    }
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << restore << '\n';
    if (!out) {
        note("deckcast-dub-cli: Cannot write " + dc::path_to_utf8(file) +
             ". Turn the mode off with this restore data: " + restore);
    }
    note(std::string("Forensic mode is on (") + method +
         "). The system does not mount drives that you connect now. Drives that are mounted now stay mounted. Turn "
         "it off with: deckcast-dub-cli forensic-mode off");
    return 0;
}

/// Runs the volume command: finds the volume with the image browser (the partition of --partition), closes the
/// browser, asks before a delete (unless --yes), and applies the change (deckcast/dub/volume_change.hpp).
int run_volume(const dub::cli::Options& o) {
    const auto fail_with = [](const dc::Error& e) {
        note("deckcast-dub-cli: " + e.message);
        return 1;
    };
    dc::u64 offset = 0;
    dc::u64 bytes = 0;
    bool needs_check = false;
    {
        // The drive is open for reads only here, so that its volumes stay mounted and chkdsk can lock them.
        auto reader = dub::PartitionEditor::open_target(o.volume_target, dc::fs::DriveAccess::read_only);
        if (!reader.ok()) {
            return fail_with(reader.error());
        }
        dub::BrowseOptions options;
        options.partition = o.browse.partition;
        auto browser = dub::open_disk_browser(
            std::make_unique<dc::fs::RawDriveSource>(std::make_unique<dc::fs::BorrowedDrive>(reader.value().drive())),
            options);
        if (!browser.ok()) {
            return fail_with(browser.error());
        }
        if (!browser.value()->can_write()) {
            note(
                "deckcast-dub-cli: Dub changes files only on FAT, exFAT and NTFS of a USB drive, a memory card or a "
                "raw disk image");
            return 1;
        }
        offset = browser.value()->volume_offset();
        bytes = browser.value()->volume_bytes();
        auto needs = dc::fs::volume_needs_check(reader.value().drive(), offset, bytes);
        needs_check = needs.ok() && needs.value();
    }  // The drive closes before chkdsk and the writes.
    if (needs_check) {
        if (!o.volume_chkdsk) {
            note(
                "deckcast-dub-cli: Windows did not close this NTFS volume cleanly. Run the command again with "
                "--chkdsk (Windows, as an administrator) to repair it with chkdsk first");
            return 1;
        }
        auto checked = dc::fs::check_removable_volume(o.volume_target, offset);
        if (!checked.ok()) {
            return fail_with(checked.error());
        }
        if (!o.quiet) {
            std::printf("%s", checked.value().output.c_str());
        }
        if (!checked.value().repaired()) {
            note("deckcast-dub-cli: chkdsk could not repair " + checked.value().volume + " (exit code " +
                 std::to_string(checked.value().exit_code) + ")");
            return 1;
        }
    }
    auto editor = dub::PartitionEditor::open_target(o.volume_target, dc::fs::DriveAccess::read_write);
    if (!editor.ok()) {
        return fail_with(editor.error());
    }
    auto& drive = editor.value().drive();
    const auto& act = o.volume_action;
    dub::VolumeChange change;
    if (act == "add") {
        std::vector<std::filesystem::path> sources;
        for (const auto& a : o.volume_args) {
            sources.push_back(dc::path_from_utf8(a));
        }
        change = dub::volume_add(std::move(sources), o.volume_to, o.volume_replace);
        if (!o.quiet) {
            change.progress = [](f64 p) { std::fprintf(stderr, "\rCopying: %3.0f%%", p * 100.0); };
        }
    } else if (act == "mkdir") {
        change.kind = dub::VolumeChangeKind::make_folder;
        change.paths = o.volume_args;
    } else if (act == "rename") {
        change.kind = dub::VolumeChangeKind::rename;
        change.paths = {o.volume_args[0]};
        change.new_name = o.volume_args[1];
    } else {
        change.kind = dub::VolumeChangeKind::remove;
        change.paths = o.volume_args;
        const dc::usize n = o.volume_args.size();
        const std::string question =
            "Dub deletes " + std::to_string(n) + (n == 1 ? " file or folder" : " files and folders") + " on " +
            o.volume_target +
            ", with all files in the folders. The data stays in the free space until other files use it ('wipe' "
            "writes over it).";
        if (!confirm_partition_change(o, question)) {
            return 1;
        }
    }
    auto report = dub::apply_volume_change(drive, offset, bytes, change);
    if (change.progress) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        return fail_with(report.error());
    }
    const auto& r = report.value();
    /// Gives a count with its noun, for example "1 file" or "3 files".
    const auto count = [](dc::u64 n, const char* noun) { return std::to_string(n) + " " + noun + (n == 1 ? "" : "s"); };
    if (act == "add") {
        std::printf("Added %s and %s (%s).\n", count(r.files, "file").c_str(), count(r.folders, "folder").c_str(),
                    dub::format_size(r.bytes).c_str());
    } else if (act == "mkdir") {
        std::printf("Made %s.\n", count(r.folders, "folder").c_str());
    } else if (act == "rename") {
        std::printf("Renamed %s to %s.\n", o.volume_args[0].c_str(), o.volume_args[1].c_str());
    } else {
        std::printf("Deleted %s.\n",
                    (std::to_string(r.files) + (r.files == 1 ? " file or folder" : " files and folders")).c_str());
    }
    std::printf("%s free on the %s volume.\n", dub::format_size(r.free_bytes).c_str(), r.file_system.c_str());
    return 0;
}

/// Makes an image of another computer from files and folders (floppy make).
int run_floppy_make(const dub::cli::Options& o) {
    const auto* maker = dub::find_disk_maker(o.floppy_system);
    if (maker == nullptr) {
        note("deckcast-dub-cli: floppy make needs --system: amiga, acorn, c64, apple2 or cpm (see floppy systems)");
        return 1;
    }
    std::vector<std::filesystem::path> sources;
    for (const auto& a : o.floppy_args) {
        sources.push_back(dc::path_from_utf8(a));
    }
    auto files = dub::gather_disk_files(sources, maker->folders());
    if (!files.ok()) {
        note("deckcast-dub-cli: " + files.error().message);
        return 1;
    }
    dub::DiskMakeRequest request;
    request.format = o.floppy_format_given ? o.floppy_format : std::string();
    request.label = o.floppy_label;
    request.files = std::move(files).value();
    const auto count = request.files.size();
    if (auto made = dub::make_disk_image_file(*maker, request, o.floppy_image, o.settings.overwrite); !made.ok()) {
        note("deckcast-dub-cli: " + made.error().message +
             (made.error().code == dc::ErrorCode::conflict ? " (use --overwrite)" : ""));
        return made.error().code == dc::ErrorCode::conflict ? 2 : 1;
    }
    const auto* format = request.format.empty() ? maker->formats().data() : maker->find_format(request.format);
    note(dc::path_to_utf8(o.floppy_image) + ": " + std::string(maker->title()) + ", " +
         std::string(format->description) + ", " + std::to_string(count) +
         (count == 1 ? " file or folder" : " files and folders"));
    return 0;
}

/// Finds a title of a DVD project by its id or its name, or gives 0.
dc::u64 find_dvd_title(const dc::dvd::Project& project, const std::string& key) {
    for (const auto& t : project.titles) {
        if (std::to_string(t.id) == key || t.name == key) {
            return t.id;
        }
    }
    return 0;
}

/// Finds a menu of a DVD project by its id or its name, or gives 0.
dc::u64 find_dvd_menu(const dc::dvd::Project& project, const std::string& key) {
    for (const auto& m : project.menus) {
        if (std::to_string(m.id) == key || m.name == key) {
            return m.id;
        }
    }
    return 0;
}

/// Prints the menus, titles, playlists and scripts of a DVD project with their ids.
void print_dvd_project(const dc::dvd::Project& p) {
    std::printf("%s: %s, %s, %s\n", p.name.c_str(), p.standard == dc::dvd::VideoStandard::ntsc ? "NTSC" : "PAL",
                p.aspect == dc::dvd::Aspect::standard ? "4:3" : "16:9",
                p.disc == dc::dvd::DiscSize::dvd5 ? "DVD-5" : "DVD-9");
    for (const auto& m : p.menus) {
        dc::usize buttons = 0;
        for (const auto& page : m.pages) {
            buttons += dc::dvd::page_buttons(page).size();
        }
        std::printf("menu %llu  %s  %zu page(s), %zu button(s)\n", static_cast<unsigned long long>(m.id),
                    m.name.c_str(), m.pages.size(), buttons);
        if (const auto* start = p.find_script(m.start_script)) {
            std::printf("  start script %llu  %s\n", static_cast<unsigned long long>(start->id), start->name.c_str());
        }
    }
    for (const auto& t : p.titles) {
        std::printf("title %llu  %s  %zu clip(s)\n", static_cast<unsigned long long>(t.id), t.name.c_str(),
                    t.clips.size());
        for (const auto& c : t.chapters) {
            std::printf("  chapter %llu  %s  %s\n", static_cast<unsigned long long>(c.id),
                        dub::format_dvd_time(c.time).c_str(), c.name.c_str());
        }
    }
    for (const auto& l : p.playlists) {
        std::printf("playlist %llu  %s  %zu title(s)\n", static_cast<unsigned long long>(l.id), l.name.c_str(),
                    l.titles.size());
    }
    for (const auto& s : p.scripts) {
        std::printf("script %llu  %s  %zu command(s)\n", static_cast<unsigned long long>(s.id), s.name.c_str(),
                    s.commands.size());
    }
}

/// Runs dvd menu: sets the background, the music and the length of a menu from the options, then prints them. Gives
/// -1 when the project changed and must be saved, else the exit code.
int run_dvd_menu_action(const dub::cli::Options& o, dc::dvd::Project& project) {
    const dc::u64 id = find_dvd_menu(project, o.dvd_args[0]);
    auto* menu = project.find_menu(id);
    if (menu == nullptr) {
        note("deckcast-dub-cli: no menu " + o.dvd_args[0]);
        return 1;
    }
    const bool change = o.dvd_background || o.dvd_music || o.dvd_length;
    if (o.dvd_length) {
        if (auto ok = dub::set_dvd_menu_length(*menu, *o.dvd_length); !ok.ok()) {
            note("deckcast-dub-cli: " + ok.error().message);
            return 1;
        }
    }
    if (o.dvd_background) {
        menu->background = *o.dvd_background == "none" ? std::string() : *o.dvd_background;
    }
    if (o.dvd_music) {
        menu->music = *o.dvd_music == "none" ? std::string() : *o.dvd_music;
    }
    const bool moving = dub::dvd_is_video_file(menu->background);
    std::printf("menu %llu  %s\n  background %s%s\n  music %s\n  length %s\n", static_cast<unsigned long long>(id),
                menu->name.c_str(), menu->background.empty() ? "none" : menu->background.c_str(),
                moving ? " (video, loops)" : "", menu->music.empty() ? "none" : menu->music.c_str(),
                dub::dvd_menu_length_text(*menu).c_str());
    return change ? -1 : 0;
}

/// Runs the script actions of the dvd command: script (print or set), start-script and add-button. Gives -1 when
/// the project changed and must be saved, else the exit code.
int run_dvd_script_action(const dub::cli::Options& o, dc::dvd::Project& project) {
    namespace dvd = dc::dvd;
    const auto& act = o.dvd_action;
    const auto& args = o.dvd_args;
    if (act == "script") {
        if (args.size() == 1) {
            const auto* script = project.find_script(dub::find_dvd_script(project, args[0]));
            if (script == nullptr) {
                note("deckcast-dub-cli: no script " + args[0]);
                return 1;
            }
            std::printf("%s", dvd::script_to_text(*script).c_str());
            return 0;
        }
        std::string text;
        if (args[1] == "-") {
            text.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
        } else {
            std::ifstream in(args[1], std::ios::binary);
            if (!in) {
                note("deckcast-dub-cli: cannot open " + args[1]);
                return 1;
            }
            text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        auto id = dub::set_dvd_script(project, args[0], text);
        if (!id.ok()) {
            note("deckcast-dub-cli: " + id.error().message);
            return 1;
        }
        const auto* script = project.find_script(id.value());
        std::printf("script %llu  %s  %zu command(s)\n", static_cast<unsigned long long>(id.value()),
                    script->name.c_str(), script->commands.size());
        return -1;
    }
    const dc::u64 menu = find_dvd_menu(project, args[0]);
    if (menu == 0) {
        note("deckcast-dub-cli: no menu " + args[0]);
        return 1;
    }
    if (act == "start-script") {
        const dc::u64 script = args[1] == "none" ? 0 : dub::find_dvd_script(project, args[1]);
        if (script == 0 && args[1] != "none") {
            note("deckcast-dub-cli: no script " + args[1]);
            return 1;
        }
        project.find_menu(menu)->start_script = script;
        return -1;
    }
    std::string link_text;
    for (usize i = 1; i < args.size(); ++i) {
        link_text += (i > 1 ? " " : "") + args[i];
    }
    auto link = dvd::link_from_text(link_text);
    if (!link.ok()) {
        note("deckcast-dub-cli: " + link.error().message);
        return 1;
    }
    if (!project.link_valid(link.value())) {
        note("deckcast-dub-cli: the link goes to a part that is not in the project: " + link_text);
        return 1;
    }
    const std::string label = o.dvd_name.empty() ? dub::dvd_link_name(project, link.value()) : o.dvd_name;
    const dc::u64 button = dub::add_menu_button(project, menu, label, link.value());
    std::printf("button %llu  %s\n", static_cast<unsigned long long>(button), label.c_str());
    return -1;
}

/// Paints the menu pages with the plain painter of the engine (the program needs no window system, so it draws no
/// text: the window draws the labels), then encodes the titles and the menus and writes VIDEO_TS. Prints the plan, the
/// progress on the error stream and the written files.
int run_dvd_author(const dub::cli::Options& o, const dc::dvd::Project& project) {
    const auto base = o.dvd_project.parent_path();
    dub::PlainPagePainter painter(base);
    auto pages = dub::paint_dvd_pages(project, painter);
    if (!pages.ok()) {
        note("deckcast-dub-cli: " + pages.error().message);
        return 1;
    }
    dub::DvdAuthorOptions options;
    options.encode = {o.dvd_video_kbps, o.dvd_audio_kbps};
    options.keep_streams = o.dvd_keep_streams;
    /// Prints the stage and the part done on one line of the error stream.
    auto progress = [](const dub::DvdAuthorProgress& p) {
        static constexpr const char* kStages[] = {"Titles", "Menus", "VIDEO_TS"};
        const double part = p.total > 0 ? static_cast<double>(p.done) / static_cast<double>(p.total) : 0.0;
        std::fprintf(stderr, "\r%-8s %3.0f%%", kStages[static_cast<int>(p.stage)], part * 100.0);
    };
    auto report = dub::author_dvd_project(project, base, o.dvd_args[0], pages.value(), options, progress);
    std::fprintf(stderr, "\n");
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    const auto& r = report.value();
    std::printf("%zu title(s), %zu menu page(s), video %u kbit/s, %llu sectors (%.1f MB)\n", r.titles, r.menu_pages,
                r.video_kbps, static_cast<unsigned long long>(r.sectors),
                static_cast<double>(r.sectors) * 2048.0 / 1e6);
    for (const auto& file : r.files) {
        std::printf("%s\n", file.string().c_str());
    }
    if (o.dvd_keep_streams) {
        std::printf("Streams kept in %s\n", r.streams.string().c_str());
    }
    return 0;
}

/// Writes the ISO 9660 and UDF image of an authored DVD-Video folder, with the project name as the volume label and the
/// disc size of the project. Prints the progress on the error stream, then the sectors and the layer break.
int run_dvd_image(const dub::cli::Options& o, const dc::dvd::Project& project) {
    dub::DvdImageOptions options;
    options.label = dub::dvd_volume_label(project.name);
    options.disc = project.disc;
    /// Prints the part done on one line of the error stream.
    auto progress = [](dc::f64 part) { std::fprintf(stderr, "\rImage %3.0f%%", part * 100.0); };
    auto report = dub::make_dvd_image(o.dvd_args[0], o.dvd_args[1], options, progress);
    std::fprintf(stderr, "\n");
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    const auto& r = report.value();
    std::printf("%s: %s, %zu file(s), %llu sectors (%.1f MB)\n", r.image.string().c_str(), options.label.c_str(),
                r.files.size(), static_cast<unsigned long long>(r.sectors),
                static_cast<double>(r.sectors) * 2048.0 / 1e6);
    if (r.layer_break > 0) {
        std::printf("Layer break: %llu sectors on layer 0%s, %u sector(s) of padding\n",
                    static_cast<unsigned long long>(r.layer_break), r.cell_start ? " (cell start)" : "", r.padding);
    }
    return 0;
}

/// Runs dvd import: makes a new project from a VIDEO_TS folder, prints what it made and the notes, and gives the exit
/// code (2 when the import has notes, so a script can see that something was not kept).
int run_dvd_import(const dub::cli::Options& o) {
    /// Prints the part copied on one line of the error stream.
    auto progress = [](dc::u64 done, dc::u64 total) {
        if (total > 0 && (done % 512 == 0 || done == total)) {
            std::fprintf(stderr, "\rCopying the video: %3.0f%%",
                         100.0 * static_cast<double>(done) / static_cast<double>(total));
        }
    };
    auto report = dub::import_dvd_folder(o.dvd_args[0], o.dvd_project, progress);
    std::fprintf(stderr, "\n");
    if (!report.ok()) {
        note("deckcast-dub-cli: " + report.error().message);
        return 1;
    }
    const auto& r = report.value();
    std::printf("%s: %zu title(s), %zu menu(s), %.1f MB of video\n", o.dvd_project.string().c_str(), r.titles, r.menus,
                static_cast<double>(r.bytes) / 1e6);
    for (const auto& n : r.notes) {
        std::printf("note: %s\n", n.c_str());
    }
    return r.notes.empty() ? 0 : 2;
}

/// Runs one action of the dvd command on a project file, and saves the project when the action changed it.
int run_dvd(const dub::cli::Options& o) {
    namespace dvd = dc::dvd;
    const auto& act = o.dvd_action;
    const auto& args = o.dvd_args;
    auto fail_with = [](const dc::Error& e) {
        /// Prints the error and gives the exit code.
        note("deckcast-dub-cli: " + e.message);
        return 1;
    };
    dvd::Project project;
    if (act == "import") {
        return run_dvd_import(o);
    }
    if (act == "new") {
        if (std::filesystem::exists(o.dvd_project)) {
            note("deckcast-dub-cli: " + o.dvd_project.string() + " exists");
            return 1;
        }
        const std::string name = o.dvd_name.empty() ? o.dvd_project.stem().string() : o.dvd_name;
        project = dvd::new_project(name, o.dvd_standard == "pal" ? dvd::VideoStandard::pal : dvd::VideoStandard::ntsc,
                                   o.dvd_aspect == "16:9" ? dvd::Aspect::widescreen : dvd::Aspect::standard);
        project.disc = o.dvd_disc == "dvd9" ? dvd::DiscSize::dvd9 : dvd::DiscSize::dvd5;
    } else {
        auto read = dvd::read_project(o.dvd_project);
        if (!read.ok()) {
            return fail_with(read.error());
        }
        project = std::move(read.value());
    }
    if (act == "info") {
        print_dvd_project(project);
        return 0;
    }
    if (act == "check") {
        const auto issues = dvd::check_project(project);
        for (const auto& issue : issues) {
            std::printf("%s: %s\n", issue.severity == dvd::Severity::error ? "error" : "warning",
                        issue.message.c_str());
        }
        if (issues.empty()) {
            std::printf("No problems\n");
        }
        return dvd::has_errors(issues) ? 2 : 0;
    }
    if (act == "encode") {
        const dub::DvdEncodeOptions options{o.dvd_video_kbps, o.dvd_audio_kbps};
        auto plan = dub::plan_dvd_encode(project, o.dvd_project.parent_path(), args[0], options);
        if (!plan.ok()) {
            return fail_with(plan.error());
        }
        std::printf("%zu title(s), %s, video %u kbit/s, audio %u kbit/s\n", plan.value().titles.size(),
                    dub::format_dvd_time(plan.value().duration).c_str(), plan.value().format.video_kbps,
                    plan.value().format.audio_kbps);
        std::fflush(stdout);
        /// Prints the title and the part done on one line of the error stream.
        auto progress = [](const dub::DvdProjectProgress& p) {
            const double part = p.total > 0 ? static_cast<double>(p.done) / static_cast<double>(p.total) : 0.0;
            std::fprintf(stderr, "\rTitle %zu of %zu: %3.0f%%", std::min(p.title + 1, p.titles), p.titles,
                         part * 100.0);
        };
        auto outputs = dub::encode_dvd_plan(plan.value(), progress);
        std::fprintf(stderr, "\n");
        if (!outputs.ok()) {
            return fail_with(outputs.error());
        }
        for (const auto& out : outputs.value()) {
            std::printf("%s  %s  %lld frames\n", out.file.string().c_str(),
                        dub::format_dvd_time(out.report.duration).c_str(), static_cast<long long>(out.report.frames));
        }
        return 0;
    }
    if (act == "author") {
        return run_dvd_author(o, project);
    }
    if (act == "image") {
        return run_dvd_image(o, project);
    }
    if (act == "script" || act == "start-script" || act == "add-button" || act == "menu") {
        const int code = act == "menu" ? run_dvd_menu_action(o, project) : run_dvd_script_action(o, project);
        if (code >= 0) {
            return code;
        }
        if (auto written = dvd::write_project(o.dvd_project, project); !written.ok()) {
            return fail_with(written.error());
        }
        return 0;
    }
    const dc::u64 main_menu = project.menus.empty() ? 0 : project.menus.front().id;
    if (act == "add-title") {
        const std::filesystem::path video = args[0];
        const std::string name = o.dvd_name.empty() ? video.stem().string() : o.dvd_name;
        const dc::u64 id = dvd::add_video_title(project, name, video.string());
        if (main_menu != 0) {
            dub::add_menu_button(project, main_menu, name, {dvd::LinkKind::title, id});
        }
        std::printf("title %llu  %s\n", static_cast<unsigned long long>(id), name.c_str());
    } else if (act == "add-slideshow") {
        const std::string name = o.dvd_name.empty() ? std::string("Slideshow") : o.dvd_name;
        const dc::u64 id = dvd::add_slideshow(project, name, args);
        if (main_menu != 0) {
            dub::add_menu_button(project, main_menu, name, {dvd::LinkKind::title, id});
        }
        std::printf("title %llu  %s  %zu picture(s)\n", static_cast<unsigned long long>(id), name.c_str(), args.size());
    } else if (act == "add-chapter" || act == "scenes") {
        const dc::u64 title = find_dvd_title(project, args[0]);
        if (title == 0) {
            note("deckcast-dub-cli: no title " + args[0]);
            return 1;
        }
        if (act == "scenes") {
            const dc::u64 menu = dub::add_scene_menu(project, title);
            if (main_menu != 0) {
                dub::add_menu_button(project, main_menu, "Scenes", {dvd::LinkKind::menu, menu});
            }
            std::printf("menu %llu  %s\n", static_cast<unsigned long long>(menu),
                        project.find_menu(menu)->name.c_str());
        } else {
            const auto time = dub::parse_dvd_time(args[1]);
            if (!time) {
                note("deckcast-dub-cli: not a time: " + args[1]);
                return 1;
            }
            const dc::u64 chapter = dvd::add_chapter(project, title, *time, o.dvd_name);
            std::printf("chapter %llu  %s\n", static_cast<unsigned long long>(chapter),
                        dub::format_dvd_time(*time).c_str());
        }
    }
    if (auto written = dvd::write_project(o.dvd_project, project); !written.ok()) {
        return fail_with(written.error());
    }
    return 0;
}

/// Runs one action of the floppy command on an image, and saves the image when the action changed it.
int run_floppy(const dub::cli::Options& o) {
    const auto& act = o.floppy_action;
    const auto& args = o.floppy_args;
    if (act == "formats") {
        for (const auto& f : dc::fs::floppy_formats()) {
            std::printf("%-28s %8llu bytes  %u cylinders, %u heads, %u sectors\n", std::string(f.name).c_str(),
                        static_cast<unsigned long long>(f.bytes()), unsigned{f.cylinders}, unsigned{f.heads},
                        unsigned{f.sectors_per_track});
        }
        return 0;
    }
    auto fail_with = [](const dc::Error& e) {
        note("deckcast-dub-cli: " + e.message);
        return e.code == dc::ErrorCode::conflict ? 2 : 1;
    };
    if (act == "systems") {
        for (const auto* maker : dub::disk_makers()) {
            std::printf("%s: %s\n", std::string(maker->system()).c_str(), std::string(maker->title()).c_str());
            for (const auto& f : maker->formats()) {
                std::printf("  %-12s %-5s %s\n", std::string(f.name).c_str(), std::string(f.extension).c_str(),
                            std::string(f.description).c_str());
            }
            std::printf("  %s\n", std::string(maker->file_notes()).c_str());
        }
        return 0;
    }
    if (act == "make") {
        return run_floppy_make(o);
    }
    if (act == "adapters") {
        for (const auto& port : dub::list_floppy_adapters()) {
            std::printf("%s%s%s\n", port.path.c_str(), port.description.empty() ? "" : "  ", port.description.c_str());
        }
        for (const auto& drive : dub::list_system_floppy_drives()) {
            std::printf("%s  floppy drive (--device)\n", dub::describe_removable_drive(drive).c_str());
        }
        return 0;
    }
    if (act == "read" || act == "write") {
        return run_floppy_drive(o);
    }
    if (act == "batch") {
        return run_floppy_batch(o);
    }
    std::optional<dub::FloppyImage> image;
    if (act == "new") {
        std::error_code ec;
        if (std::filesystem::exists(o.floppy_image, ec) && !o.settings.overwrite) {
            note("deckcast-dub-cli: " + dc::path_to_utf8(o.floppy_image) + " is there already (use --overwrite)");
            return 2;
        }
        dc::fs::FloppyOptions options;
        options.label = o.floppy_label;
        options.volume_id = static_cast<dc::u32>(std::chrono::system_clock::now().time_since_epoch().count());
        auto made = dub::FloppyImage::create(o.floppy_format, options);
        if (!made.ok()) {
            return fail_with(made.error());
        }
        image.emplace(std::move(made).value());
    } else {
        auto opened = dub::FloppyImage::open(o.floppy_image);
        if (!opened.ok()) {
            return fail_with(opened.error());
        }
        image.emplace(std::move(opened).value());
    }
    dc::Result<void> done;
    if (act == "info") {
        const auto* format = image->format();
        note(std::string(format != nullptr ? format->name : std::string_view("Not a floppy size")) + ", " +
             (image->fat12() ? "FAT12" : "FAT16") + ", " + std::to_string(image->size()) + " bytes, " +
             std::to_string(image->free_bytes()) + " bytes free" +
             (image->label().empty() ? std::string() : ", label " + image->label()));
    } else if (act == "list") {
        auto listed = image->list(args.empty() ? std::string("/") : args.front());
        if (!listed.ok()) {
            return fail_with(listed.error());
        }
        print_floppy_folder(listed.value());
    } else if (act == "add") {
        for (const auto& source : args) {
            if (done = image->inject(dc::path_from_utf8(source), o.floppy_to, o.floppy_replace); !done.ok()) {
                break;
            }
        }
    } else if (act == "extract") {
        const auto to = o.out_given ? o.settings.output_dir : std::filesystem::current_path();
        if (args.empty()) {
            auto listed = image->list("/");
            if (!listed.ok()) {
                return fail_with(listed.error());
            }
            for (const auto& e : listed.value()) {
                if (done = image->extract("/" + e.name, to, o.settings.overwrite); !done.ok()) {
                    break;
                }
            }
        }
        for (const auto& path : args) {
            if (done = image->extract(path, to, o.settings.overwrite); !done.ok()) {
                break;
            }
        }
    } else if (act == "delete") {
        for (const auto& path : args) {
            if (done = image->remove(path); !done.ok()) {
                break;
            }
        }
    } else if (act == "rename") {
        done = image->rename(args[0], args[1]);
    } else if (act == "mkdir") {
        for (const auto& path : args) {
            if (done = image->make_folder(path); !done.ok()) {
                break;
            }
        }
    } else if (act == "label") {
        if (args.empty()) {
            note(image->label());
        } else {
            done = image->set_label(args.front());
        }
    } else if (act == "boot-load") {
        done = image->load_boot_sector(dc::path_from_utf8(args.front()));
    } else if (act == "boot-save") {
        done = image->save_boot_sector(dc::path_from_utf8(args.front()));
    } else if (act == "save") {
        std::error_code ec;
        const auto out = dc::path_from_utf8(args.front());
        if (std::filesystem::exists(out, ec) && !o.settings.overwrite) {
            note("deckcast-dub-cli: " + args.front() + " is there already (use --overwrite)");
            return 2;
        }
        done = image->save(out);
        return done.ok() ? 0 : fail_with(done.error());
    }
    if (!done.ok()) {
        return fail_with(done.error());
    }
    if (image->changed()) {
        if (auto saved = image->save(o.floppy_image); !saved.ok()) {
            return fail_with(saved.error());
        }
        if (!o.quiet) {
            note(dc::path_to_utf8(o.floppy_image) + ": " + std::to_string(image->free_bytes()) + " bytes free");
        }
    }
    return 0;
}

/// Parses the command line and runs the command.
int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    auto options = dub::cli::parse_options(args);
    if (!options.ok()) {
        note("deckcast-dub-cli: " + options.error().message);
        note("Run 'deckcast-dub-cli help' for the options.");
        return 1;
    }
    switch (options.value().command) {
        case dub::cli::Command::help: std::printf("%s", dub::cli::usage().c_str()); return 0;
        case dub::cli::Command::version: std::printf("%s", dc::format_about(dub::about_info()).c_str()); return 0;
        case dub::cli::Command::licenses: std::printf("%s", dc::format_notices(dub::about_info()).c_str()); return 0;
        case dub::cli::Command::list_drives:
            for (const auto& d : dc::cd::list_cd_drives()) {
                std::printf("%s\n", d.c_str());
            }
            return 0;
        case dub::cli::Command::info:
        case dub::cli::Command::copy:
        case dub::cli::Command::offset:
        case dub::cli::Command::rip: return run(options.value());
        case dub::cli::Command::sacd: return run_sacd(options.value());
        case dub::cli::Command::master: return run_master(options.value());
        case dub::cli::Command::cd_project: return run_cd_project(options.value());
        case dub::cli::Command::photocd: return run_photo_cd(options.value());
        case dub::cli::Command::photocd_make: return run_photo_cd_make(options.value());
        case dub::cli::Command::build: return run_build(options.value());
        case dub::cli::Command::burn: return run_burn(options.value());
        case dub::cli::Command::verify: return run_verify(options.value());
        case dub::cli::Command::drive: return run_drive(options.value());
        case dub::cli::Command::usb: return run_usb(options.value());
        case dub::cli::Command::scan: return run_scan(options.value());
        case dub::cli::Command::convert: return run_convert(options.value());
        case dub::cli::Command::read: return run_read(options.value());
        case dub::cli::Command::check_image: return run_check_image(options.value());
        case dub::cli::Command::files: return run_files(options.value());
        case dub::cli::Command::extract: return run_extract(options.value());
        case dub::cli::Command::checksum: return run_checksum(options.value());
        case dub::cli::Command::forensic: return run_forensic(options.value());
        case dub::cli::Command::forensic_verify: return run_forensic_verify(options.value());
        case dub::cli::Command::floppy: return run_floppy(options.value());
        case dub::cli::Command::dvd: return run_dvd(options.value());
        case dub::cli::Command::dsd: return dub::cli::run_dsd(options.value().dsd_args);
        case dub::cli::Command::dvda: return dub::cli::run_dvda(options.value().dvda_args);
        case dub::cli::Command::partition: return run_partition(options.value());
        case dub::cli::Command::wipe: return run_wipe(options.value());
        case dub::cli::Command::volume: return run_volume(options.value());
        case dub::cli::Command::forensic_mode: return run_forensic_mode(options.value());
        case dub::cli::Command::samples: return run_samples(options.value());
        case dub::cli::Command::menus: return run_menus(options.value());
        case dub::cli::Command::convert_audio: return run_convert_audio(options.value());
        case dub::cli::Command::media:
        case dub::cli::Command::erase: return run_media(options.value());
    }
    return 1;
}
