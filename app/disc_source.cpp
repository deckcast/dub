// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "disc_source.hpp"

#include <deckcast/base/types.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/data_burn.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/dub/cover_art.hpp>
#include <deckcast/dub/demo_disc.hpp>
#include <deckcast/dub/version.hpp>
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
#include <span>
#include <system_error>
#include <thread>
#include <vector>

namespace dc::dub::app {

namespace {

/// Rips the album, then the .cdg files of a CD+G disc. A failure of the .cdg files does not fail
/// the rip: the report keeps the error.
Result<RipReport> rip_album_and_cdg(cd::SectorReader& reader, RawSectorReader& raw, const LoadedDisc& disc,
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
        if (!online || loaded.disc.toc.audio_tracks().empty()) {
            return loaded;  // A disc with no audio is in none of the databases.
        }
        auto http = make_http();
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
        cd::DriveSectorReader reader(opened.value(), disc.c2 && settings.rip.use_c2);
        DriveRawReader raw(opened.value());
        return rip_album_and_cdg(reader, raw, disc, album, settings, events, cancel);
    }

    /// Opens the drive again and rips the image.
    Result<ImageReport> rip_image(const std::string& drive, const LoadedDisc& disc, const AlbumMetadata& album,
                                  const ImageSettings& settings, const std::function<void(f64)>& progress,
                                  const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        DriveRawReader raw(opened.value());
        return dub::rip_image(raw, disc.disc, album, settings, progress, cancel);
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
    Result<BurnReport> burn(const std::string& drive, const std::filesystem::path& cue, const BurnSettings& settings,
                            const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return burn_cue(opened.value(), cue, settings, progress, {}, cancel);
    }

    /// Opens the drive and writes the data image to its disc.
    Result<DataBurnResult> burn_data(const std::string& drive, const std::filesystem::path& image,
                                     const DataBurnSettings& settings, const std::function<void(f64)>& progress,
                                     const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return burn_data_image(opened.value(), image, settings, progress, {}, cancel);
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
        return read_drive_image(opened.value(), settings, progress, cancel);
    }

    /// Opens the drive and compares its disc with the CUE sheet.
    Result<DiscVerify> verify(const std::string& drive, const std::filesystem::path& cue,
                              const VerifySettings& settings, const std::function<void(f64)>& progress,
                              const std::atomic<bool>* cancel) override {
        auto opened = cd::Drive::open(drive);
        if (!opened.ok()) {
            return opened.error();
        }
        return verify_cue(opened.value(), cue, settings, CueBurnPlanOptions{}, progress, cancel);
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
};

/// Reads the sectors of the audio in memory: the demo "disc" after a demo write. Sectors after the
/// end fail.
class MemoryReader final : public cd::SectorReader {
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
    const auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    return lower(text).find(lower(words)) != std::string::npos;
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

/// The demo disc in a demo drive.
class DemoSource final : public DiscSource {
public:
    /// Keeps the delay of each read.
    explicit DemoSource(int delay_us) : delay_us_(delay_us) {}

    /// Gives one demo drive.
    std::vector<std::string> drives() override { return {"Demo drive"}; }

    /// Gives the demo disc. The demo has no AccurateRip data.
    Result<LoadedDisc> load(const std::string& /*drive*/, bool /*online*/) override {
        LoadedDisc loaded;
        loaded.disc = demo_disc_info();
        loaded.c2 = true;
        return loaded;
    }

    /// Rips the demo disc.
    Result<RipReport> rip(const std::string& /*drive*/, const LoadedDisc& disc, const AlbumMetadata& album,
                          const RipSettings& settings, const RipEvents& events,
                          const std::atomic<bool>* cancel) override {
        DemoSectorReader reader(delay_us_);
        return rip_album_and_cdg(reader, reader, disc, album, settings, events, cancel);
    }

    /// Rips an image of the demo disc.
    Result<ImageReport> rip_image(const std::string& /*drive*/, const LoadedDisc& disc, const AlbumMetadata& album,
                                  const ImageSettings& settings, const std::function<void(f64)>& progress,
                                  const std::atomic<bool>* cancel) override {
        DemoSectorReader reader(delay_us_);
        return dub::rip_image(reader, disc.disc, album, settings, progress, cancel);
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
    Result<BurnReport> burn(const std::string& /*drive*/, const std::filesystem::path& cue,
                            const BurnSettings& settings, const std::function<void(f64)>& progress,
                            const std::atomic<bool>* cancel) override {
        auto plan = read_cue_burn(cue, settings.plan, {}, cancel);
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
        BurnReport report;
        report.copies = 1;
        report.tracks = static_cast<int>(plan.value().layout.tracks.size());
        report.sectors = sectors;
        report.cd_text = plan.value().layout.cd_text.has_value();
        report.cdg = plan.value().layout.rw_subcode;
        report.notes = plan.value().notes;
        if (verify) {
            MemoryReader reader(written_);
            auto checked = verify_against(reader, plan.value().layout, burn_stream(plan.value(), cancel),
                                          settings.verify_with, {}, cancel);
            if (!checked.ok()) {
                return checked.error();
            }
            report.verified.push_back(std::move(checked).value());
        }
        return report;
    }

    /// Reads the data image as a write to a blank DVD+R (a DVD+R DL with a layer break) would, and gives the
    /// result of that write. With verify, the disc is the image, so the MD5 values agree.
    Result<DataBurnResult> burn_data(const std::string& /*drive*/, const std::filesystem::path& image,
                                     const DataBurnSettings& settings, const std::function<void(f64)>& progress,
                                     const std::atomic<bool>* cancel) override {
        auto opened = read_data_image(image);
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
            if (cancel != nullptr && cancel->load()) {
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
        auto built = build_data_image(session, progress, cancel);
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
        DemoSectorReader reader(delay_us_);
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
        return read_copy_image(from, settings, progress, cancel);
    }

    /// Compares the audio of the last demo write with the CUE sheet. Before a write with verify,
    /// the demo disc has no audio.
    Result<DiscVerify> verify(const std::string& /*drive*/, const std::filesystem::path& cue,
                              const VerifySettings& settings, const std::function<void(f64)>& progress,
                              const std::atomic<bool>* cancel) override {
        auto plan = read_cue_burn(cue, CueBurnPlanOptions{}, {}, cancel);
        if (!plan.ok()) {
            return plan.error();
        }
        if (written_.empty()) {
            return fail(ErrorCode::not_found, "The demo disc has no audio. Write it with Verify on first");
        }
        MemoryReader reader(written_);
        return verify_against(reader, plan.value().layout, burn_stream(plan.value(), cancel), settings, progress,
                              cancel);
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

private:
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

    MediaState media_{blank_demo_media()};
    std::filesystem::path last_session_;  ///< The image of the last session that the demo wrote.
    s32 last_start_{0};                   ///< The first sector of that session on the demo disc.
    std::vector<u8> written_;             ///< The audio of the last demo write with verify, from LBA 0.
    int delay_us_;
    std::optional<CoverArt> cover_;
};

}  // namespace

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

}  // namespace dc::dub::app
