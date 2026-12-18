// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Explore › Partitions page: the forensic report of the partitions of a USB drive, a memory card or a disk image
/// file, changes to its partition table (MBR or GPT), and a new file system (FAT32, exFAT or NTFS) on one partition.
/// The report reads the drive only (its volumes stay mounted). The table changes wait in the page until Write table;
/// the page asks before it writes the table and before it formats, because both remove data. The worker thread uses
/// dc::dub::PartitionEditor; the results come back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/partition_tools.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/ui/ui.hpp>

#include "disc_source.hpp"
#include "page.hpp"
#include "shell.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Explore › Partitions page.
class PartitionPage : public PageBase, public BackgroundWorker {
public:
    /// What the page does now.
    enum class State {
        idle,        ///< The page waits for the user.
        reading,     ///< The worker reads the drive and makes the report.
        writing,     ///< The worker writes the partition table.
        formatting,  ///< The worker writes a new file system on a partition.
    };

    /// Builds the widgets in the page of the shell and lists the drives. The root, the shell and the source must live
    /// longer than the page.
    PartitionPage(ui::Root& root, Shell& shell, Poster post, DiscSource& source);
    /// Stops the job and waits for the worker.
    ~PartitionPage();
    PartitionPage(const PartitionPage&) = delete;
    PartitionPage& operator=(const PartitionPage&) = delete;

    /// Lists the removable drives again. The selected drive stays selected when it is still there.
    void refresh_drives();
    /// Selects a listed drive by its device name. A name that is not in the list is ignored.
    void choose_drive(const std::string& device);
    /// Selects a disk image file (raw sectors) in place of a drive.
    void set_image(const std::filesystem::path& image);
    /// Sets if the report reads each sector of the unallocated space (a deep scan) or only the usual boundaries.
    void set_deep_scan(bool deep);
    /// Reads the drive or the image on the worker thread and shows the report. It discards the changes that wait.
    void start_report();

    /// Replaces the table that waits with an empty table of a scheme (mbr or gpt). It fails with the errors of
    /// dc::fs::PartitionLayout::make(), and with conflict when there is no report yet or the page is busy.
    Result<void> new_table(fs::PartitionScheme scheme);
    /// Adds a partition of a kind (a key of dc::fs::partition_kinds(), for example "fat32") and a size (see
    /// dc::dub::parse_partition_size(); empty is the rest of the first free range that is large enough) to the table
    /// that waits. It gives the number of the new partition.
    Result<u32> add_partition(std::string_view kind, std::string_view size);
    /// Removes a partition from the table that waits.
    Result<void> remove_partition(u32 number);
    /// Changes the size of a partition in the table that waits. Its first sector does not move.
    Result<void> resize_partition(u32 number, std::string_view size);
    /// Discards the changes that wait and shows the table of the drive again.
    void discard_changes();
    /// Asks the user to confirm, then writes the table that waits.
    void confirm_write();
    /// Writes the table that waits on the worker thread, with no question, then reads the drive again.
    void start_write();
    /// Asks the user to confirm, then formats the selected partition with the file system and the label of the
    /// fields.
    void confirm_format();
    /// Formats a partition of the drive on the worker thread, with no question, then reads the drive again. It fails
    /// with conflict when changes wait (write them first).
    void start_format(u32 number, const fs::FormatOptions& options);
    /// Asks the job to stop.
    void cancel();
    /// Writes the last report to a file: JSON when json is true, else text.
    [[nodiscard]] Result<void> export_report(const std::filesystem::path& file, bool json) const;

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the listed drives.
    [[nodiscard]] const std::vector<fs::RemovableDrive>& drives() const noexcept { return drives_; }
    /// Gives the last report, if there is one.
    [[nodiscard]] const std::optional<fs::PartitionReport>& report() const noexcept { return report_; }
    /// Gives the table that is shown: the table of the drive with the changes that wait. It is empty when the drive
    /// has no table (or a table that the editor cannot change) and no new table was made.
    [[nodiscard]] const std::optional<fs::PartitionLayout>& layout() const noexcept { return pending_; }
    /// Tells if changes to the table wait for Write table.
    [[nodiscard]] bool changed() const noexcept { return changed_; }
    /// Gives the number of the partition in the selected row, if the row is a partition.
    [[nodiscard]] std::optional<u32> selected_partition() const;
    /// Selects the row of a partition.
    void select_partition(u32 number);
    /// Gives the model of the partitions table: one row for each partition and free range.
    [[nodiscard]] const ui::TableModel& partitions_model() const noexcept { return *partitions_; }
    /// Gives the model of the findings table: one row for each finding of the report.
    [[nodiscard]] const ui::TableModel& findings_model() const noexcept { return *findings_; }

private:
    /// The drive or the image file of a job, read on the UI thread.
    struct Target {
        std::string device;           ///< The device name of a drive, or empty for an image.
        std::filesystem::path image;  ///< The image file, when device is empty.
        std::string text;             ///< The text for people.
    };
    /// What a job gives back: the report, the table, and an error of the table (not_found for no table).
    struct Snapshot {
        fs::PartitionReport report;                 ///< The report.
        std::optional<fs::PartitionLayout> layout;  ///< The table of the drive, when the editor can change it.
        std::string layout_problem;                 ///< Why the table cannot change, else empty.
    };

    /// Makes the widgets.
    void build();
    /// Gives the target of the drive list and the image field. It fails with invalid_argument when there is none.
    [[nodiscard]] Result<Target> target() const;
    /// Opens a target on the worker thread.
    [[nodiscard]] Result<PartitionEditor> open(const Target& target, fs::DriveAccess access);
    /// Reads the report (with a deep scan when deep is true) and the table of an editor on the worker thread.
    [[nodiscard]] Result<Snapshot> snapshot(PartitionEditor& editor, bool deep,
                                            const std::function<void(f64)>& progress);
    /// Runs a job that opens the target with an access, runs the change (it can be empty), then reads the drive.
    void run_job(State state, const std::string& job, fs::DriveAccess access,
                 std::function<Result<std::string>(PartitionEditor&, const std::function<void(f64)>&)> change);
    /// Shows the result of a job: the report and the table, or the error.
    void apply(Result<Snapshot> snapshot, const std::string& done);
    /// Gives the progress function of a job, which posts the fraction to the bar and the Jobs rail.
    [[nodiscard]] std::function<void(f64)> progress_function(const std::string& job);
    /// Checks that a change of the table can start: idle, with a table.
    [[nodiscard]] Result<void> check_edit() const;
    /// Marks the table as changed and shows it.
    void edited();
    /// Fills the partitions table from the table that waits and the volumes of the report.
    void update_partitions();
    /// Fills the findings table and the summary line from the report.
    void update_findings();
    /// Enables the controls that fit the state.
    void set_state(State state);
    /// Asks for a disk image file with the file dialog.
    void choose_image();
    /// Asks for the file of an export with the save dialog.
    void choose_export(bool json);

    DiscSource& source_;
    State state_{State::idle};
    std::vector<fs::RemovableDrive> drives_;
    std::optional<fs::PartitionReport> report_;
    std::optional<fs::PartitionLayout> disk_;     ///< The table of the drive at the last read.
    std::optional<fs::PartitionLayout> pending_;  ///< The table with the changes that wait.
    std::string layout_problem_;                  ///< Why the table of the drive cannot change.
    bool changed_{false};
    bool deep_{false};
    std::vector<u32> row_numbers_;  ///< The partition of each row of the partitions table; 0 for free space.
    std::shared_ptr<ui::StringTableModel> partitions_;
    std::shared_ptr<ui::StringTableModel> findings_;

    ui::Dropdown* drive_list_{nullptr};
    ui::Button* refresh_button_{nullptr};
    ui::TextField* image_field_{nullptr};
    ui::Button* image_button_{nullptr};
    ui::CheckBox* deep_box_{nullptr};
    ui::Button* read_button_{nullptr};
    ui::Button* export_text_button_{nullptr};
    ui::Button* export_json_button_{nullptr};
    ui::Label* summary_{nullptr};
    ui::Table* table_{nullptr};
    ui::Dropdown* scheme_list_{nullptr};
    ui::Button* new_table_button_{nullptr};
    ui::Dropdown* kind_list_{nullptr};
    ui::TextField* size_field_{nullptr};
    ui::Button* add_button_{nullptr};
    ui::Button* resize_button_{nullptr};
    ui::Button* remove_button_{nullptr};
    ui::Button* discard_button_{nullptr};
    ui::Button* write_button_{nullptr};
    ui::Dropdown* fs_list_{nullptr};
    ui::TextField* label_field_{nullptr};
    ui::Button* format_button_{nullptr};
    ui::Table* findings_table_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
    ui::Button* cancel_button_{nullptr};
};

}  // namespace dc::dub::app
