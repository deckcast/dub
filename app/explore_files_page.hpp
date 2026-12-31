// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Explore › Files page: open a disc image or the disc in a drive, go through its folders (UDF, ISO 9660, Joliet or
/// Rock Ridge, from the last data session; FAT, NTFS, exFAT, HFS or HFS+ from a partition of a hard disk image), and
/// extract the selected files and folders, or all files, to a folder. The open and the extract run on a worker thread
/// with dc::dub::open_image_browser() (or DiscSource::browse_disc()) and ImageBrowser::extract(); their results come
/// back to the UI thread through the post function. A list of a folder runs on the UI thread, because it reads only the
/// records of one folder. "Find deleted files" runs the forensic scans (ImageBrowser::find_recoverable()) on the worker
/// and shows the deleted files, the files of earlier sessions and, when asked, the lost files in the table, where they
/// can be extracted. "Preview" shows the selected file before an extract: it plays an audio file through dc_audio,
/// shows a JPEG or PNG picture, or shows the text or the bytes of the file (dub/file_preview.hpp). For an E-mu bank or
/// sample file, "Save samples as WAV" writes each sample to a WAV file in the destination folder
/// (dub/emu_samples.hpp); for an Emulator X bank, it also copies out the sample files of its SamplePool folder.
/// "Save list..." writes the list of the files below the folder on the screen as text, HTML or XML
/// (dub/file_list.hpp).

#include <deckcast/audio/output.hpp>
#include <deckcast/audio/player.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/emu_samples.hpp>
#include <deckcast/dub/file_erase.hpp>
#include <deckcast/dub/file_list.hpp>
#include <deckcast/dub/file_preview.hpp>
#include <deckcast/dub/fs_jobs.hpp>
#include <deckcast/dub/volume_change.hpp>
#include <deckcast/fs/disc_keys.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "disc_source.hpp"
#include "page.hpp"
#include "sacd_page.hpp"
#include "shell.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dc::dub::app {

/// Gives the facts of an open file system in one line, for example "ISO · session 2 of 2 · Rock Ridge · LINUX_2026".
[[nodiscard]] std::string describe_browse(const BrowseInfo& info);

/// The widgets and the logic of the Explore › Files page.
class ExploreFilesPage : public PageBase, public BackgroundWorker {
public:
    /// Enables the write actions again after a change of forensic mode.
    void refresh_write_actions() { set_state(state_); }

    /// What the page does now.
    enum class State {
        empty,       ///< No image is open.
        opening,     ///< The worker opens the image.
        ready,       ///< An image is open.
        extracting,  ///< The worker extracts files.
        scanning,    ///< The worker searches for deleted, lost and earlier-session files.
        previewing,  ///< The worker reads a file for the preview.
        erasing,     ///< The worker writes over files or free space (secure erase).
        changing,    ///< The worker adds, renames or deletes files of the volume.
    };
    /// What a secure erase writes over.
    enum class EraseTarget {
        selected,    ///< The selected files and folders, or the selected deleted files after a scan.
        free_space,  ///< All free clusters of the volume.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live longer than the
    /// page.
    ExploreFilesPage(ui::Root& root, Shell& shell, Post post, DiscSource& source, AppSettings& settings);
    /// Stops an extract and waits for the worker.
    ~ExploreFilesPage();
    ExploreFilesPage(const ExploreFilesPage&) = delete;
    ExploreFilesPage& operator=(const ExploreFilesPage&) = delete;

    /// Opens an image or an archive on the worker thread, then shows its root folder. It closes the archives and
    /// images that were opened from files of others (go_back()). The password opens an encrypted DMG or archive;
    /// without it, the page asks for the password of such an image. On a hard disk image, the partition selects the
    /// partition to open; without it, the browser opens the first partition that it reads.
    void open_image(const std::filesystem::path& image, std::string password = {}, std::optional<int> partition = {});
    /// Opens another partition (BrowsePartition::number) of the hard disk image that is open.
    void open_partition(int number);
    /// Opens another file system (BrowseVolume::number) of the disc or disc image that is open.
    void open_volume(int number);
    /// Opens the image of the image field again with the password.
    void unlock(const std::string& password);
    /// Reads the keys of an encrypted game disc from a file, and opens the image or the disc again. The page keeps the
    /// keys in memory until it closes, and uses them for each image that needs them.
    /// @param file  The key file of the user (fs::read_disc_keys()).
    void use_key_file(const std::filesystem::path& file);
    /// Opens the disc in a drive (CD, DVD or BD), or a USB drive or memory card of DiscSource::usb_drives(), on the
    /// worker thread, then shows its root folder.
    void open_disc(const std::string& drive);
    /// Lists the drives of the source again: the CD, DVD and BD drives, then the USB drives and memory cards.
    void refresh_drives();
    /// Gives the device of the drive list, or an empty text when the list has no drive.
    [[nodiscard]] std::string selected_drive() const;
    /// Shows a folder of the open image, for example "/PHOTOS".
    void open_folder(const std::string& path);
    /// Shows the folder above the current folder.
    void go_up();
    /// Opens the folder of a row. A file that is an archive or a disc image opens in the page, and go_back() shows
    /// the file that holds it again. Other files do nothing.
    void activate_row(usize row);
    /// Closes the archive or image that was opened from a file of another one, and shows that one again in the
    /// folder where it was.
    void go_back();
    /// Selects the rows of the table, as the user does with the mouse.
    void select_rows(const std::vector<usize>& rows);
    /// Sets the destination folder of the extract.
    void set_destination(const std::filesystem::path& folder);
    /// Extracts the selected rows (or the current folder when nothing is selected) on the worker thread.
    void start_extract_selected();
    /// Extracts all files of the image on the worker thread.
    void start_extract_all();
    /// Writes the list of the files below the folder on the screen to the file on the worker thread: text (.txt),
    /// HTML (.htm or .html) or XML (.xml), from the extension. A file that is there is replaced.
    void start_save_list(const std::filesystem::path& file);
    /// Searches the open volume for deleted files and files of earlier sessions on the worker thread, and for lost
    /// files when lost is true, then shows them in the table (recovering() becomes true).
    void start_recover_scan(bool lost);
    /// Shows the folders of the image again in the place of the recovered files.
    void show_files();
    /// Reads the file of a row (a file of the folder, or a recovered file) on the worker thread and shows it in the
    /// preview pane. A folder row does nothing.
    void start_preview(usize row);
    /// Shows the first selected row in the preview pane.
    void preview_selected();
    /// Plays the audio of the preview from its start. It shows an error when no audio device opens.
    void play_preview();
    /// Stops the audio of the preview.
    void stop_preview();
    /// Closes the preview pane and stops its audio.
    void close_preview();
    /// Writes the samples of the E-mu bank or sample file in the preview pane as WAV files, on the worker thread, to
    /// the folder "<destination>/<file name without extension>". For an Emulator X bank, it first copies out the
    /// sample files of the SamplePool folder next to the bank. It does nothing when the pane shows no bank.
    void start_save_samples();
    /// Tells if the pane shows a bank whose samples start_save_samples() can write.
    [[nodiscard]] bool can_save_samples() const noexcept;
    /// Selects the audio API of the preview. The tests use audio::Backend::null.
    void set_audio_backend(audio::Backend backend) noexcept { audio_backend_ = backend; }
    /// Tells if a secure erase can write the open volume: FAT, exFAT or NTFS on a USB drive, a memory card or a plain
    /// disk image file (ImageBrowser::can_erase()), not inside another image.
    [[nodiscard]] bool can_secure_erase() const;
    /// Gives the items of the Secure erase menu: the selection, then the free space, each with the secure modes.
    [[nodiscard]] std::vector<ui::MenuItem> secure_erase_menu_items();
    /// Tells what the erase writes over and that it cannot be undone, then starts it after the user agrees.
    void confirm_secure_erase(EraseTarget target, EraseMode mode);
    /// Writes over the target on the worker thread: it plans the erase, closes the browser, opens the drive or the
    /// image file for writes, writes the plan (deckcast/dub/file_erase.hpp), and opens the volume again. With nothing
    /// selected, it shows a notice and does nothing.
    void start_secure_erase(EraseTarget target, EraseMode mode);
    /// Tells if the page can change the files of the open volume: FAT, exFAT or NTFS on a USB drive, a memory card or a
    /// plain disk image file (ImageBrowser::can_write()), not inside another image, and not the list of a scan.
    [[nodiscard]] bool can_change_files() const;
    /// Gives the items of the Change menu: add files, add a folder, new folder, rename and delete.
    [[nodiscard]] std::vector<ui::MenuItem> change_menu_items();
    /// Asks for files (or one folder) of the computer with the file dialog, then copies them into the folder on the
    /// screen.
    void choose_files_to_add(bool folder);
    /// Asks for the name of a new folder in the folder on the screen, then makes it.
    void ask_new_folder();
    /// Asks for the new name of the selected file or folder, then renames it.
    void ask_rename();
    /// Says what the delete removes, then deletes the selection after the user agrees.
    void confirm_delete();
    /// Does the change on the worker thread: it closes the browser, opens the drive or the image file for writes,
    /// applies the change (deckcast/dub/volume_change.hpp), and opens the volume again in the same folder. what is the
    /// title of the notice after it.
    void start_volume_change(VolumeChange change, const std::string& what, bool check_first = false);
    /// Gives the text of the last chkdsk, or an empty text.
    [[nodiscard]] const std::string& last_check_output() const noexcept { return check_output_; }
    /// Tells if the page asked to run chkdsk after a change that a volume not closed cleanly refused.
    [[nodiscard]] bool check_offered() const noexcept { return check_offered_; }
    /// Gives the paths of the selected rows in the folder on the screen.
    [[nodiscard]] std::vector<std::string> selected_paths() const;
    /// Asks the extract, the scan, the erase or the change to stop.
    void cancel();

    /// Gives the number of archives and images that hold the one on the screen (0 for a file that the user opened).
    [[nodiscard]] usize depth() const noexcept { return parents_.size(); }
    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Tells if the page asks for the password of the image.
    [[nodiscard]] bool asks_password() const noexcept { return password_row_->visible(); }
    /// Tells if the page asks for the keys of a game disc.
    [[nodiscard]] bool asks_keys() const noexcept { return keys_row_->visible(); }
    /// Gives the path of the folder on the screen.
    [[nodiscard]] const std::string& folder() const noexcept { return folder_; }
    /// Gives the entries of the folder on the screen, in the order of the rows.
    [[nodiscard]] const std::vector<BrowseEntry>& entries() const noexcept { return entries_; }
    /// Tells if the table shows the recovered files of the last scan, not a folder.
    [[nodiscard]] bool recovering() const noexcept { return recovering_; }
    /// Gives the recovered files of the last scan, in the order of the rows when recovering() is true.
    [[nodiscard]] const std::vector<RecoveredEntry>& recovered() const noexcept { return recovered_; }
    /// Gives the bytes of the file in the preview pane, if it shows one.
    [[nodiscard]] const std::optional<PreviewData>& preview() const noexcept { return preview_; }
    /// Gives the text of the text or byte view of the preview pane.
    [[nodiscard]] std::string preview_view_text() const;
    /// Tells if the preview pane shows a picture.
    [[nodiscard]] bool preview_shows_picture() const noexcept;
    /// Tells if the audio of the preview plays.
    [[nodiscard]] bool preview_playing() const noexcept { return player_ && player_->playing(); }
    /// Gives the partitions of the hard disk image in the partition list, or an empty list.
    [[nodiscard]] const std::vector<BrowsePartition>& partitions() const noexcept { return partitions_; }
    /// Tells if the page shows the partition list.
    [[nodiscard]] bool shows_partitions() const noexcept { return partition_row_->visible(); }
    /// Gives the file systems of the disc in the file system list, or an empty list.
    [[nodiscard]] const std::vector<BrowseVolume>& volumes() const noexcept { return volumes_; }
    /// Tells if the page shows the file system list: the disc has more than one.
    [[nodiscard]] bool shows_volumes() const noexcept { return volume_row_->visible(); }
    /// Gives the facts of the open file system, if an image is open.
    [[nodiscard]] std::optional<BrowseInfo> info() const;
    /// Gives the report of the last extract, if there is one.
    [[nodiscard]] const std::optional<ExtractReport>& last_report() const noexcept { return report_; }
    /// Gives the number of entries of the last list that start_save_list() wrote, if there is one.
    [[nodiscard]] const std::optional<usize>& last_list_count() const noexcept { return list_count_; }
    /// Gives the report of the last secure erase, if there is one.
    [[nodiscard]] const std::optional<FileEraseReport>& last_erase() const noexcept { return erase_; }
    /// Gives the report of the last change of the files, if there is one.
    [[nodiscard]] const std::optional<VolumeChangeReport>& last_change() const noexcept { return change_; }
    /// Gives the report of the last save of samples, if there is one.
    [[nodiscard]] const std::optional<EmuSampleReport>& last_samples() const noexcept { return samples_; }
    /// Gives the model of the file table.
    [[nodiscard]] const ui::TableModel& file_model() const noexcept { return *model_; }
    /// Gives the destination folder.
    [[nodiscard]] std::filesystem::path destination() const;

private:
    /// Makes the widgets.
    void build();
    /// The part of an image or a drive to open. An empty number opens the default part.
    struct BrowsePart {
        std::optional<int> partition;  ///< The partition of a hard disk (BrowsePartition::number).
        std::optional<int> volume;     ///< The file system of a disc (BrowseVolume::number).

        /// Tells if the caller asked for a specific part.
        [[nodiscard]] bool chosen() const noexcept { return partition.has_value() || volume.has_value(); }
        /// Gives the browser options that open the part.
        [[nodiscard]] BrowseOptions options() const;
    };
    /// The archive or image that holds the one on the screen, to show it again (go_back()).
    struct Level {
        std::filesystem::path image;        ///< The image file, or empty for the disc in a drive.
        std::string drive;                  ///< The drive of a disc.
        std::string password;               ///< The password that opened the image.
        BrowsePart part;                    ///< The part of the image that is open.
        std::string folder;                 ///< The folder on the screen.
        std::filesystem::path destination;  ///< The destination folder of the extract.
    };

    /// Opens an image as open_image() does, but keeps the archives and images that hold it.
    void open_path(const std::filesystem::path& image, std::string password, BrowsePart part);
    /// Opens the disc as open_disc() does, but keeps the archives and images that hold it.
    void open_disc_path(const std::string& drive, BrowsePart part);
    /// Opens another part of the disc, drive or image that is open.
    void open_part(BrowsePart part);
    /// Tells if a device is a USB drive or a memory card of the drive list, not a CD, DVD or BD drive.
    [[nodiscard]] bool removable_device(const std::string& device) const;
    /// Extracts a file of the open image to a temporary folder on the worker thread and opens it.
    void open_inner(const std::string& path);
    /// Forgets the archives and images that hold the one on the screen and removes their temporary files.
    void clear_nesting();
    /// Keeps the browser that the worker opened and shows the root folder, or shows the error. An empty image is the
    /// disc in drive.
    void apply_open(std::filesystem::path image, std::string drive, Result<std::unique_ptr<ImageBrowser>> browser);
    /// Fills the partition list from the open browser, or hides it when the image has no partitions.
    void update_partitions();
    /// Fills the file system list from the open browser, or hides it when the disc has only one.
    void update_volumes();
    /// Closes the image, shows the password row and tells if the given password was wrong.
    void ask_password(const std::filesystem::path& image, bool wrong);
    /// Gives the name of the open image or disc for the job line: the file name, or the label of the disc.
    [[nodiscard]] std::string source_name() const;
    /// Extracts paths of the image on the worker thread.
    void start_extract(std::vector<std::string> paths);
    /// Shows the result of an extract.
    void apply_report(Result<ExtractReport> report);
    /// What the worker read and decoded for the preview.
    struct PreviewResult {
        std::string name;                            ///< The name or the path of the file.
        std::string path;                            ///< The path of a file of the folders, or empty when recovered.
        Result<PreviewData> data{PreviewData{}};     ///< The bytes, or the read error.
        std::optional<ui::Image> image;              ///< The decoded picture.
        std::unique_ptr<audio::FrameReader> reader;  ///< The decoded audio, at the rate of the player.
        std::optional<PresetList> presets;           ///< The presets of a SysEx file.
        std::optional<BankList> bank;                ///< The items of an E4 bank.
        std::string problem;                         ///< Why the picture or the audio could not be decoded.
    };
    /// Shows what the worker read for the preview.
    void apply_preview(std::shared_ptr<PreviewResult> result);
    /// Shows the result of a save of samples to the folder.
    void apply_samples(Result<EmuSampleReport> report, const std::filesystem::path& folder);
    /// Shows the result of a forensic scan.
    void apply_recover(Result<RecoverReport> report);
    /// Shows the result of a secure erase and opens the volume again.
    void apply_erase(Result<FileEraseReport> report, const std::string& what);
    /// Asks to run chkdsk on a volume that Windows did not close cleanly, then does the change again.
    void ask_check(VolumeChange change, const std::string& what);
    /// Shows the text of the last chkdsk.
    void show_check_output();
    /// Keeps the result of a change of the files for the notice after the volume opens again.
    void apply_change(Result<VolumeChangeReport> report, const std::string& what);
    /// Tells if a worker job runs (open, extract, scan, preview, erase or change).
    [[nodiscard]] bool busy() const noexcept;
    /// Opens the USB drive (DiscSource::open_usb()) or the plain image file (fs::FileDrive) for writes. It runs on the
    /// worker thread.
    [[nodiscard]] Result<std::unique_ptr<fs::RawDrive>> open_for_write(bool usb, const std::filesystem::path& image,
                                                                       const std::string& drive);
    /// Gives a progress function for the worker that shows "verb N%" in the page and the job bar while the state
    /// stays the same.
    [[nodiscard]] std::function<void(f64)> worker_progress(State state, std::string job, std::string verb);
    /// Opens the volume again after a write (the drive changed under the old browser), on the same partition.
    void reopen_after_write(bool usb, const std::filesystem::path& image, const std::string& drive, int partition);
    /// Extracts recovered files (indexes into recovered_) on the worker thread.
    void start_extract_recovered(std::vector<usize> indexes);
    /// Makes the rows of the file table again.
    void update_rows();
    /// Enables the controls that fit the state.
    void set_state(State state);
    /// Asks for an image with the file dialog, then opens it.
    void choose_image();
    /// Asks for a key file with the file dialog, then uses it.
    void choose_keys();
    /// Asks for the list file with the save dialog, then writes the list.
    void choose_list_file();
    /// Asks for the destination folder with the folder dialog.
    void choose_destination();

    DiscSource& source_;
    AppSettings& settings_;
    State state_{State::empty};
    std::filesystem::path image_;
    std::string drive_;
    /// One line of the drive list.
    struct DriveChoice {
        std::string device;     ///< The device name for the source.
        std::string label;      ///< The text of the line.
        bool removable{false};  ///< A USB drive or a memory card, not a CD, DVD or BD drive.
    };
    std::vector<DriveChoice> drives_;
    std::unique_ptr<ImageBrowser> browser_;
    std::string password_;                     // The password that opened the image, for another partition.
    std::vector<fs::DiscKey> keys_;            // The keys of the user for game discs. They are never written.
    std::filesystem::path job_image_;          // The image of the last open job, also when it failed, or empty.
    std::string job_drive_;                    // The drive of the last open job, also when it failed, or empty.
    BrowsePart part_;                          // The part that the last open job asked for.
    std::vector<BrowsePartition> partitions_;  // The partitions of the partition list.
    std::vector<BrowseVolume> volumes_;        // The file systems of the file system list.
    std::string folder_{"/"};
    std::vector<BrowseEntry> entries_;
    std::optional<ExtractReport> report_;
    bool recovering_{false};                    // The table shows recovered_, not entries_.
    std::vector<RecoveredEntry> recovered_;     // The files of the last forensic scan.
    std::optional<PreviewData> preview_;        // The file in the preview pane.
    std::string preview_path_;                  // The path of the file in the pane, or empty for a recovered file.
    std::optional<EmuSampleReport> samples_;    // The report of the last save of samples.
    std::optional<FileEraseReport> erase_;      // The report of the last secure erase.
    std::optional<VolumeChangeReport> change_;  // The report of the last change of the files.
    std::string check_output_;                  // The text of the last chkdsk.
    bool check_offered_{false};                 // ask_check() showed its dialog.
    /// A notice to show later.
    struct NoticeText {
        ui::NoticeKind kind{ui::NoticeKind::info};  ///< The kind of the notice.
        std::string title;                          ///< The title.
        std::string detail;                         ///< The text below the title.
    };
    /// The notice to show after the next open: the result of a secure erase, which opens the volume again.
    std::optional<NoticeText> notice_after_open_;
    std::optional<usize> list_count_;  // The entries of the last file list.
    audio::Backend audio_backend_{audio::Backend::automatic};
    std::unique_ptr<audio::Player> player_;  // Before output_: the output renders the player.
    std::unique_ptr<audio::AudioOutput> output_;
    std::vector<Level> parents_;                             // The archives and images that hold the open one.
    std::filesystem::path nested_root_;                      // The temporary folder of the files opened from others.
    std::string restore_folder_;                             // The folder to show after the next open.
    std::optional<std::filesystem::path> next_destination_;  // The destination after the next open.
    std::shared_ptr<ui::StringTableModel> model_;

    ui::TextField* image_field_{nullptr};
    ui::Button* browse_button_{nullptr};
    ui::Button* open_button_{nullptr};
    ui::Stack* password_row_{nullptr};
    ui::Stack* keys_row_{nullptr};
    ui::TextField* password_field_{nullptr};
    ui::Button* unlock_button_{nullptr};
    ui::Button* keys_button_{nullptr};
    ui::Stack* partition_row_{nullptr};
    ui::Dropdown* partition_list_{nullptr};
    ui::Stack* volume_row_{nullptr};
    ui::Dropdown* volume_list_{nullptr};
    ui::Dropdown* drive_list_{nullptr};
    ui::Button* refresh_button_{nullptr};
    ui::Button* open_disc_button_{nullptr};
    ui::Label* facts_{nullptr};
    ui::Button* back_button_{nullptr};
    ui::Button* up_button_{nullptr};
    ui::Label* path_label_{nullptr};
    ui::Table* table_{nullptr};
    ui::Button* recover_button_{nullptr};
    ui::CheckBox* lost_box_{nullptr};
    ui::Button* files_button_{nullptr};
    ui::Button* list_button_{nullptr};
    ui::Button* erase_button_{nullptr};
    ui::Button* change_button_{nullptr};
    ui::Button* preview_button_{nullptr};
    ui::Stack* preview_pane_{nullptr};
    ui::Label* preview_title_{nullptr};
    ui::Label* preview_facts_{nullptr};
    ui::ImageView* preview_image_{nullptr};
    ui::TextArea* preview_text_{nullptr};
    ui::Stack* play_row_{nullptr};
    ui::Button* play_button_{nullptr};
    ui::Button* stop_button_{nullptr};
    ui::Button* save_samples_button_{nullptr};
    ui::TextField* destination_field_{nullptr};
    ui::Button* destination_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* extract_selected_button_{nullptr};
    ui::Button* extract_all_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
