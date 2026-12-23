// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Where the window program gets its discs: the CD drives of the system, or the demo disc.
/// The functions that read a disc run on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/accuraterip_db.hpp>
#include <deckcast/dub/cd_copy.hpp>
#include <deckcast/dub/ctdb.hpp>
#include <deckcast/dub/cue_burn.hpp>
#include <deckcast/dub/data_burn.hpp>
#include <deckcast/dub/data_session.hpp>
#include <deckcast/dub/disc.hpp>
#include <deckcast/dub/disc_image.hpp>
#include <deckcast/dub/disc_read.hpp>
#include <deckcast/dub/disc_verify.hpp>
#include <deckcast/dub/drive_image.hpp>
#include <deckcast/dub/drive_offset.hpp>
#include <deckcast/dub/drive_tools.hpp>
#include <deckcast/dub/image_browse.hpp>
#include <deckcast/dub/image_burn.hpp>
#include <deckcast/dub/media_state.hpp>
#include <deckcast/dub/rip_session.hpp>
#include <deckcast/dub/usb_write.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/net/metadata.hpp>
#include <deckcast/net/musicbrainz.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub::app {

/// The facts of a disc and its data from the internet.
struct LoadedDisc {
    DiscInfo disc;                               ///< The disc facts. Its CD-TEXT is the first album data.
    std::optional<AccurateRipData> accuraterip;  ///< The AccurateRip data, when the download worked.
    std::optional<cd::CtdbData> ctdb;            ///< The CTDB data, when the lookup worked.
    /// The read offset of the drive from the AccurateRip drive offset list: 0 when the drive is not in the list, or
    /// nothing when there is no list.
    std::optional<s32> listed_offset;
    bool c2{false};                  ///< True when the drive gives C2 error pointers.
    std::vector<std::string> notes;  ///< Problems that did not stop the read, for the status bar.
};

/// Gives drives, reads discs and rips them.
class DiscSource {
public:
    /// Frees the source.
    virtual ~DiscSource() = default;

    /// Gives the device names of the drives.
    [[nodiscard]] virtual std::vector<std::string> drives() = 0;

    /// Reads the disc in a drive, and with online, its AccurateRip and CTDB data. It does not look up the album:
    /// see lookup_releases().
    [[nodiscard]] virtual Result<LoadedDisc> load(const std::string& drive, bool online) = 0;

    /// Finds the MusicBrainz releases of a disc from its TOC (the disc ID, then the TOC), best match first, with
    /// their tracks. It fails with not_found when MusicBrainz knows no such disc. It runs on a worker thread.
    [[nodiscard]] virtual Result<std::vector<net::ReleaseInfo>> lookup_releases(const DiscInfo& disc) = 0;

    /// Searches the MusicBrainz releases by artist, title, barcode or catalogue number. The results have no tracks:
    /// see fetch_release(). It runs on a worker thread.
    [[nodiscard]] virtual Result<std::vector<net::ReleaseInfo>> search_releases(const net::ReleaseQuery& query) = 0;

    /// Gets one MusicBrainz release with its media and tracks. It runs on a worker thread.
    [[nodiscard]] virtual Result<net::ReleaseInfo> fetch_release(const std::string& release_id) = 0;

    /// Gets a small front cover (250 pixels wide) of a release, to tell the releases apart. A release with no
    /// cover gives nothing. It runs on a worker thread.
    [[nodiscard]] virtual Result<std::optional<CoverArt>> fetch_thumbnail(const std::string& release_id) = 0;

    /// Rips the disc in a drive with the rip engine and checks it against AccurateRip and CTDB. See
    /// rip_album(). For a CD+G disc it also writes the .cdg files when RipSettings::write_cdg is set,
    /// and puts their result in the report.
    [[nodiscard]] virtual Result<RipReport> rip(const std::string& drive, const LoadedDisc& disc,
                                                const AlbumMetadata& album, const RipSettings& settings,
                                                const RipEvents& events, const std::atomic<bool>* cancel) = 0;

    /// Gets the first npar rows of the CTDB repair data of an entry, for RipSettings::ctdb_parity. See
    /// fetch_ctdb_parity().
    [[nodiscard]] virtual Result<std::vector<u8>> ctdb_parity(const cd::CtdbEntry& entry, int npar) = 0;
    /// Gives the CTDB identifier of this installation, for RipSettings::ctdb_user_id. See dub::ctdb_user_id().
    [[nodiscard]] virtual std::string ctdb_user() = 0;
    /// Sends the submission of a good rip to CTDB. Call it only when the user agreed. See dub::submit_ctdb().
    [[nodiscard]] virtual Result<CtdbSubmitOutcome> submit_ctdb(const cd::CtdbSubmission& submission) = 0;
    /// Finds the read offset of a drive with its disc and the drive offset list. See find_read_offset().
    [[nodiscard]] virtual Result<OffsetSearch> find_offset(const std::string& drive, const DiscInfo& disc) = 0;

    /// Reads the disc in a drive to a disc image of a container (Read mode). See read_cd_image().
    [[nodiscard]] virtual Result<CdReadReport> read_image(const std::string& drive, const LoadedDisc& disc,
                                                          const AlbumMetadata& album, const CdReadSettings& settings,
                                                          const ImageConvertProgress& progress,
                                                          const std::atomic<bool>* cancel) = 0;

    /// Reads the DVD or BD in a drive to an ISO file of sectors 2048-byte sectors, with software retries. See
    /// read_data_image().
    [[nodiscard]] virtual Result<DataReadReport> read_data_disc(const std::string& drive, s32 sectors,
                                                                const DataReadSettings& settings,
                                                                const std::function<void(f64)>& progress,
                                                                const std::atomic<bool>* cancel) = 0;

    /// Gets the front cover of the album: from the Cover Art Archive for a MusicBrainz release when
    /// online is true. An album with no cover gives nothing. It runs on a worker thread.
    [[nodiscard]] virtual Result<std::optional<CoverArt>> fetch_cover(const AlbumMetadata& album, bool online) = 0;

    /// Writes an audio CD from a CUE sheet in a drive. See burn_cue(). Each call writes one disc: the
    /// page asks for the next disc itself.
    [[nodiscard]] virtual Result<BurnReport> burn(const std::string& drive, const std::filesystem::path& cue,
                                                  const BurnSettings& settings,
                                                  const std::function<void(f64)>& progress,
                                                  const std::atomic<bool>* cancel) = 0;
    /// Writes a data image (.iso or .udf) to the disc in a drive. See burn_data_image(). Each call
    /// writes one disc: the page asks for the next disc itself.
    [[nodiscard]] virtual Result<DataBurnResult> burn_data(const std::string& drive, const std::filesystem::path& image,
                                                           const DataBurnSettings& settings,
                                                           const std::function<void(f64)>& progress,
                                                           const std::atomic<bool>* cancel) = 0;
    /// Writes a disc image with all its sessions and tracks to the CD in a drive. See burn_image(). Each call
    /// writes one disc: the page asks for the next disc itself.
    [[nodiscard]] virtual Result<ImageBurnReport> burn_disc_image(const std::string& drive,
                                                                  const std::filesystem::path& image,
                                                                  const ImageBurnSettings& settings,
                                                                  const std::function<void(f64)>& progress,
                                                                  const std::atomic<bool>* cancel) = 0;
    /// Adds a session to the appendable disc in a drive: builds the image of the new session with the files of the
    /// last session at build.output, then writes it. See append_data_session().
    [[nodiscard]] virtual Result<SessionAppend> append_data(const std::string& drive, const DataBuildSettings& build,
                                                            const DataBurnSettings& settings,
                                                            const std::function<void(f64)>& progress,
                                                            const std::atomic<bool>* cancel) = 0;

    /// Reads the audio CD in a drive to an image (copy.bin and copy.cue) in the temporary folder of
    /// the settings, for Copy CD. See read_drive_image(). The page writes the copies from copy.cue.
    [[nodiscard]] virtual Result<CopyImage> read_copy(const std::string& drive, const CopySettings& settings,
                                                      const std::function<void(f64)>& progress,
                                                      const std::atomic<bool>* cancel) = 0;
    /// Compares the disc in a drive with a CUE sheet. See verify_cue().
    [[nodiscard]] virtual Result<DiscVerify> verify(const std::string& drive, const std::filesystem::path& cue,
                                                    const VerifySettings& settings,
                                                    const std::function<void(f64)>& progress,
                                                    const std::atomic<bool>* cancel) = 0;
    /// Reads the state of the writable disc in a drive. See read_media_state().
    [[nodiscard]] virtual Result<MediaState> media_state(const std::string& drive) = 0;
    /// Erases the CD-RW in a drive: the table of contents, or with full the whole disc. See erase_media().
    [[nodiscard]] virtual Result<void> erase(const std::string& drive, bool full) = 0;
    /// Opens the tray of a drive.
    [[nodiscard]] virtual Result<void> eject(const std::string& drive) = 0;
    /// Opens the file system of the disc in a drive for Explore › Files. See open_drive_browser().
    [[nodiscard]] virtual Result<std::unique_ptr<ImageBrowser>> browse_disc(const std::string& drive,
                                                                            const BrowseOptions& options) = 0;
    /// Runs one drive tool on a drive and gives the lines of its result. See run_drive_tool().
    [[nodiscard]] virtual Result<std::vector<std::string>> drive_tool(const std::string& drive,
                                                                      const DriveToolRequest& request) = 0;
    /// Lists the removable drives that Burn › USB drive can write. See dc::fs::list_removable_drives().
    [[nodiscard]] virtual std::vector<fs::RemovableDrive> usb_drives() = 0;
    /// Opens a removable drive for its sectors. With DriveAccess::read_only the volumes of the drive stay mounted;
    /// with read_write they are unmounted first. See dc::fs::open_removable_drive(). In forensic mode read_write
    /// fails with unsupported.
    [[nodiscard]] Result<std::unique_ptr<fs::RawDrive>> open_usb(const std::string& device, fs::DriveAccess access);
    /// Tells if check_usb_volume() can run on this system (Windows; the demo source too).
    [[nodiscard]] virtual bool can_check_usb_volumes() = 0;
    /// Runs chkdsk on the volume that starts at a byte offset of a removable drive. No handle of the drive may be
    /// open. See dc::fs::check_removable_volume(). chkdsk repairs the volume, so it fails in forensic mode.
    [[nodiscard]] Result<fs::VolumeCheckReport> check_usb_volume(const std::string& device, u64 offset);
    /// Opens the file system of a removable drive for Explore › Files, for reads only: the volumes of the drive stay
    /// mounted. It opens the drive with open_usb(), then calls open_disk_browser().
    [[nodiscard]] Result<std::unique_ptr<ImageBrowser>> browse_usb(const std::string& device,
                                                                   const BrowseOptions& options);
    /// Writes an image to removable drives from the first sector, and verifies them. See write_usb_devices(). It
    /// fails in forensic mode.
    [[nodiscard]] Result<UsbWriteResult> write_usb(const std::filesystem::path& image,
                                                   const std::vector<std::string>& devices,
                                                   const UsbWriteSettings& settings,
                                                   const std::function<void(f64)>& progress,
                                                   const std::atomic<bool>* cancel);
    /// Reads a whole removable drive into an image file. See read_drive_device().
    [[nodiscard]] virtual Result<DriveImageResult> read_usb(const std::string& device,
                                                            const std::filesystem::path& image, DriveImageFormat format,
                                                            bool verify, const std::function<void(f64)>& progress,
                                                            const std::atomic<bool>* cancel) = 0;

    /// Turns forensic mode on or off. On: the source refuses all writes to removable drives (open_usb() with
    /// read_write, write_usb() and check_usb_volume()), then it asks the system not to mount new drives (see
    /// dc::fs::start_mount_block()). Off: it stops the mount block, then permits writes again. The write lock
    /// changes also when the mount block fails: the error tells that the system can still mount drives (on) or that
    /// its settings did not come back (off). It can ask for a password (Linux) and run diskpart (Windows), so call it
    /// on a worker thread.
    [[nodiscard]] Result<void> set_forensic_mode(bool on);
    /// Tells if forensic mode is on. Any thread can call it.
    [[nodiscard]] bool forensic_mode() const noexcept { return forensic_.load(); }
    /// Gives the restore data of the active mount block (see dc::fs::MountBlock::restore_data()), or empty text.
    [[nodiscard]] virtual std::string mount_block_restore_data() const = 0;
    /// Puts back the mount settings of the system from the restore data of a run of Dub that did not stop
    /// forensic mode. See dc::fs::restore_mount_block().
    [[nodiscard]] virtual Result<void> restore_mount_block(const std::string& restore_data) = 0;

protected:
    /// Opens a removable drive. open_usb() calls it after the forensic mode check.
    [[nodiscard]] virtual Result<std::unique_ptr<fs::RawDrive>> do_open_usb(const std::string& device,
                                                                            fs::DriveAccess access) = 0;
    /// Runs chkdsk. check_usb_volume() calls it after the forensic mode check.
    [[nodiscard]] virtual Result<fs::VolumeCheckReport> do_check_usb_volume(const std::string& device, u64 offset) = 0;
    /// Writes an image to removable drives. write_usb() calls it after the forensic mode check.
    [[nodiscard]] virtual Result<UsbWriteResult> do_write_usb(const std::filesystem::path& image,
                                                              const std::vector<std::string>& devices,
                                                              const UsbWriteSettings& settings,
                                                              const std::function<void(f64)>& progress,
                                                              const std::atomic<bool>* cancel) = 0;
    /// Starts (on) or stops (off) the mount block of the system. set_forensic_mode() calls it.
    [[nodiscard]] virtual Result<void> block_mounts(bool on) = 0;

private:
    std::atomic<bool> forensic_{false};
};

/// The message of a write that forensic mode refuses.
inline constexpr std::string_view kForensicRefusal =
    "Forensic mode is on, so Dub does not write to drives. Turn it off in Tools › Forensic mode";

/// Makes the cover of the demo album: a PNG image of 320 by 320 pixels.
[[nodiscard]] Result<CoverArt> demo_cover();

/// Makes the source of the CD drives of the system.
[[nodiscard]] std::unique_ptr<DiscSource> make_drive_source();

/// Makes the source of the demo disc. Each read of the demo rip waits delay_us microseconds.
[[nodiscard]] std::unique_ptr<DiscSource> make_demo_source(int delay_us);

/// Makes a demo source with online data for the demo disc: CTDB has an entry with repair data, and the drive offset
/// list has the drive with listed_offset. The sectors of damaged always give the same wrong audio, so that a rip needs
/// the CTDB repair. submit_ctdb() sends nothing and gives "success".
[[nodiscard]] std::unique_ptr<DiscSource> make_demo_online_source(std::vector<s32> damaged, s32 listed_offset = 0);

/// Makes a demo source with a DVD-ROM of 4096 sectors in its drive, in place of the demo audio CD. Each
/// part of a read waits delay_us microseconds. The sectors in unreadable fail on each read.
[[nodiscard]] std::unique_ptr<DiscSource> make_demo_dvd_source(int delay_us, std::vector<s32> unreadable = {});

}  // namespace dc::dub::app
