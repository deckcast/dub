// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "disc_source.hpp"

#include <deckcast/dub/drive_browse.hpp>

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/data_burn.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/dub/disc_jobs.hpp>
#include <deckcast/dub/user_dirs.hpp>
#include <deckcast/dub/version.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/mount_block.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/net/http.hpp>
#include <deckcast/net/musicbrainz.hpp>
#include <deckcast/ui/image.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <span>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace dc::dub::app {

namespace {

/// Rips the album, then the .cdg files of a CD+G disc. A failure of the .cdg files does not fail
/// the rip: the report keeps the error.
Result<RipReport> rip_album_and_cdg(cd::DiscReader& reader, cd::DiscReader& raw, const LoadedDisc& disc,
                                    const AlbumMetadata& album, const RipSettings& settings, const RipEvents& events,
                                    const std::atomic<bool>* cancel) {
    auto report = rip_album(reader, disc.disc, album, settings, disc.accuraterip, events, cancel, disc.ctdb);
    if (!report.ok() || !disc.disc.cdg || !settings.write_cdg) {
        return report;
    }
    auto cdg = rip_cdg_files(raw, disc.disc, report.value(), settings, events.on_cdg_progress, cancel);
    if (cdg.ok()) {
        report.value().cdg = std::move(cdg).value();
    } else {
        report.value().cdg_error = cdg.error().message;
    }
    return report;
}

/// Makes an HTTP client over libcurl with the User-Agent of Dub.
std::unique_ptr<net::HttpClient> make_http() {
    net::CurlClientOptions options;
    options.user_agent = std::string(user_agent());
    return net::make_curl_client(options);
}

/// Makes a MusicBrainz client with the User-Agent of Dub.
net::MusicBrainzClient make_musicbrainz(net::HttpClient& http) {
    net::MusicBrainzOptions options;
    options.user_agent = std::string(user_agent());
    return net::MusicBrainzClient(http, options);
}

/// The sectors of the demo DVD-ROM.
constexpr s32 kDemoDvdSectors = 4096;

/// Gives the loaded disc of a DVD or a BD: one data track of sectors 2048-byte sectors from LBA 0.
LoadedDisc data_disc(u16 profile, s32 sectors) {
    LoadedDisc loaded;
    loaded.disc.profile = profile;
    cd::TocTrack track;
    track.number = 1;
    track.audio = false;
    loaded.disc.toc.tracks.push_back(track);
    loaded.disc.toc.leadout = sectors;
    loaded.disc.scan_note = "A DVD or a BD has no Q sub-channel";
    return loaded;
}

/// Reads the demo DVD-ROM: each byte of a sector is the low byte of its LBA, and some sectors fail.
class DemoDataReader final : public cd::DiscReader {
public:
    /// Keeps the sectors that fail and the delay of each read.
    DemoDataReader(std::vector<s32> unreadable, int delay_us)
        : unreadable_(std::move(unreadable)), delay_us_(delay_us) {}

    /// Fills each sector, or fails when the range has a sector that fails.
    Result<void> read_data(s32 lba, u32 count, std::span<u8> out) override {
        for (u32 i = 0; i < count; ++i) {
            const s32 at = lba + static_cast<s32>(i);
            if (std::find(unreadable_.begin(), unreadable_.end(), at) != unreadable_.end()) {
                return fail(ErrorCode::io, "Unrecovered read error at LBA " + std::to_string(at));
            }
            std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(i) * 2048, 2048, static_cast<u8>(at & 0xFF));
        }
        if (delay_us_ > 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(delay_us_));
        }
        return {};
    }

private:
    std::vector<s32> unreadable_;
    int delay_us_;
};

/// The CD drives of the system, with MusicBrainz and AccurateRip over libcurl.
class DriveSource final : public DiscSource {
public:
    /// Lists the drives.
    std::vector<std::string> drives() override { return cd::list_cd_drives(); }

    /// Opens the drive, reads the disc, then asks AccurateRip and CTDB.
    Result<LoadedDisc> load(const std::string& drive, bool online) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        // A DVD, a BD or a game disc has 2048-byte sectors only: Dub reads it to an ISO file.
        auto data = open_data_disc(opened.value());
        if (!data.ok()) {
            return data.error();
        }
        if (data.value()) {
            const auto& found = *data.value();
            auto loaded = data_disc(found.profile, found.sectors);
            loaded.name = found.name;
            if (!found.note.empty()) {
                loaded.notes.push_back(found.note);
            }
            return loaded;
        }
        auto disc = read_disc(opened.value());
        if (!disc.ok()) {
            return disc.error();
        }
        LoadedDisc loaded;
        loaded.disc = std::move(disc).value();
        loaded.c2 = drive_has_c2(opened.value(), loaded.disc.toc.tracks.front().lba);
        if (!loaded.disc.gaps_scanned) {
            loaded.notes.push_back(loaded.disc.scan_note);
        }
        if (loaded.disc.toc.audio_tracks().empty()) {
            return loaded;  // A disc with no audio is in none of the databases.
        }
        const auto http = online ? make_http() : nullptr;
        if (auto list = load_drive_offsets(http.get(), drive_offsets_file()); list.ok()) {
            loaded.listed_offset = drive_offset_of(list.value(), loaded.disc.drive).value_or(0);
        } else if (online) {
            loaded.notes.push_back("Drive offset list: " + list.error().message);
        }
        if (!online) {
            return loaded;
        }
        if (auto ctdb = fetch_ctdb(*http, loaded.disc.toc); ctdb.ok()) {
            loaded.ctdb = std::move(ctdb).value();
        } else {
            loaded.notes.push_back("CTDB: " + ctdb.error().message);
        }
        if (auto ar = fetch_accuraterip(*http, loaded.disc.accuraterip); ar.ok()) {
            loaded.accuraterip = std::move(ar).value();
        } else {
            loaded.notes.push_back("AccurateRip: " + ar.error().message);
        }
        return loaded;
    }

    /// Opens the drive again and rips with it.
    Result<RipReport> rip(const std::string& drive, const LoadedDisc& disc, const AlbumMetadata& album,
                          const RipSettings& settings, const RipEvents& events,
                          const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        cd::DriveReader reader(opened.value(), disc.c2 && settings.rip.use_c2);
        return rip_album_and_cdg(reader, reader, disc, album, settings, events, cancel);
    }

    /// Downloads the rows from CTDB.
    Result<std::vector<u8>> ctdb_parity(const cd::CtdbEntry& entry, int npar) override {
        auto http = make_http();
        return fetch_ctdb_parity(*http, entry, npar);
    }

    /// Reads the identifier in the settings folder.
    std::string ctdb_user() override { return ctdb_user_id(ctdb_user_id_file()); }

    /// Sends the form to CTDB.
    Result<CtdbSubmitOutcome> submit_ctdb(const cd::CtdbSubmission& submission) override {
        auto http = make_http();
        return dub::submit_ctdb(*http, submission);
    }

    /// Opens the drive and searches with a reader that does not correct the offset.
    Result<OffsetSearch> find_offset(const std::string& drive, const DiscInfo& disc) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        cd::DriveReader reader(opened.value(), false);
        auto http = make_http();
        return find_read_offset(*http, reader, disc, drive_offsets_file(), offset_votes_file());
    }

    /// Opens the drive again and reads the image.
    Result<CdReadReport> read_image(const std::string& drive, const LoadedDisc& disc, const AlbumMetadata& album,
                                    const CdReadSettings& settings, const ImageConvertProgress& progress,
                                    const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        cd::DriveReader raw(opened.value());
        return read_cd_image(raw, disc.disc, album, settings, progress, cancel);
    }

    /// Opens the drive and reads its DVD or BD to an ISO file.
    Result<DataReadReport> read_data_disc(const std::string& drive, s32 sectors, const DataReadSettings& settings,
                                          const std::function<void(f64)>& progress,
                                          const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        auto data = open_data_disc(opened.value());
        if (!data.ok()) {
            return data.error();
        }
        // The user could change the disc after load().
        if (!data.value() || data.value()->sectors != sectors) {
            return fail(ErrorCode::conflict, "The drive has a different disc. Read the disc again.");
        }
        auto with_facts = settings;
        with_facts.facts = data.value()->facts();
        return read_data_image(*data.value()->reader, sectors, with_facts, progress, cancel);
    }

    /// Asks MusicBrainz for the disc ID and the TOC.
    Result<std::vector<net::ReleaseInfo>> lookup_releases(const DiscInfo& disc) override {
        auto http = make_http();
        auto mb = make_musicbrainz(*http);
        return mb.lookup_disc(to_disc_toc(disc.toc));
    }

    /// Sends the search to MusicBrainz.
    Result<std::vector<net::ReleaseInfo>> search_releases(const net::ReleaseQuery& query) override {
        auto http = make_http();
        auto mb = make_musicbrainz(*http);
        return mb.search_releases(query);
    }

    /// Gets the release from MusicBrainz.
    Result<net::ReleaseInfo> fetch_release(const std::string& release_id) override {
        auto http = make_http();
        auto mb = make_musicbrainz(*http);
        return mb.release(release_id);
    }

    /// Downloads the small cover from the Cover Art Archive.
    Result<std::optional<CoverArt>> fetch_thumbnail(const std::string& release_id) override {
        auto http = make_http();
        return fetch_cover_art(*http, release_id, 250);
    }

    /// Downloads the cover of the release.
    Result<std::optional<CoverArt>> fetch_cover(const AlbumMetadata& album, bool online) override {
        if (!online || album.release_id.empty()) {
            return std::optional<CoverArt>{};
        }
        auto http = make_http();
        return fetch_cover_art(*http, album.release_id);
    }

    /// Opens the drive and writes the CUE sheet.
    Result<CueBurnReport> burn(const std::string& drive, const std::filesystem::path& cue,
                               const CueBurnSettings& settings, const std::function<void(f64)>& progress,
                               const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return CueBurnJob(opened.value(), cue, settings).run(fraction_control(progress, cancel));
    }

    /// Opens the drive and writes the data image to its disc.
    Result<DataBurnResult> burn_data(const std::string& drive, const std::filesystem::path& image,
                                     const DataBurnSettings& settings, const std::function<void(f64)>& progress,
                                     const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return DataBurnJob(opened.value(), image, settings).run(fraction_control(progress, cancel));
    }

    /// Opens the drive and writes the disc image to its CD.
    Result<ImageBurnReport> burn_disc_image(const std::string& drive, const std::filesystem::path& image,
                                            const ImageBurnSettings& settings, const std::function<void(f64)>& progress,
                                            const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return ImageBurnJob(opened.value(), image, settings).run(fraction_control(progress, cancel));
    }

    /// Opens the drive and adds the session.
    Result<SessionAppend> append_data(const std::string& drive, const DataBuildSettings& build,
                                      const DataBurnSettings& settings, const std::function<void(f64)>& progress,
                                      const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return append_data_session(opened.value(), build, settings, progress, cancel);
    }

    /// Opens the drive and reads its disc to an image.
    Result<CopyImage> read_copy(const std::string& drive, const CopySettings& settings,
                                const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return read_drive_image(opened.value(), settings, fraction_control(progress, cancel));
    }

    /// Opens the drive and compares its disc with the CUE sheet.
    Result<DiscVerify> verify(const std::string& drive, const std::filesystem::path& cue,
                              const VerifySettings& settings, const std::function<void(f64)>& progress,
                              const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return verify_cue(opened.value(), cue, settings, CueBurnPlanOptions{}, fraction_control(progress, cancel));
    }

    /// Opens the drive and the file system of its disc. The browser keeps the drive.
    Result<std::unique_ptr<ImageBrowser>> browse_disc(const std::string& drive, const BrowseOptions& options) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return open_drive_browser(std::make_unique<cd::Drive>(std::move(opened.value())), options);
    }

    /// Opens the drive and reads the state of its disc.
    Result<MediaState> media_state(const std::string& drive) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return read_media_state(opened.value());
    }

    /// Opens the drive and erases its CD-RW.
    Result<void> erase(const std::string& drive, bool full) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return erase_media(opened.value(), full);
    }

    /// Opens the tray.
    Result<void> eject(const std::string& drive) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return opened.value().eject(true);
    }

    /// Opens the drive and runs the tool.
    Result<std::vector<std::string>> drive_tool(const std::string& drive, const DriveToolRequest& request) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return run_drive_tool(opened.value(), request);
    }

    /// Lists the removable drives of the system.
    std::vector<fs::RemovableDrive> usb_drives() override { return fs::list_removable_drives(); }

    /// Stops the mount block, so that the settings of the system come back when Dub closes.
    ~DriveSource() override {
        if (block_) {
            (void)block_->stop();
        }
    }

    /// Makes a source with no mount block.
    DriveSource() = default;
    DriveSource(const DriveSource&) = delete;
    DriveSource& operator=(const DriveSource&) = delete;
    DriveSource(DriveSource&&) = delete;
    DriveSource& operator=(DriveSource&&) = delete;

    /// Gives the restore data of the mount block.
    std::string mount_block_restore_data() const override {
        const std::lock_guard lock(block_mutex_);
        return block_ ? block_->restore_data() : std::string{};
    }

    /// Calls dc::fs::restore_mount_block().
    Result<void> restore_mount_block(const std::string& restore_data) override {
        return fs::restore_mount_block(restore_data);
    }

    /// Tells if the system has chkdsk.
    bool can_check_usb_volumes() override { return fs::can_check_removable_volumes(); }

    /// Opens the drive and reads it into the image.
    Result<DriveImageResult> read_usb(const std::string& device, const std::filesystem::path& image,
                                      DriveImageFormat format, bool verify, const std::function<void(f64)>& progress,
                                      const std::atomic<bool>* cancel) override {
        return read_drive_device(device, {image, format, verify}, fraction_control(progress, cancel));
    }

protected:
    /// Opens the drive with dc::fs::open_removable_drive().
    Result<std::unique_ptr<fs::RawDrive>> do_open_usb(const std::string& device, fs::DriveAccess access) override {
        return fs::open_removable_drive(device, access);
    }

    /// Runs chkdsk with dc::fs::check_removable_volume().
    Result<fs::VolumeCheckReport> do_check_usb_volume(const std::string& device, u64 offset) override {
        return fs::check_removable_volume(device, offset);
    }

    /// Opens the drives and writes the image.
    Result<UsbWriteResult> do_write_usb(const std::filesystem::path& image, const std::vector<std::string>& devices,
                                        const UsbWriteSettings& settings, const std::function<void(f64)>& progress,
                                        const std::atomic<bool>* cancel) override {
        return write_usb_devices(image, devices, settings, fraction_control(progress, cancel));
    }

    /// Starts the mount block of the system, or stops it.
    Result<void> block_mounts(bool on) override {
        const std::lock_guard lock(block_mutex_);
        if (on) {
            if (block_) {
                return {};
            }
            auto started = fs::start_mount_block();
            if (!started.ok()) {
                return started.error();
            }
            block_ = std::move(started).value();
            return {};
        }
        if (!block_) {
            return {};
        }
        auto stopped = block_->stop();
        if (!stopped.ok()) {
            return stopped;
        }
        block_.reset();
        return {};
    }

private:
    mutable std::mutex block_mutex_;         ///< Guards block_.
    std::unique_ptr<fs::MountBlock> block_;  ///< The active mount block of forensic mode.
};

/// Reads the sectors of the audio in memory: the demo "disc" after a demo write. Sectors after the
/// end fail.
class MemoryReader final : public cd::DiscReader {
public:
    /// Keeps the audio, from LBA 0.
    explicit MemoryReader(const std::vector<u8>& audio) : audio_(audio) {}

    /// Copies the sectors.
    Result<void> read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> /*c2*/) override {
        const auto from = static_cast<usize>(lba) * 2352;
        const auto size = usize{count} * 2352;
        if (lba < 0 || from + size > audio_.size()) {
            return fail(ErrorCode::io, "The demo disc has no such sector");
        }
        std::copy_n(audio_.begin() + static_cast<std::ptrdiff_t>(from), size, audio.begin());
        return {};
    }

    /// Gives no C2 pointers.
    [[nodiscard]] bool has_c2() const noexcept override { return false; }

private:
    const std::vector<u8>& audio_;
};

/// Tells if a text has the words of a search, with no regard to case. An empty search fits each text.
bool contains_words(const std::string& text, const std::string& words) {
    return text::ascii_lower(text).find(text::ascii_lower(words)) != std::string::npos;
}

/// Makes the two demo releases of the demo album: the album, and a deluxe edition with other track titles. With
/// tracks, each has one CD medium with the tracks of the demo disc.
std::vector<net::ReleaseInfo> demo_releases(bool tracks) {
    const AlbumMetadata album = demo_album();
    std::vector<net::ReleaseInfo> out;
    for (int edition = 0; edition < 2; ++edition) {
        net::ReleaseInfo r;
        r.source = "musicbrainz";
        r.id = edition == 0 ? "demo-release-1" : "demo-release-2";
        r.artist = album.artist;
        r.title = album.title + (edition == 0 ? "" : " (Deluxe Edition)");
        r.date = edition == 0 ? "2026-01-16" : "2026-06-05";
        r.country = edition == 0 ? "XW" : "GB";
        r.label = "DeckCast Records";
        r.catalog_number = edition == 0 ? "DC-001" : "DC-001D";
        r.barcode = edition == 0 ? "0123456789012" : "0123456789029";
        net::MediumInfo medium;
        medium.position = 1;
        medium.format = "CD";
        medium.track_count = static_cast<int>(album.tracks.size());
        if (tracks) {
            for (const auto& t : album.tracks) {
                net::TrackInfo info;
                info.position = std::to_string(t.number);
                info.title = edition == 0 ? t.title : t.title + " (Remastered)";
                info.artist = t.artist;
                medium.tracks.push_back(std::move(info));
            }
            r.matched_medium = 0;
        }
        r.media.push_back(std::move(medium));
        out.push_back(std::move(r));
    }
    return out;
}

/// Reads the demo disc with damaged sectors: each read of such a sector gives the same wrong audio.
class DamagedReader final : public cd::DiscReader {
public:
    /// Keeps the damaged sectors and the delay of each read.
    DamagedReader(const std::vector<s32>& damaged, int delay_us) : damaged_(damaged), reader_(delay_us) {}

    /// Reads the good audio, then changes one sample of each damaged sector.
    Result<void> read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> c2) override {
        auto ok = reader_.read(lba, count, audio, c2);
        for (const s32 bad : damaged_) {
            if (ok.ok() && bad >= lba && bad < lba + static_cast<s32>(count)) {
                audio[static_cast<usize>(bad - lba) * cd::sector_bytes] ^= 0x55U;
            }
        }
        return ok;
    }

    /// Gives C2 pointers, as the demo drive does. They are always zero, so the damage does not show.
    [[nodiscard]] bool has_c2() const noexcept override { return true; }

private:
    const std::vector<s32>& damaged_;
    DemoDiscReader reader_;
};

/// The demo disc in a demo drive.
class DemoSource final : public DiscSource {
public:
    /// Keeps the delay of each read.
    explicit DemoSource(int delay_us) : delay_us_(delay_us) {}

    /// Puts the demo DVD-ROM in the demo drive, with sectors that fail on each read.
    void use_dvd(std::vector<s32> unreadable) {
        dvd_ = true;
        unreadable_ = std::move(unreadable);
    }

    /// Reads the demo DVD-ROM: each byte of a sector is its LBA, and the sectors of unreadable_ fail.
    Result<DataReadReport> read_data_disc(const std::string& /*drive*/, s32 sectors, const DataReadSettings& settings,
                                          const std::function<void(f64)>& progress,
                                          const std::atomic<bool>* cancel) override {
        DemoDataReader reader(unreadable_, delay_us_);
        return read_data_image(reader, sectors, settings, progress, cancel);
    }

    /// Gives the disc a CTDB entry, damaged sectors, and the offset of the drive in the drive offset list.
    void use_online(std::vector<s32> damaged, s32 listed_offset) {
        damaged_ = std::move(damaged);
        listed_offset_ = listed_offset;
    }

    /// Gives the rows of the repair data of the good audio.
    Result<std::vector<u8>> ctdb_parity(const cd::CtdbEntry& /*entry*/, int npar) override {
        if (!ctdb_sum_) {
            return fail(ErrorCode::not_found, "The demo has no CTDB data");
        }
        return ctdb_sum_->syndrome_bytes(npar, cd::ctdb_stride_words, 0);
    }

    /// Gives a fixed identifier.
    std::string ctdb_user() override { return "demo"; }

    /// Sends nothing.
    Result<CtdbSubmitOutcome> submit_ctdb(const cd::CtdbSubmission& /*submission*/) override {
        CtdbSubmitOutcome out;
        out.result.status = "success";
        return out;
    }

    /// Gives a made-up search whose key discs agree on +6 samples. It reads nothing.
    Result<OffsetSearch> find_offset(const std::string& /*drive*/, const DiscInfo& disc) override {
        OffsetSearch out;
        out.drive = cd::accuraterip_drive_name(disc.drive);
        out.listed = 6;
        out.key_disc = OffsetSearch::KeyDisc::checked;
        out.votes = {{6, 8, 24}};
        out.discs.votes = {{6, 16, 48}};
        out.discs.discs = 2;
        out.discs.decision = {true, 6, 16, 2};
        return out;
    }

    /// Gives one demo drive.
    std::vector<std::string> drives() override { return {"Demo drive"}; }

    /// Gives the demo disc, or the demo DVD-ROM. The demo has no AccurateRip data.
    Result<LoadedDisc> load(const std::string& /*drive*/, bool online) override {
        if (dvd_) {
            return data_disc(cd::profile::dvd_rom, kDemoDvdSectors);
        }
        LoadedDisc loaded;
        loaded.disc = demo_disc_info();
        loaded.c2 = true;
        if (online && listed_offset_) {
            loaded.listed_offset = listed_offset_;
            auto ctdb = make_ctdb(loaded.disc.toc);
            if (!ctdb.ok()) {
                return ctdb.error();
            }
            loaded.ctdb = std::move(ctdb).value();
        }
        return loaded;
    }

    /// Rips the demo disc.
    Result<RipReport> rip(const std::string& /*drive*/, const LoadedDisc& disc, const AlbumMetadata& album,
                          const RipSettings& settings, const RipEvents& events,
                          const std::atomic<bool>* cancel) override {
        DamagedReader reader(damaged_, delay_us_);
        DemoDiscReader raw(delay_us_);
        return rip_album_and_cdg(reader, raw, disc, album, settings, events, cancel);
    }

    /// Reads an image of the demo disc.
    Result<CdReadReport> read_image(const std::string& /*drive*/, const LoadedDisc& disc, const AlbumMetadata& album,
                                    const CdReadSettings& settings, const ImageConvertProgress& progress,
                                    const std::atomic<bool>* cancel) override {
        DemoDiscReader reader(delay_us_);
        return read_cd_image(reader, disc.disc, album, settings, progress, cancel);
    }

    /// Gives the two demo releases, with the tracks of the demo disc.
    Result<std::vector<net::ReleaseInfo>> lookup_releases(const DiscInfo& /*disc*/) override {
        return demo_releases(true);
    }

    /// Gives the demo releases whose artist or title has the words of the query, without their tracks.
    Result<std::vector<net::ReleaseInfo>> search_releases(const net::ReleaseQuery& query) override {
        std::vector<net::ReleaseInfo> out;
        for (auto& r : demo_releases(false)) {
            if (contains_words(r.artist, query.artist) && contains_words(r.title, query.title) &&
                (query.barcode.empty() || r.barcode == query.barcode)) {
                out.push_back(std::move(r));
            }
        }
        return out;
    }

    /// Gives the demo release with the ID.
    Result<net::ReleaseInfo> fetch_release(const std::string& release_id) override {
        for (auto& r : demo_releases(true)) {
            if (r.id == release_id) {
                return std::move(r);
            }
        }
        return fail(ErrorCode::not_found, "MusicBrainz has no release " + release_id);
    }

    /// Gives the demo cover for each release.
    Result<std::optional<CoverArt>> fetch_thumbnail(const std::string& /*release_id*/) override {
        return fetch_cover({}, true);
    }

    /// Gives the cover of the demo album: a PNG with the colours of the suite, made the first time.
    Result<std::optional<CoverArt>> fetch_cover(const AlbumMetadata& /*album*/, bool /*online*/) override {
        // The cover thread and the lookup worker can ask at the same time.
        const std::lock_guard lock(cover_mutex_);
        if (!cover_) {
            auto made = demo_cover();
            if (!made.ok()) {
                return made.error();
            }
            cover_ = std::move(made).value();
        }
        return std::optional<CoverArt>{*cover_};
    }

    /// Plans the CUE sheet as a real burn does, then reads its audio stream as a drive would and
    /// writes nothing. Each part of 75 sectors waits delay_us microseconds.
    Result<CueBurnReport> burn(const std::string& /*drive*/, const std::filesystem::path& cue,
                               const CueBurnSettings& settings, const std::function<void(f64)>& progress,
                               const std::atomic<bool>* cancel) override {
        auto plan = read_cue_burn(cue, settings.plan, JobControl({}, cancel));
        if (!plan.ok()) {
            return plan.error();
        }
        const s32 sectors = cd::layout_sectors(plan.value().layout);
        const bool verify = settings.verify && !settings.test_write;
        auto source = burn_stream(plan.value(), cancel);
        std::vector<u8> part(75 * 2352);
        written_.clear();
        for (s32 done = 0; done < sectors; done += 75) {
            const auto count = static_cast<usize>(std::min<s32>(75, sectors - done));
            if (auto read = source(std::span<u8>(part).first(count * 2352)); !read.ok()) {
                return read.error();
            }
            if (verify) {
                written_.insert(written_.end(), part.begin(), part.begin() + static_cast<std::ptrdiff_t>(count * 2352));
            }
            if (delay_us_ > 0) {
                std::this_thread::sleep_for(std::chrono::microseconds(delay_us_));
            }
            if (progress) {
                progress(static_cast<f64>(done + static_cast<s32>(count)) / static_cast<f64>(sectors));
            }
        }
        if (!settings.test_write) {
            media_.status = cd::DiscStatus::complete;
            media_.sessions = 1;
            media_.tracks = static_cast<int>(plan.value().layout.tracks.size());
            media_.used = sectors;
            media_.free = 0;
        }
        CueBurnReport report;
        report.copies = 1;
        report.tracks = static_cast<int>(plan.value().layout.tracks.size());
        report.sectors = sectors;
        report.cd_text = plan.value().layout.cd_text.has_value();
        report.cdg = plan.value().layout.rw_subcode;
        report.notes = plan.value().notes;
        if (verify) {
            MemoryReader reader(written_);
            auto checked = verify_against(reader, plan.value().layout, burn_stream(plan.value(), cancel),
                                          settings.verify_with, JobControl({}, cancel));
            if (!checked.ok()) {
                return checked.error();
            }
            report.verified.push_back(std::move(checked).value());
        }
        return report;
    }

    /// Reads each sector of the disc image as a write to a blank CD-R would, and gives the result of that write.
    /// With verify, the disc is the image, so the MD5 values of the data tracks agree.
    Result<ImageBurnReport> burn_disc_image(const std::string& /*drive*/, const std::filesystem::path& image,
                                            const ImageBurnSettings& settings, const std::function<void(f64)>& progress,
                                            const std::atomic<bool>* cancel) override {
        auto opened = fs::open_disc_image(image);
        if (!opened.ok()) {
            return opened.error();
        }
        auto info = read_burn_image(image);
        if (!info.ok()) {
            return info.error();
        }
        const auto& layout = info.value().layout;
        ImageBurnReport report;
        report.format = info.value().format;
        report.notes = info.value().notes;
        report.sessions = static_cast<int>(layout.sessions.size());
        report.tracks = static_cast<int>(layout.tracks.size());
        report.sectors = layout.tracks.back().end;
        s64 total = 0;
        for (const auto& t : layout.tracks) {
            total += t.end - t.pregap;
        }
        std::vector<u8> part(75 * 2352);
        cd::Md5 md5;
        s64 done = 0;
        for (const auto& t : layout.tracks) {
            for (s32 lba = t.pregap; lba < t.end; lba += 75) {
                if (is_cancelled(cancel)) {
                    return fail(ErrorCode::conflict, "The burn was cancelled");
                }
                const auto count = static_cast<u32>(std::min<s32>(75, t.end - lba));
                auto bytes = std::span<u8>(part).first(count * 2352U);
                if (auto read = opened.value()->read_raw(lba, count, bytes); !read.ok()) {
                    return read.error();
                }
                if (t.mode != fs::TrackMode::audio && lba >= t.start) {
                    md5.update(std::span<const u8>(bytes));
                }
                if (delay_us_ > 0) {
                    std::this_thread::sleep_for(std::chrono::microseconds(delay_us_));
                }
                done += count;
                if (progress) {
                    progress(static_cast<f64>(done) / static_cast<f64>(total));
                }
            }
        }
        if (!settings.test_write) {
            media_.status = settings.keep_open ? cd::DiscStatus::incomplete : cd::DiscStatus::complete;
            media_.sessions = report.sessions;
            media_.tracks = report.tracks;
            media_.used = report.sectors;
            media_.free = 0;
        }
        report.copies = 1;
        if (settings.verify && !settings.test_write) {
            DataVerify verify;
            for (const auto& t : layout.tracks) {
                verify.sectors += t.mode == fs::TrackMode::audio ? 0 : t.end - t.start;
            }
            verify.image_md5 = md5.finish_hex();
            verify.disc_md5 = verify.image_md5;
            report.verified.push_back(std::move(verify));
        }
        return report;
    }

    /// Reads the data image as a write to a blank DVD+R (a DVD+R DL with a layer break) would, and gives the
    /// result of that write. With verify, the disc is the image, so the MD5 values agree.
    Result<DataBurnResult> burn_data(const std::string& /*drive*/, const std::filesystem::path& image,
                                     const DataBurnSettings& settings, const std::function<void(f64)>& progress,
                                     const std::atomic<bool>* cancel) override {
        auto opened = disc_jobs::read_data_image(image);
        if (!opened.ok()) {
            return opened.error();
        }
        DataBurnResult result;
        result.image = std::move(opened).value();
        std::ifstream in(result.image.file, std::ios::binary);
        std::vector<u8> part(16 * cd::data_sector_bytes);
        cd::Md5 md5;
        const s64 sectors = result.image.sectors;
        for (s64 done = 0; done < sectors; done += 16) {
            if (is_cancelled(cancel)) {
                return fail(ErrorCode::conflict, "The burn was cancelled");
            }
            const auto bytes = static_cast<usize>(std::min<s64>(16, sectors - done)) * cd::data_sector_bytes;
            in.read(reinterpret_cast<char*>(part.data()), static_cast<std::streamsize>(bytes));
            if (in.gcount() != static_cast<std::streamsize>(bytes)) {
                return fail(ErrorCode::io, "Cannot read the image file");
            }
            md5.update(std::span<const u8>(part).first(bytes));
            if (delay_us_ > 0) {
                std::this_thread::sleep_for(std::chrono::microseconds(delay_us_));
            }
            if (progress) {
                progress(static_cast<f64>(done + 16) / static_cast<f64>(sectors));
            }
        }
        cd::DataBurnReport disc;
        disc.model = cd::WriteModel::sequential_plus;
        disc.sectors = static_cast<s32>((sectors + 15) / 16 * 16);
        disc.appendable = settings.keep_appendable;
        // A layer break makes the demo disc a DVD+R DL.
        disc.profile = settings.layer_break != 0 ? cd::profile::dvd_plus_r_dl : cd::profile::dvd_plus_r;
        disc.layer_break =
            settings.layer_break == kBalancedLayerBreak ? cd::balanced_layer_break(sectors) : settings.layer_break;
        result.discs.push_back(disc);
        result.copies = 1;
        if (settings.verify && !settings.test_write) {
            DataVerify verify;
            verify.sectors = sectors;
            verify.image_md5 = md5.finish_hex();
            verify.disc_md5 = verify.image_md5;
            result.verified.push_back(std::move(verify));
        }
        if (!settings.test_write) {
            media_.status = settings.keep_appendable ? cd::DiscStatus::incomplete : cd::DiscStatus::complete;
            media_.sessions = 1;
            media_.tracks = 1;
            media_.used = disc.sectors;
            media_.free = settings.keep_appendable ? kDemoCapacity - disc.sectors : 0;
            last_session_ = result.image.file;
            last_start_ = 0;
        }
        return result;
    }

    /// Adds a session to the demo disc: the last image that the demo wrote is the last session. The new session
    /// starts at the end of the used sectors.
    Result<SessionAppend> append_data(const std::string& drive, const DataBuildSettings& build,
                                      const DataBurnSettings& settings, const std::function<void(f64)>& progress,
                                      const std::atomic<bool>* cancel) override {
        if (media_.status != cd::DiscStatus::incomplete || last_session_.empty()) {
            return fail(ErrorCode::invalid_argument,
                        "The disc is not appendable. Write a disc and leave it open first.");
        }
        auto file = fs::FileSource::open(last_session_, 2048);
        if (!file.ok()) {
            return file.error();
        }
        // The old session is at last_start_ on the disc: the file source reads it from there.
        OffsetSource source(*file.value(), static_cast<u64>(last_start_));
        fs::IsoOptions options;
        options.session_start = static_cast<u64>(last_start_);
        auto volume = fs::open_iso9660(source, options);
        if (!volume.ok()) {
            return volume.error();
        }
        SessionAppend out;
        out.target.sessions = media_.sessions;
        out.target.last_session = last_start_;
        out.target.next_writable = media_.used;
        out.target.free = media_.free;
        out.target.label = volume.value().info().label;
        DataBuildSettings session = build;
        session.previous = &volume.value();
        session.session_start = static_cast<u64>(media_.used);
        auto built = DataBuildJob(session).run(fraction_control(progress, cancel));
        if (!built.ok()) {
            return built.error();
        }
        out.build = std::move(built).value();
        DataBurnSettings one = settings;
        one.copies = 1;
        auto written = burn_data(drive, out.build.image, one, {}, cancel);
        if (!written.ok()) {
            return written.error();
        }
        out.burn = std::move(written).value();
        out.burn.discs.front().start = out.target.next_writable;
        if (!settings.test_write) {
            media_.sessions = out.target.sessions + 1;
            media_.tracks = media_.sessions;
            media_.used = out.target.next_writable + static_cast<s32>(out.build.sectors);
            media_.free = settings.keep_appendable ? kDemoCapacity - media_.used : 0;
            last_start_ = out.target.next_writable;
        }
        return out;
    }

    /// Reads the demo disc to an image, with a Q sub-channel made from its TOC and pregaps.
    Result<CopyImage> read_copy(const std::string& /*drive*/, const CopySettings& settings,
                                const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) override {
        const DiscInfo info = demo_disc_info();
        DemoDiscReader reader(delay_us_);
        CopySource from;
        from.toc = info.toc;
        from.reader = &reader;
        from.raw = &reader;
        if (settings.cd_text) {
            from.cd_text = info.cd_text;
        }
        from.q = [info](s32 lba) -> Result<cd::QSubchannel> {
            const auto& tracks = info.toc.tracks;
            usize t = 0;
            while (t + 1 < tracks.size() &&
                   lba >= tracks[t + 1].lba - (t + 1 < info.pregaps.size() ? info.pregaps[t + 1] : 0)) {
                ++t;
            }
            cd::QSubchannel q;
            q.crc_ok = true;
            q.kind = cd::QKind::position;
            q.track = tracks[t].number;
            q.absolute = lba;
            q.index = lba < tracks[t].lba ? 0 : 1;
            q.relative = lba < tracks[t].lba ? tracks[t].lba - lba : lba - tracks[t].lba;
            return q;
        };
        return read_copy_image(from, settings, fraction_control(progress, cancel));
    }

    /// Compares the audio of the last demo write with the CUE sheet. Before a write with verify,
    /// the demo disc has no audio.
    Result<DiscVerify> verify(const std::string& /*drive*/, const std::filesystem::path& cue,
                              const VerifySettings& settings, const std::function<void(f64)>& progress,
                              const std::atomic<bool>* cancel) override {
        auto plan = read_cue_burn(cue, CueBurnPlanOptions{}, JobControl({}, cancel));
        if (!plan.ok()) {
            return plan.error();
        }
        if (written_.empty()) {
            return fail(ErrorCode::not_found, "The demo disc has no audio. Write it with Verify on first");
        }
        MemoryReader reader(written_);
        return verify_against(reader, plan.value().layout, burn_stream(plan.value(), cancel), settings,
                              fraction_control(progress, cancel));
    }

    /// Gives the state of the demo disc: a blank CD-RW at first, closed after a burn.
    Result<MediaState> media_state(const std::string& /*drive*/) override { return media_; }

    /// Makes the demo disc blank again after a wait of 100 reads.
    Result<void> erase(const std::string& /*drive*/, bool /*full*/) override {
        if (delay_us_ > 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(delay_us_ * 100));
        }
        media_ = blank_demo_media();
        return {};
    }

    /// Does nothing.
    Result<void> eject(const std::string& /*drive*/) override { return {}; }

    /// Opens the last data session that the demo wrote. The demo disc keeps only that session, so the files of an
    /// earlier session do not read.
    Result<std::unique_ptr<ImageBrowser>> browse_disc(const std::string& /*drive*/,
                                                      const BrowseOptions& options) override {
        if (last_session_.empty()) {
            return fail(ErrorCode::not_found, "The demo disc has no data session. Write a data disc first.");
        }
        if (options.session && *options.session != std::max(media_.sessions, 1)) {
            return fail(ErrorCode::unsupported, "The demo disc keeps only its last session");
        }
        auto file = fs::FileSource::open(last_session_, 2048);
        if (!file.ok()) {
            return file.error();
        }
        auto source = std::make_unique<OwnedOffsetSource>(std::move(file.value()), static_cast<u64>(last_start_));
        BrowseTrack track;
        track.session = std::max(media_.sessions, 1);
        track.sessions = track.session;
        track.track = std::max(media_.tracks, 1);
        track.start = static_cast<u64>(last_start_);
        track.end = source->block_count();
        track.disc = true;
        auto browser = open_source_browser(std::move(source), track, options);
        return browser;
    }

    /// Runs a tool on the demo writer: it has a tray with a lock, DVD region 2 with 4 changes, and the data of
    /// the last data session as its sectors. It has no BD-RE and no raw CD sectors.
    Result<std::vector<std::string>> drive_tool(const std::string& /*drive*/,
                                                const DriveToolRequest& request) override {
        if (auto checked = check_drive_tool(request); !checked.ok()) {
            return checked.error();
        }
        using Lines = std::vector<std::string>;
        switch (request.tool) {
            case DriveTool::info: {
                Lines lines{"Drive: DeckCast Demo Writer 1.0", "Disc: " + describe_media(media_),
                            "Media: CD-R, CD-RW, DVD+R, DVD+R DL, BD-R"};
                cd::DriveCapabilities caps;
                caps.read_cd_r = caps.read_cd_rw = caps.read_dvd_rom = caps.read_dvd_r = true;
                caps.write_cd_r = caps.write_cd_rw = caps.test_write = caps.write_dvd_r = true;
                caps.cd_da_commands = caps.accurate_stream = caps.c2_pointers = caps.rw_subchannel = true;
                caps.reads_isrc = caps.reads_upc = caps.lockable = caps.ejectable = true;
                caps.locked = tray_locked_;
                caps.loading_mechanism = 1;
                caps.buffer_kb = 2048;
                caps.write_speed_kbps = 7056;
                for (auto& line : describe_capabilities(caps)) {
                    lines.push_back(std::move(line));
                }
                lines.push_back(describe_region(region_));
                return lines;
            }
            case DriveTool::lock_tray: tray_locked_ = true; return Lines{"The tray is locked"};
            case DriveTool::unlock_tray: tray_locked_ = false; return Lines{"The tray is unlocked"};
            case DriveTool::rezero: return Lines{"The drive is at the start of the disc"};
            case DriveTool::sync_cache: return Lines{"The cache is written"};
            case DriveTool::read_speed:
                return Lines{request.value == 0 ? "The read speed is the maximum"
                                                : "The read speed is " + std::to_string(request.value) + " kB/s"};
            case DriveTool::close_track: return Lines{"Track " + std::to_string(request.value) + " is closed"};
            case DriveTool::close_session: return Lines{"The session is closed"};
            case DriveTool::close_disc:
                if (media_.status == cd::DiscStatus::empty) {
                    return fail(ErrorCode::conflict, "The disc is blank: there is nothing to close");
                }
                media_.status = cd::DiscStatus::complete;
                media_.free = 0;
                return Lines{"The disc is closed"};
            case DriveTool::show_region: return Lines{describe_region(region_)};
            case DriveTool::set_region:
                if (region_.user_changes == 0) {
                    return fail(ErrorCode::conflict, "The drive has no region changes left");
                }
                region_.region_mask = static_cast<u8>(~(1U << static_cast<unsigned>(request.value - 1)) & 0xFFU);
                --region_.user_changes;
                region_.type = region_.user_changes == 0 ? 3 : (region_.user_changes == 1 ? 2 : 1);
                return Lines{"The region is changed", describe_region(region_)};
            case DriveTool::format_bd_re:
            case DriveTool::format_bd_re_no_spare: return fail(ErrorCode::unsupported, "The demo disc is not a BD-RE");
            case DriveTool::view_sector: return demo_sector(static_cast<s64>(request.value));
            case DriveTool::view_raw_sector: return fail(ErrorCode::unsupported, "The demo disc has no raw CD sectors");
        }
        return fail(ErrorCode::invalid_argument, "Unknown drive tool");
    }

    /// Gives the two demo USB drives: a 64 MiB USB stick and an 8 MiB memory card.
    std::vector<fs::RemovableDrive> usb_drives() override {
        return {{"demo-usb-1", "DeckCast Demo Stick", fs::DriveBus::usb, kDemoUsbSizes[0], 512, {"/media/demo"}},
                {"demo-usb-2", "DeckCast Demo Card", fs::DriveBus::sd, kDemoUsbSizes[1], 512, {}}};
    }

    /// Writes the image to the demo drives in memory. The drives are made at the first write and keep their data.
    Result<UsbWriteResult> do_write_usb(const std::filesystem::path& image, const std::vector<std::string>& devices,
                                        const UsbWriteSettings& settings, const std::function<void(f64)>& progress,
                                        const std::atomic<bool>* cancel) override {
        std::vector<UsbTarget> targets;
        for (const auto& device : devices) {
            auto drive = demo_drive(device, false);
            if (!drive.ok()) {
                return drive.error();
            }
            targets.push_back({device, drive.value()});
        }
        return UsbWriteJob(image, targets, settings).run(fraction_control(progress, cancel));
    }

    /// Opens a demo drive. A drive that was never written gets an MBR and a FAT32 volume with one file first, so that
    /// the demo shows a drive as it comes from a shop. The access has no effect on a drive in memory.
    Result<std::unique_ptr<fs::RawDrive>> do_open_usb(const std::string& device, fs::DriveAccess /*access*/) override {
        auto drive = demo_drive(device, true);
        if (!drive.ok()) {
            return drive.error();
        }
        return std::unique_ptr<fs::RawDrive>(std::make_unique<fs::BorrowedDrive>(*drive.value()));
    }

    /// Gives "demo" while the demo mount block is on, so that a test sees the restore data in the settings.
    std::string mount_block_restore_data() const override { return demo_block_ ? "demo" : ""; }

    /// Accepts the demo restore data and empty data.
    Result<void> restore_mount_block(const std::string& restore_data) override {
        if (!restore_data.empty() && restore_data != "demo") {
            return fail(ErrorCode::invalid_argument, "Unknown mount block restore data: " + restore_data);
        }
        return {};
    }

    /// Records the demo mount block: the demo has no system settings to change.
    Result<void> block_mounts(bool on) override {
        demo_block_ = on;
        return {};
    }

    /// Tells that the demo has a check, so that the window can show it on any system.
    bool can_check_usb_volumes() override { return true; }

    /// Gives a clean result: a demo volume is never left dirty by a system.
    Result<fs::VolumeCheckReport> do_check_usb_volume(const std::string& device, u64 offset) override {
        auto drive = demo_drive(device, false);
        if (!drive.ok()) {
            return drive.error();
        }
        fs::VolumeCheckReport report;
        report.volume = device + " at byte " + std::to_string(offset);
        report.output = "The demo volume has no problems.\n";
        return report;
    }

    /// Reads a demo drive in memory into the image. A drive that was never written is zeros.
    Result<DriveImageResult> read_usb(const std::string& device, const std::filesystem::path& image,
                                      DriveImageFormat format, bool verify, const std::function<void(f64)>& progress,
                                      const std::atomic<bool>* cancel) override {
        auto drive = demo_drive(device, false);
        if (!drive.ok()) {
            return drive.error();
        }
        return DriveReadJob(*drive.value(), {image, format, verify}).run(fraction_control(progress, cancel));
    }

private:
    /// Gives a demo drive by its device name. A drive that does not exist yet is made: zeros, or with the format of
    /// format_demo_drive() when formatted is true. It fails with not_found for another name.
    Result<fs::MemoryDrive*> demo_drive(const std::string& device, bool formatted) {
        const usize index = device == "demo-usb-1" ? 0 : device == "demo-usb-2" ? 1 : kDemoUsbSizes.size();
        if (index == kDemoUsbSizes.size()) {
            return fail(ErrorCode::not_found, "There is no demo drive " + device);
        }
        if (!usb_[index]) {
            usb_[index] = std::make_unique<fs::MemoryDrive>(kDemoUsbSizes[index]);
            if (formatted) {
                if (auto made = format_demo_drive(*usb_[index]); !made.ok()) {
                    return made.error();
                }
            }
        }
        return usb_[index].get();
    }

    /// Puts an MBR with one FAT32 partition from sector 2048 on a demo drive, with the file README.TXT. A drive that
    /// is too small for FAT32 (the 8 MiB demo card) stays empty, as a card with no format.
    static Result<void> format_demo_drive(fs::RawDrive& drive) {
        constexpr u32 first = 2048;
        const u64 bytes = drive.size() - u64{first} * drive.sector_size();
        if (!fs::plan_fat32(bytes, drive.sector_size()).ok()) {
            return {};
        }
        const std::array<fs::MbrPartition, 1> parts{
            fs::MbrPartition{0x0C, false, first, static_cast<u32>(bytes / drive.sector_size())}};
        auto mbr = fs::make_mbr(parts, fs::no_bios_boot_code(), 0x44434153);
        if (!mbr.ok()) {
            return mbr.error();
        }
        if (auto written = drive.write(0, mbr.value()); !written.ok()) {
            return written;
        }
        static constexpr std::string_view kReadme = "This is the demo USB drive of DeckCast Dub.\r\n";
        fs::FatNode readme;
        readme.path = "README.TXT";
        readme.size = kReadme.size();
        readme.read = [](u64 offset, std::span<u8> out) -> Result<void> {
            std::copy_n(kReadme.begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
            return {};
        };
        fs::Fat32Options options;
        options.label = "DEMO STICK";
        options.hidden_sectors = first;
        auto volume = fs::write_fat32(drive, u64{first} * drive.sector_size(), bytes, {readme}, options);
        if (!volume.ok()) {
            return volume.error();
        }
        return {};
    }

    /// The sizes of the demo USB drives.
    static constexpr std::array<u64, 2> kDemoUsbSizes{u64{64} << 20, u64{8} << 20};

    /// Gives a blank 80-minute CD-RW.
    static MediaState blank_demo_media() {
        MediaState media;
        media.status = cd::DiscStatus::empty;
        media.erasable = true;
        media.capacity = 359849;
        media.free = media.capacity;
        return media;
    }

    /// The sectors of the demo DVD+R.
    static constexpr s32 kDemoCapacity = 2295104;

    /// A source that gives the blocks of a file at a block offset, as the disc has them.
    class OffsetSource final : public fs::BlockSource {
    public:
        /// Puts block 0 of the file at block offset.
        OffsetSource(fs::BlockSource& file, u64 offset) : file_(file), offset_(offset) {}
        /// Gives the block size of the file.
        [[nodiscard]] u32 block_size() const noexcept override { return file_.block_size(); }
        /// Gives the blocks up to the end of the file.
        [[nodiscard]] u64 block_count() const noexcept override { return offset_ + file_.block_count(); }
        /// Reads the blocks of the file; the blocks before the offset are zeros.
        Result<void> read(u64 first, u32 count, std::span<u8> out) override {
            if (first < offset_) {
                return fail(ErrorCode::invalid_argument, "The demo disc has no data before the last session");
            }
            return file_.read(first - offset_, count, out);
        }

    private:
        fs::BlockSource& file_;
        u64 offset_;
    };

    /// An OffsetSource that keeps its file.
    class OwnedOffsetSource final : public fs::BlockSource {
    public:
        /// Keeps the file and puts its block 0 at block offset.
        OwnedOffsetSource(std::unique_ptr<fs::BlockSource> file, u64 offset)
            : file_(std::move(file)), inner_(*file_, offset) {}
        /// Gives the block size of the file.
        [[nodiscard]] u32 block_size() const noexcept override { return inner_.block_size(); }
        /// Gives the blocks up to the end of the file.
        [[nodiscard]] u64 block_count() const noexcept override { return inner_.block_count(); }
        /// Reads the blocks of the file. See OffsetSource::read().
        Result<void> read(u64 first, u32 count, std::span<u8> out) override { return inner_.read(first, count, out); }

    private:
        std::unique_ptr<fs::BlockSource> file_;
        OffsetSource inner_;
    };

    /// Gives a sector of the demo disc: the data of the last data session, and zeros where the disc has no data.
    Result<std::vector<std::string>> demo_sector(s64 lba) {
        std::vector<u8> sector(cd::data_sector_bytes, 0);
        if (!last_session_.empty() && lba >= last_start_) {
            std::ifstream in(last_session_, std::ios::binary);
            in.seekg(static_cast<std::streamoff>((lba - last_start_) * static_cast<s64>(cd::data_sector_bytes)));
            in.read(reinterpret_cast<char*>(sector.data()), static_cast<std::streamsize>(sector.size()));
        }
        std::vector<std::string> lines{"Sector " + std::to_string(lba) + ": 2048 bytes"};
        for (auto& line : hex_dump(sector)) {
            lines.push_back(std::move(line));
        }
        return lines;
    }

    /// Gives the region state of the demo writer: region 2, 4 changes left.
    static cd::RegionState demo_region() {
        cd::RegionState region;
        region.type = 1;
        region.vendor_resets = 4;
        region.user_changes = 4;
        region.region_mask = 0xFD;
        region.rpc2 = true;
        return region;
    }

    /// Calculates the CTDB entry of the good audio, with its repair data.
    Result<cd::CtdbData> make_ctdb(const cd::Toc& toc) {
        const s32 first = toc.tracks[toc.audio_tracks().front()].lba;
        const auto sectors = static_cast<u32>(toc.audio_leadout() - first);
        std::vector<u8> audio(usize{sectors} * cd::sector_bytes);
        DemoDiscReader reader(0);
        if (auto ok = reader.read(first, sectors, audio, {}); !ok.ok()) {
            return ok.error();
        }
        ctdb_sum_.emplace(toc, true);
        ctdb_sum_->add(audio);
        cd::CtdbEntry entry;
        entry.id = 1;
        entry.confidence = 5;
        entry.toc = cd::ctdb_toc(toc);
        entry.crc32 = ctdb_sum_->disc_crc();
        entry.track_crcs = ctdb_sum_->track_crcs();
        entry.has_parity = true;
        entry.parity_url = "demo";
        entry.npar = 16;
        entry.stride = cd::ctdb_stride_words / 2;
        const auto words = ctdb_sum_->syndrome_bytes(entry.npar, 1);
        for (usize i = 0; i + 1 < words.size(); i += 2) {
            entry.syndrome.push_back(static_cast<u16>(words[i] | (words[i + 1] << 8U)));
        }
        cd::CtdbData data;
        data.found = true;
        data.entries.push_back(std::move(entry));
        return data;
    }

    MediaState media_{blank_demo_media()};
    std::filesystem::path last_session_;                   ///< The image of the last session that the demo wrote.
    s32 last_start_{0};                                    ///< The first sector of that session on the demo disc.
    bool tray_locked_{false};                              ///< The demo tray is locked.
    std::array<std::unique_ptr<fs::MemoryDrive>, 2> usb_;  ///< The demo USB drives, made at the first write.
    cd::RegionState region_{demo_region()};                ///< The DVD region of the demo writer.
    std::vector<u8> written_;  ///< The audio of the last demo write with verify, from LBA 0.
    int delay_us_;
    bool dvd_{false};                              ///< The demo drive has the demo DVD-ROM in place of the audio CD.
    std::vector<s32> unreadable_;                  ///< The sectors of the demo DVD-ROM that fail.
    std::vector<s32> damaged_;                     ///< The sectors of the demo CD that always give wrong audio.
    std::optional<s32> listed_offset_;             ///< The offset in the drive offset list. Set only with online data.
    std::optional<cd::CtdbAccumulator> ctdb_sum_;  ///< The CTDB sums of the good audio. Set only with online data.
    std::optional<CoverArt> cover_;
    std::mutex cover_mutex_;               ///< Guards cover_, which two threads can make.
    std::atomic<bool> demo_block_{false};  ///< The demo mount block is on.
};

}  // namespace

/// Refuses read_write in forensic mode, then calls do_open_usb().
Result<std::unique_ptr<fs::RawDrive>> DiscSource::open_usb(const std::string& device, fs::DriveAccess access) {
    if (access == fs::DriveAccess::read_write && forensic_mode()) {
        return fail(ErrorCode::unsupported, std::string(kForensicRefusal));
    }
    return do_open_usb(device, access);
}

/// Refuses the check in forensic mode (chkdsk /f writes its repairs), then calls do_check_usb_volume().
Result<fs::VolumeCheckReport> DiscSource::check_usb_volume(const std::string& device, u64 offset) {
    if (forensic_mode()) {
        return fail(ErrorCode::unsupported, std::string(kForensicRefusal));
    }
    return do_check_usb_volume(device, offset);
}

/// Refuses the write in forensic mode, then calls do_write_usb().
Result<UsbWriteResult> DiscSource::write_usb(const std::filesystem::path& image,
                                             const std::vector<std::string>& devices, const UsbWriteSettings& settings,
                                             const std::function<void(f64)>& progress,
                                             const std::atomic<bool>* cancel) {
    if (forensic_mode()) {
        return fail(ErrorCode::unsupported, std::string(kForensicRefusal));
    }
    return do_write_usb(image, devices, settings, progress, cancel);
}

/// Locks the writes before the mount block starts, and unlocks them after it stops, so that no write can come
/// between the two.
Result<void> DiscSource::set_forensic_mode(bool on) {
    if (on) {
        forensic_ = true;
        return block_mounts(true);
    }
    auto stopped = block_mounts(false);
    forensic_ = false;
    return stopped;
}

/// Opens the drive for reads only and gives its sectors to open_disk_browser().
Result<std::unique_ptr<ImageBrowser>> DiscSource::browse_usb(const std::string& device, const BrowseOptions& options) {
    auto opened = open_usb(device, fs::DriveAccess::read_only);
    if (!opened.ok()) {
        return opened.error();
    }
    return open_disk_browser(std::make_unique<fs::RawDriveSource>(std::move(opened).value()), options);
}

/// Draws rings of the suite colours on a dark ground, then reads the PNG file back as bytes.
Result<CoverArt> demo_cover() {
    constexpr int kSide = 320;
    ui::Image image;
    image.width = kSide;
    image.height = kSide;
    image.pixels.resize(static_cast<usize>(kSide) * kSide);
    // Signal orange, laser blue, stage mint, on-air red and tag amber: the track titles of the demo.
    const std::array<ui::Color, 5> rings{ui::Color::hex(0xFF5A1F), ui::Color::hex(0x4D8DFF), ui::Color::hex(0x2EE6A6),
                                         ui::Color::hex(0xFF3B5C), ui::Color::hex(0xFFC21A)};
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            const f32 dx = static_cast<f32>(x) - kSide * 0.5F;
            const f32 dy = static_cast<f32>(y) - kSide * 0.5F;
            const f32 r = std::sqrt(dx * dx + dy * dy);
            const auto ring = static_cast<usize>(r / 26.0F);
            const bool line = ring < rings.size() && std::fmod(r, 26.0F) < 14.0F;
            image.pixels[static_cast<usize>(y) * kSide + static_cast<usize>(x)] =
                line ? rings[ring] : ui::Color::hex(0x0E0F13);
        }
    }
    const auto file = std::filesystem::temp_directory_path() / "deckcast-dub-demo-cover.png";
    if (auto ok = ui::write_png(image, file); !ok.ok()) {
        return ok.error();
    }
    std::ifstream in(file, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    std::error_code ec;
    std::filesystem::remove(file, ec);
    const auto* p = reinterpret_cast<const std::byte*>(bytes.data());
    return CoverArt{"image/png", {p, p + bytes.size()}};
}

/// Makes the drive source.
std::unique_ptr<DiscSource> make_drive_source() {
    return std::make_unique<DriveSource>();
}

/// Makes the demo source.
std::unique_ptr<DiscSource> make_demo_source(int delay_us) {
    return std::make_unique<DemoSource>(delay_us);
}

/// Makes the demo source with the CTDB entry and the damage.
std::unique_ptr<DiscSource> make_demo_online_source(std::vector<s32> damaged, s32 listed_offset) {
    auto source = std::make_unique<DemoSource>(0);
    source->use_online(std::move(damaged), listed_offset);
    return source;
}

/// Makes the demo source with the demo DVD-ROM.
std::unique_ptr<DiscSource> make_demo_dvd_source(int delay_us, std::vector<s32> unreadable) {
    auto source = std::make_unique<DemoSource>(delay_us);
    source->use_dvd(std::move(unreadable));
    return source;
}

}  // namespace dc::dub::app
