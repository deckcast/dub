// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The main window of DeckCast Dub: the frame (see shell.hpp) and, on the Copy › CD or DVD page,
/// the drive, the album fields, the track table, the rip settings, the Rip button and the progress. The disc reads and
/// the rip run on a worker thread; their results come back to the UI thread through the post function.

#include <deckcast/base/about.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/album.hpp>
#include <deckcast/dub/disc_read.hpp>
#include <deckcast/dub/rip_catalog.hpp>
#include <deckcast/dub/rip_session.hpp>
#include <deckcast/ui/ui.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "app_settings.hpp"
#include "burn_page.hpp"
#include "cd_audio_page.hpp"
#include "checksum_page.hpp"
#include "convert_audio_page.hpp"
#include "convert_image_page.hpp"
#include "data_disc_page.hpp"
#include "disc_source.hpp"
#include "dvd_audio_page.hpp"
#include "dvd_page.hpp"
#include "explore_files_page.hpp"
#include "floppy_page.hpp"
#include "folder_page.hpp"
#include "forensic_page.hpp"
#include "partition_page.hpp"
#include "photo_cd_make_page.hpp"
#include "photo_cd_page.hpp"
#include "sacd_master_page.hpp"
#include "sacd_page.hpp"
#include "shell.hpp"
#include "usb_page.hpp"
#include "vcd_page.hpp"

namespace dc::dub::app {

/// Opens a database. It runs on the database thread.
using CatalogOpener = std::function<Result<std::unique_ptr<RipCatalog>>()>;

/// Opens a catalog in a private SQLite database in memory: the demo mode uses it, so the demo does
/// not change the library of the user.
[[nodiscard]] Result<std::unique_ptr<RipCatalog>> memory_catalog();

/// Opens a catalog in a SQLite database file. "Choose database file..." uses it.
[[nodiscard]] Result<std::unique_ptr<RipCatalog>> file_catalog(const std::filesystem::path& file);

/// What the library step of a rip did, for the notice.
struct LibraryOutcome {
    bool ok{false};    ///< True when all files are in the library and the rip is recorded.
    std::string text;  ///< One line for the notice, for example "Library: 8 new tracks in deckcast.sqlite."
};

/// The widgets and the logic of the main window.
class MainWindow {
public:
    /// The states of the window.
    enum class State {
        idle,     ///< No disc is loaded.
        reading,  ///< The worker reads a disc.
        ready,    ///< A disc is loaded. The user can rip it.
        ripping,  ///< The worker rips the disc.
    };

    /// Builds the widgets into the root, and reads the disc in the first drive. No database is
    /// connected. shared_catalog opens the shared DeckCast library; when it is empty, the dialog
    /// disables that choice. With ask_database, the window shows the database dialog at once.
    MainWindow(ui::Root& root, Poster post, std::unique_ptr<DiscSource> source, AppSettings settings,
               std::filesystem::path settings_path, CatalogOpener shared_catalog = {}, bool ask_database = false);

    /// Stops the worker and saves the settings.
    ~MainWindow();

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    /// Sets the data of the About box. The "About" button of the header shows it.
    void set_about(dc::AboutInfo about) { about_ = std::move(about); }

    /// Shows the About box: the version, the repository, the licence and the third-party components.
    void show_about();

    /// Sets the function that File › Quit and Ctrl+Q call. Without it, Quit does nothing.
    void set_quit(std::function<void()> quit) { quit_ = std::move(quit); }

    /// Shows a page: the start page, or a sub-tab of Create, Copy or Burn.
    void show_page(Page page);

    /// Gives the frame of the window: the menus, the tabs and the rail.
    [[nodiscard]] Shell& shell() noexcept { return *shell_; }
    /// Gives the settings of the window.
    [[nodiscard]] const AppSettings& settings() const noexcept { return settings_; }
    /// Gives the disc source.
    [[nodiscard]] DiscSource& source() noexcept { return *source_; }
    /// Gives the Copy › SACD image page.
    [[nodiscard]] SacdPage& sacd_page() noexcept { return *sacd_page_; }
    /// Gives the Convert › Disc image page.
    [[nodiscard]] ConvertImagePage& convert_image_page() noexcept { return *convert_image_page_; }
    /// Gives the Explore › Checksums page.
    [[nodiscard]] ChecksumPage& checksum_page() noexcept { return *checksum_page_; }
    /// Gives the Explore › Files page.
    [[nodiscard]] ExploreFilesPage& explore_files_page() noexcept { return *explore_files_page_; }
    /// Gives the Create › Audio CD page.
    [[nodiscard]] CdAudioPage& cd_audio_page() noexcept { return *cd_audio_page_; }
    /// Gives the Create › Floppy page.
    [[nodiscard]] FloppyPage& floppy_page() noexcept { return *floppy_page_; }
    /// Gives the Explore › Forensic image page.
    [[nodiscard]] ForensicPage& forensic_page() noexcept { return *forensic_page_; }
    /// Gives the Explore › Partitions page.
    [[nodiscard]] PartitionPage& partition_page() noexcept { return *partition_page_; }
    /// Gives the Convert › Audio files page.
    [[nodiscard]] ConvertAudioPage& convert_audio_page() noexcept { return *convert_audio_page_; }
    /// Gives the Copy › Photo CD page.
    [[nodiscard]] PhotoCdPage& photo_cd_page() noexcept { return *photo_cd_page_; }
    /// Gives the Burn › Disc or floppy page.
    [[nodiscard]] BurnPage& burn_page() noexcept { return *burn_page_; }
    /// Gives the Create › Folder page.
    [[nodiscard]] FolderPage& folder_page() noexcept { return *folder_page_; }
    /// Gives the Create › DVD-Video menus page.
    [[nodiscard]] DvdPage& dvd_page() noexcept { return *dvd_page_; }
    /// Gives the Create › Video CD page.
    [[nodiscard]] VcdPage& vcd_page() noexcept { return *vcd_page_; }
    /// Gives the Create › SACD master page.
    [[nodiscard]] SacdMasterPage& sacd_master_page() noexcept { return *sacd_master_page_; }
    /// Gives the Create › DVD-Audio page.
    [[nodiscard]] DvdAudioPage& dvd_audio_page() noexcept { return *dvd_audio_page_; }
    /// Gives the Burn › USB drive page.
    [[nodiscard]] UsbPage& usb_page() noexcept { return *usb_page_; }
    /// Gives the Create › Data disc page.
    [[nodiscard]] DataDiscPage& data_disc_page() noexcept { return *data_disc_page_; }
    /// Gives the Create › Photo CD page.
    [[nodiscard]] PhotoCdMakePage& photo_cd_make_page() noexcept { return *photo_cd_make_page_; }

    /// Reads the disc in the selected drive again.
    void read_disc();

    /// Rips the disc with the settings of the window.
    void start_rip();

    /// Stops the rip at the next block.
    void cancel();

    /// Waits until the worker stops. The screenshot mode and the tests use it.
    void wait_for_worker();

    /// Shows the dialog "Connect to a database?": the shared DeckCast library, a database file, no
    /// database, and Disconnect when a database is connected.
    void show_database_dialog();

    /// Shows the dialog "File manager menus": the items that are installed, and Add menus and Remove menus.
    void show_menus_dialog();

    /// Opens a database on the database thread. The old database stays until the new one is open.
    void connect_database(CatalogOpener open);

    /// Closes the database. The window then works with the files only.
    void disconnect_database();

    /// Shows the folder dialog for the output folder.
    void choose_output_folder();

    /// Sets the output folder, as a choice in the folder dialog does.
    void set_output_folder(const std::filesystem::path& folder);

    /// Waits until the cover thread stops. The tests use it.
    void wait_for_cover();

    /// Turns forensic mode on or off on the forensic thread: the write lock of the source and the mount block of the
    /// system. The window shows the result in a notice, in the menu and in the header.
    void set_forensic_mode(bool on);

    /// Waits until the forensic thread stops. The tests use it.
    void wait_for_forensic();

    /// Tells that Dub runs without administrator rights because the user said no in the UAC prompt at the start,
    /// or the restart failed (the message of the error, or empty text for a no).
    void show_no_admin(const std::string& error);

    /// Gives the cover view next to the track table.
    [[nodiscard]] const ui::ImageView& cover_view() const noexcept { return *cover_view_; }
    /// Gives the model of the track table.
    [[nodiscard]] const ui::TableModel& track_model() const noexcept;

    /// Waits until the database thread stops. The tests use it.
    void wait_for_database();

    /// Gives the name of the connected database, or an empty text when no database is connected.
    [[nodiscard]] const std::string& database_name() const noexcept { return database_name_; }

    /// Gives the text on the right of the status bar: the disc facts and the database.
    [[nodiscard]] const std::string& status_right() const noexcept { return status_->right(); }

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }

    /// Gives the album data, with the edits of the user.
    [[nodiscard]] const AlbumMetadata& album() const noexcept { return album_; }

    /// Looks up the disc online from its TOC on the worker thread. One release fills the fields at once; more than
    /// one opens the release list.
    void look_up_online();

    /// Finds the read offset of the drive on the worker thread, with the disc and the drive offset list, then shows the
    /// result in a dialog that can put the offset in the field.
    void find_read_offset();

    /// Puts a read offset in the field and in the settings, as a choice of the user.
    void set_read_offset(int samples);

    /// Gives the result of the last offset search, if it ran.
    [[nodiscard]] const std::optional<OffsetSearch>& last_offset_search() const noexcept { return offset_search_; }

    /// Shows the dialog "Search for a release": artist, title, barcode and catalogue number.
    void show_search_dialog();

    /// Searches the releases online on the worker thread, then opens the release list.
    void search_online(const net::ReleaseQuery& query);

    /// Puts the release at an index of the last lookup or search into the fields. A release from a search gets its
    /// tracks first, on the worker thread.
    void use_release(usize index);

    /// Puts the CD-TEXT of the disc into the fields again, or empty fields when the disc has none.
    void use_cd_text();

    /// Gives the releases of the last lookup or search.
    [[nodiscard]] const std::vector<net::ReleaseInfo>& candidates() const noexcept { return candidates_; }

    /// Gives the small cover of each release of the last lookup or search, or nullptr when it has none.
    [[nodiscard]] const std::vector<std::shared_ptr<const ui::Image>>& thumbnails() const noexcept {
        return thumbnails_;
    }

    /// Tells if the release list is open. The tests use it.
    [[nodiscard]] bool release_list_open() const noexcept { return release_dialog_ != nullptr; }

    /// Gives the report of the last disc image rip, if there is one.
    [[nodiscard]] const std::optional<CdReadReport>& last_image() const noexcept { return image_report_; }
    /// Gives the result of the last read of a DVD or a BD to an ISO file, if there was one.
    [[nodiscard]] const std::optional<DataReadReport>& last_data_read() const noexcept { return data_report_; }

    /// Tells if the next rip makes a disc image: the disc needs one, or the user chose one.
    [[nodiscard]] bool image_mode() const noexcept;

    /// Gives the report of the last rip, if there is one.
    [[nodiscard]] const std::optional<RipReport>& last_report() const noexcept { return report_; }

    /// Gives the outcome of the library step of the last rip, if it ran.
    [[nodiscard]] const std::optional<LibraryOutcome>& last_library() const noexcept { return library_; }

    /// Gives what the last rip sent to CTDB, for example "CTDB submission: success.", or an empty text.
    [[nodiscard]] const std::string& last_submission() const noexcept { return submission_; }

    /// Gives the text about the earlier rips of the loaded disc, or an empty text.
    [[nodiscard]] const std::string& earlier_rips() const noexcept { return earlier_rips_; }

    /// Shows a rip in progress with made-up values, for the screenshot of the documentation.
    void show_sample_progress();

private:
    class TrackModel;

    /// Makes the widgets.
    void build();
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Shows the disc that the worker read, or the error.
    void apply_loaded(Result<LoadedDisc> loaded);
    /// Keeps the releases and their small covers of a lookup or a search, and opens the release list. A lookup
    /// with one release fills the fields at once.
    void apply_candidates(Result<std::vector<net::ReleaseInfo>> found,
                          std::vector<std::shared_ptr<const ui::Image>> thumbnails, bool search);
    /// Puts the album data of a release with its tracks into the fields, and gets its cover.
    void apply_release(net::ReleaseInfo release);
    /// Shows the release list: the cover, the text and a Use button for each release.
    void show_release_dialog();
    /// Finds the releases on the worker thread with find, and gets their small covers.
    void find_releases(std::function<Result<std::vector<net::ReleaseInfo>>()> find, bool search);
    /// Shows the result of an offset search in a dialog.
    void apply_offset_search(Result<OffsetSearch> found);
    /// Uses the offset of the drive offset list for the loaded disc when the user gave no offset.
    void use_listed_offset();
    /// Sends the CTDB submission of a rip when there is one, and gives the line of the notice. Runs on the worker
    /// thread.
    [[nodiscard]] std::string send_submission(const RipSettings& settings, const RipReport& report);
    /// The progress event of a read: the track number and 0 to 1.
    using ReadProgress = std::function<void(int, f64)>;
    /// Makes the progress event of a read of a track: its verb ("Testing" or "Ripping"), and the part of the track
    /// that is done before it and that it does, 0 to 1.
    [[nodiscard]] ReadProgress read_progress(std::string verb, f64 before, f64 share);
    /// Enables the lookup buttons for the state.
    void update_lookup_controls();
    /// Puts the album data into the fields.
    void show_album();
    /// Makes the rows of the track table again.
    void update_rows();
    /// Shows the selected track in the track fields.
    void show_selected_track();
    /// Enables the buttons that fit the state.
    void set_state(State state);
    /// Shows a message above the table.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Shows the result of a rip and of its library step.
    void apply_report(Result<RipReport> report, std::optional<LibraryOutcome> library);
    /// Starts a disc image rip on the worker thread.
    void start_image_rip(const RipSettings& settings);
    /// Shows the result of a disc image rip.
    void apply_image_report(Result<CdReadReport> report);
    /// Reads the DVD or BD to an ISO file on the worker thread.
    void start_data_read(const RipSettings& settings);
    /// Shows the ISO file and the log of a DVD or BD read, or why it failed.
    void apply_data_read(Result<DataReadReport> report);
    /// Gets the cover of the album on the cover thread, and shows it. A newer request replaces an older one.
    void load_cover();
    /// Sets the text of the rip button and the disc image box for the loaded disc.
    void update_rip_controls();
    /// Asks for a database file with the file dialog, and connects to it.
    void choose_database_file();
    /// Shows the result of a connect: the name of the database and the earlier rips of the disc.
    void apply_connected(Result<std::string> name, std::string earlier);
    /// Puts the disc facts and the database name on the right of the status bar.
    void update_status_right();
    /// Adds the files of a rip to the library and records the rip. Runs on the worker thread.
    [[nodiscard]] LibraryOutcome add_to_library(const DiscInfo& disc, const AlbumMetadata& album,
                                                const RipSettings& settings, const RipReport& report);
    /// Describes the earlier rips of a disc in one line. Runs on the worker thread.
    [[nodiscard]] std::string describe_earlier_rips(const DiscInfo& disc);
    /// Makes the rip settings from the controls, or gives an error for a bad value.
    [[nodiscard]] Result<RipSettings> rip_settings();
    /// Gives the selected drive, or an empty string.
    [[nodiscard]] std::string selected_drive() const;
    /// Asks for a layout and a repaint.
    void relayout();
    /// Gives the name of the rip job on the Jobs rail.
    [[nodiscard]] std::string job_name() const;
    /// Shows the result of a change of forensic mode, and saves the restore data in the settings file at once, so
    /// that a crash does not lose it.
    void apply_forensic_result(bool on, const Result<void>& result, const std::string& restore_data);

    ui::Root& root_;
    Poster post_;
    std::unique_ptr<DiscSource> source_;
    AppSettings settings_;
    std::filesystem::path settings_path_;
    CatalogOpener shared_catalog_;
    std::mutex catalog_mutex_;             ///< Locks catalog_. The worker and the database thread use it.
    std::unique_ptr<RipCatalog> catalog_;  ///< The connected database, or nullptr.
    std::thread database_thread_;
    std::thread cover_thread_;     ///< Gets and decodes the cover.
    std::thread forensic_thread_;  ///< Starts or stops the mount block of forensic mode.
    bool forensic_busy_{false};    ///< True while the forensic thread runs.
    int cover_request_{0};         ///< The number of the last cover request. Older results are dropped.
    bool cover_busy_{false};       ///< True while the cover thread runs a request.
    std::string database_name_;    ///< The name of the connected database, or empty.
    bool connecting_{false};
    std::string disc_facts_;  ///< The disc facts on the right of the status bar.

    State state_{State::idle};
    std::thread worker_;
    std::atomic<bool> cancel_{false};
    std::vector<std::string> drives_;
    std::optional<LoadedDisc> loaded_;
    AlbumMetadata album_;
    std::vector<net::ReleaseInfo> candidates_;                  ///< The releases of the last lookup or search.
    std::vector<std::shared_ptr<const ui::Image>> thumbnails_;  ///< The small cover of each release, or nullptr.
    bool looking_up_{false};                                    ///< True while the worker looks up releases.
    ui::Dialog* release_dialog_{nullptr};                       ///< The open release list, or nullptr.
    std::optional<RipReport> report_;
    std::optional<LibraryOutcome> library_;
    std::string submission_;  ///< The line about the CTDB submission of the last rip, or empty.
    std::optional<OffsetSearch> offset_search_;
    std::string earlier_rips_;
    std::map<int, std::string> track_status_;  ///< The status text of each track during and after a rip.
    std::map<int, std::string> track_crc_;     ///< The copy CRC of each ripped track.
    int ripped_tracks_{0};
    std::optional<CdReadReport> image_report_;   ///< The result of the last disc image rip.
    std::optional<DataReadReport> data_report_;  ///< The result of the last read of a DVD or a BD.
    int rip_track_count_{0};

    std::unique_ptr<Shell> shell_;         ///< The frame. The rip widgets are in its Copy › CD or DVD page.
    std::unique_ptr<SacdPage> sacd_page_;  ///< The Copy › SACD image page. It is destroyed before the shell.
    std::unique_ptr<ConvertImagePage> convert_image_page_;  ///< The Convert › Disc image page. It is destroyed before
                                                            ///< the shell.
    std::unique_ptr<ConvertAudioPage> convert_audio_page_;  ///< The Convert › Audio files page. It is destroyed before
                                                            ///< the shell.
    std::unique_ptr<ExploreFilesPage>
        explore_files_page_;                   ///< The Explore › Files page. It is destroyed before the shell.
    std::unique_ptr<FloppyPage> floppy_page_;  ///< The Create › Floppy page. It is destroyed before the shell.
    std::unique_ptr<ForensicPage>
        forensic_page_;  ///< The Explore › Forensic image page. It is destroyed before the shell.
    std::unique_ptr<PartitionPage>
        partition_page_;  ///< The Explore › Partitions page. It is destroyed before the shell.
    std::unique_ptr<ChecksumPage> checksum_page_;  ///< The Explore › Checksums page. It is destroyed before the shell.
    std::unique_ptr<PhotoCdPage> photo_cd_page_;   ///< The Copy › Photo CD page. It is destroyed before the shell.
    std::unique_ptr<PhotoCdMakePage> photo_cd_make_page_;  ///< The Create › Photo CD page. It is destroyed before
                                                           ///< the shell.
    std::unique_ptr<DataDiscPage> data_disc_page_;  ///< The Create › Data disc page. It is destroyed before the shell.
    std::unique_ptr<BurnPage> burn_page_;      ///< The Burn › Disc or floppy page. It is destroyed before the shell.
    std::unique_ptr<UsbPage> usb_page_;        ///< The Burn › USB drive page. It is destroyed before the shell.
    std::unique_ptr<FolderPage> folder_page_;  ///< The Create › Folder page. It is destroyed before the shell.
    std::unique_ptr<DvdPage> dvd_page_;  ///< The Create › DVD-Video menus page. It is destroyed before the shell.
    std::unique_ptr<VcdPage> vcd_page_;  ///< The Create › Video CD page. It is destroyed before the shell.
    std::unique_ptr<SacdMasterPage>
        sacd_master_page_;  ///< The Create › SACD master page. It is destroyed before the shell.
    std::unique_ptr<DvdAudioPage> dvd_audio_page_;  ///< The Create › DVD-Audio page. It is destroyed before the shell.
    std::unique_ptr<CdAudioPage> cd_audio_page_;    ///< The Create › Audio CD page. It is destroyed before the shell
                                                    ///< and the Burn page.
    std::function<void()> quit_;                    ///< The action of File › Quit.
    std::shared_ptr<TrackModel> model_;
    ui::Dropdown* drive_list_{nullptr};
    ui::Button* read_button_{nullptr};
    ui::Button* copy_button_{nullptr};  ///< Opens Burn › Disc or floppy in the copy mode with this drive.
    ui::Button* eject_button_{nullptr};
    dc::AboutInfo about_;
    std::vector<ui::Notice*> notices_;
    ui::TextField* artist_{nullptr};
    ui::TextField* title_{nullptr};
    ui::TextField* date_{nullptr};
    ui::TextField* genre_{nullptr};
    ui::Button* lookup_button_{nullptr};   ///< "Look up online": the releases of the TOC.
    ui::Button* search_button_{nullptr};   ///< "Search...": the releases of an artist, a title or a code.
    ui::Button* cd_text_button_{nullptr};  ///< "Use CD-TEXT": the text of the disc again.
    ui::Table* table_{nullptr};
    ui::TextField* track_title_{nullptr};
    ui::TextField* track_artist_{nullptr};
    ui::TextField* track_composer_{nullptr};
    ui::SegmentedControl* format_{nullptr};
    ui::Dropdown* gaps_{nullptr};
    ui::TextField* offset_{nullptr};
    ui::Button* offset_button_{nullptr};  ///< "Find offset...": the offset search with the disc in the drive.
    ui::CheckBox* test_box_{nullptr};     ///< "Test and copy".
    ui::CheckBox* repair_box_{nullptr};   ///< "Repair with CTDB".
    ui::CheckBox* submit_box_{nullptr};   ///< "Send to CTDB".
    ui::TextField* output_dir_{nullptr};
    ui::Button* browse_button_{nullptr};
    ui::CheckBox* library_box_{nullptr};
    ui::Button* rip_button_{nullptr};
    ui::CheckBox* image_box_{nullptr};
    ui::Dropdown* image_format_{nullptr};
    ui::CheckBox* dpm_box_{nullptr};  ///< "Measure angles (DPM)" of a CD image rip.
    ui::CheckBox* hdcd_box_{nullptr};
    ui::ImageView* cover_view_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
    ui::StatusBar* status_{nullptr};
};

}  // namespace dc::dub::app
