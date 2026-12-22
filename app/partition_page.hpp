// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Explore › Partitions page, a partition editor in the style of GNU GParted for a USB drive, a memory card or a
/// disk image file. The disk map shows the partitions and the free space in proportion, in the colors of their file
/// systems; the list under it shows each partition with its file system, label, size, place, type and flags. The
/// Device menu reads the drive, makes a new partition table of any type (MBR, GPT, Apple, BSD, Sun, SGI, Amiga, Atari
/// or PC-98), erases the drive and exports the forensic report. The Partition menu (also on a right click) adds,
/// deletes, moves, resizes, copies and pastes a partition, formats it (FAT32, exFAT or NTFS), erases it (quick or
/// secure), sets its name, type and boot flag, checks its file system (read-only), repairs a FAT, exFAT, ext, HFS+ or
/// NTFS file system after a confirmation of the data loss, and shows its facts. Each change goes to the queue of
/// pending operations (dc::dub::PartitionPlan) and shows at once; nothing is written before Apply, which asks first.
/// Undo removes the last operation and Clear removes all. The report reads the drive only (its volumes stay mounted).
/// The worker thread uses dc::dub::PartitionEditor; the results come back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/partition_plan.hpp>
#include <deckcast/dub/partition_tools.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/ui/ui.hpp>

#include "disc_source.hpp"
#include "page.hpp"
#include "partition_map_view.hpp"
#include "shell.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Explore › Partitions page.
class PartitionPage : public PageBase, public BackgroundWorker {
public:
    /// Enables the write actions again after a change of forensic mode.
    void refresh_write_actions() { set_state(state_); }

    /// What the page does now.
    enum class State {
        idle,      ///< The page waits for the user.
        reading,   ///< The worker reads the drive and makes the report.
        applying,  ///< The worker does the pending operations on the drive.
    };

    /// The columns of the partition list.
    enum Column : usize {
        col_partition,    ///< The number, for example "#2", with "(logical)" for a logical partition.
        col_file_system,  ///< The file system: of the drive, of a pending format, or "Unformatted".
        col_label,        ///< The volume label.
        col_size,         ///< The size.
        col_start,        ///< The first sector.
        col_type,         ///< The partition type of the scheme.
        col_flags,        ///< The flags and the name: "boot", "logical", the GPT or label name.
        column_count,     ///< The count of columns.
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
    /// Reads the drive or the image on the worker thread and shows the report. It clears the pending operations.
    void start_report();

    /// Queues a new, empty partition table of a scheme (any scheme but none). It fails with the errors of
    /// dc::dub::PartitionPlan::push(), and with conflict when there is no report yet or the page is busy.
    Result<void> new_table(fs::PartitionScheme scheme);
    /// Queues a new partition of a kind (a key of dc::fs::partition_kinds(), for example "fat32") and a size (see
    /// dc::dub::parse_partition_size(); empty is the rest of the first free range that is large enough). A first
    /// sector of 0 is the start of that range. It gives the number of the new partition.
    Result<u32> add_partition(std::string_view kind, std::string_view size, u64 first = 0, bool logical = false);
    /// Queues the delete of a partition.
    Result<void> remove_partition(u32 number);
    /// Queues a new size of a partition, from the same first sector. An empty size grows the partition to the next
    /// partition or the end of the usable space. A file system that Dub can resize (FAT, exFAT, NTFS, ext, HFS+, XFS,
    /// swap) grows or shrinks too.
    Result<void> resize_partition(u32 number, std::string_view size);
    /// Queues the smallest size that the file system of a partition allows (rounded up to the alignment of the
    /// table). It fails with unsupported when Dub cannot resize the file system.
    Result<void> shrink_partition(u32 number);
    /// Gives the sizes that the file system of a partition of the drive allows, or nothing when Dub cannot resize it
    /// or an operation in the queue changes its data.
    [[nodiscard]] std::optional<fs::ResizeLimits> volume_limits(u32 number) const;
    /// Queues a move and a new size of a partition, as the Resize/Move dialog of GParted does: free_before is the
    /// space between the partition before it (or the first usable sector) and the new start, and size the new size
    /// (empty keeps the size). Apply copies the data to the new place, and grows or shrinks a FAT, exFAT, NTFS, ext,
    /// HFS+, XFS or swap file system in it.
    Result<void> move_partition(u32 number, std::string_view free_before, std::string_view size);
    /// Queues a new file system on a partition.
    Result<void> format_partition(u32 number, const fs::FormatOptions& options);
    /// Queues a new name of a partition (GPT, Apple, Amiga and the other labels that have names).
    Result<void> set_partition_name(u32 number, const std::string& name);
    /// Queues a new type of a partition: a key of dc::fs::partition_kinds().
    Result<void> set_partition_kind(u32 number, std::string_view kind);
    /// Queues the boot flag of a partition (the MBR active flag, the GPT legacy BIOS bootable attribute).
    Result<void> set_bootable(u32 number, bool bootable);
    /// Keeps a partition of the preview as the source of the next paste_partition(), as Copy of GParted does.
    Result<void> copy_partition(u32 number);
    /// Queues a copy of the copied partition, with its data, at the start of the selected free space. An empty size
    /// is the size of the source. It gives the number of the new partition. It fails with conflict when nothing was
    /// copied or no free space is selected.
    Result<u32> paste_partition(std::string_view size = {});
    /// Queues an erase of a partition: a quick erase of its signatures, or a secure erase of all its sectors.
    Result<void> erase_partition(u32 number, EraseMode mode);
    /// Queues an erase of the whole drive, with its table. It fails with conflict when there is no report yet.
    Result<void> erase_drive(EraseMode mode);
    /// Gives the partition that Copy keeps for Paste, if there is one.
    [[nodiscard]] std::optional<u32> copied_partition() const noexcept { return clipboard_; }
    /// Removes the last pending operation. It gives false when the queue is empty.
    bool undo();
    /// Removes all pending operations.
    void clear_operations();
    /// Asks the user to confirm, then does the pending operations.
    void confirm_apply();
    /// Does the pending operations on the worker thread, with no question, then reads the drive again.
    void start_apply();
    /// Asks the job to stop.
    void cancel();
    /// Checks the file system of a partition of the drive on the worker thread (read-only), then shows the report.
    /// It fails with conflict when the page is busy or operations wait for Apply.
    Result<void> start_check(u32 number);
    /// Asks the user to confirm a repair of the file system of a partition, with dc::fs::repair_warning_text().
    void confirm_repair(u32 number);
    /// Repairs the file system of a partition on the worker thread, with no question, then shows the report and
    /// reads the drive again. It fails with conflict when the page is busy or operations wait for Apply, and with
    /// unsupported in forensic mode.
    Result<void> start_repair(u32 number);
    /// Tells if Dub can repair the file system of a partition of the drive (FAT12, FAT16, FAT32, exFAT,
    /// ext2, ext3, ext4, HFS+, HFSX, NTFS).
    [[nodiscard]] bool repairable(u32 number) const;
    /// Gives the text of the last check or repair, for its dialog.
    [[nodiscard]] const std::string& check_text() const noexcept { return check_text_; }

    /// Writes the last report to a file: JSON when json is true, else text.
    [[nodiscard]] Result<void> export_report(const std::filesystem::path& file, bool json) const;
    /// Gives the facts of a partition of the preview as text: the place, the type, the flags, the file system and the
    /// alignment. The Information dialog shows it.
    [[nodiscard]] std::string partition_information(u32 number) const;

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the listed drives.
    [[nodiscard]] const std::vector<fs::RemovableDrive>& drives() const noexcept { return drives_; }
    /// Gives the last report, if there is one.
    [[nodiscard]] const std::optional<fs::PartitionReport>& report() const noexcept { return report_; }
    /// Gives the MBR viewer of the first sector of the drive, read with the last report, if there is one.
    [[nodiscard]] const std::optional<fs::MbrView>& mbr_view() const noexcept { return mbr_; }
    /// Gives the table that is shown: the table of the drive after the pending operations. It is empty when the drive
    /// has no table (or a table that the editor cannot change) and no new table is pending.
    [[nodiscard]] const std::optional<fs::PartitionLayout>& layout() const noexcept { return plan_.preview(); }
    /// Gives the queue of pending operations.
    [[nodiscard]] const PartitionPlan& plan() const noexcept { return plan_; }
    /// Tells if operations wait for Apply.
    [[nodiscard]] bool changed() const noexcept { return !plan_.empty(); }
    /// Gives the number of the selected partition, if a partition (not free space) is selected.
    [[nodiscard]] std::optional<u32> selected_partition() const;
    /// Selects the row and the block of a partition.
    void select_partition(u32 number);
    /// Selects the row and the block of the first free space. It gives false when there is none.
    bool select_free_space();
    /// Gives the model of the partition list: one row for each partition and free range, in the order of the disk.
    [[nodiscard]] const ui::TableModel& partitions_model() const noexcept { return *partitions_; }
    /// Gives the model of the pending operations: one row for each operation.
    [[nodiscard]] const ui::TableModel& operations_model() const noexcept { return *operations_; }
    /// Gives the model of the findings table: one row for each finding of the report.
    [[nodiscard]] const ui::TableModel& findings_model() const noexcept { return *findings_; }
    /// Gives the disk map.
    [[nodiscard]] const PartitionMapView& map() const noexcept { return *map_; }
    /// Gives the items of the Partition menu for the selection, with their enabled state.
    [[nodiscard]] std::vector<ui::MenuItem> partition_menu_items();
    /// Gives the items of the Device menu, with their enabled state.
    [[nodiscard]] std::vector<ui::MenuItem> device_menu_items();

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
        std::map<u32, fs::ResizeLimits> limits;     ///< The sizes of each file system that Dub can resize.
        std::optional<fs::MbrView> mbr;             ///< The first sector, for the MBR viewer.
    };
    /// One row of the partition list and one block of the map.
    struct Row {
        u64 first{0};   ///< The first sector.
        u64 end{0};     ///< The sector after the last one.
        u32 number{0};  ///< The partition, or 0 for free space.
    };

    /// Makes the widgets.
    void build();
    /// Makes the toolbar: the Device and Partition menus and the buttons of GParted.
    void build_toolbar(ui::Stack& page);
    /// Gives the target of the drive list and the image field. It fails with invalid_argument when there is none.
    [[nodiscard]] Result<Target> target() const;
    /// Opens a target on the worker thread.
    [[nodiscard]] Result<PartitionEditor> open(const Target& target, fs::DriveAccess access);
    /// Reads the report (with a deep scan when deep is true) and the table of an editor on the worker thread.
    [[nodiscard]] Result<Snapshot> snapshot(PartitionEditor& editor, bool deep,
                                            const std::function<void(f64)>& progress);
    /// Runs a job that opens the target with an access, runs the change (it can be empty), then reads the drive, also
    /// after a failed change, so that the page shows the drive as it is.
    void run_job(State state, const std::string& job, fs::DriveAccess access,
                 std::function<Result<std::string>(PartitionEditor&, const std::function<void(f64)>&)> change);
    /// Shows the result of a job: the report and the table, or the error of the read. A failed change shows its
    /// error after the new report.
    void apply(Result<Snapshot> snapshot, const std::string& done, const std::optional<Error>& change_error);
    /// Gives the progress function of a job, which posts the fraction to the bar and the Jobs rail.
    [[nodiscard]] std::function<void(f64)> progress_function(const std::string& job);
    /// Checks that an operation can be queued: idle, with a report.
    [[nodiscard]] Result<void> check_edit() const;
    /// Checks that an operation on a partition can be queued, and gives its entry in the preview.
    [[nodiscard]] Result<fs::LayoutEntry> check_partition(u32 number) const;
    /// Queues an operation and shows the result. It gives the partition of the operation.
    Result<u32> queue(PartitionOp op);
    /// Fills the partition list and the disk map from the preview and the volumes of the report, and keeps the
    /// selection on the same partition when it is still there.
    void update_partitions();
    /// Fills the list of pending operations.
    void update_operations();
    /// Fills the findings table and the summary line from the report.
    void update_findings();
    /// Gives the file system and the label of a partition of the preview for the list.
    [[nodiscard]] std::pair<std::string, std::string> volume_of(u32 number) const;
    /// Selects a row of the list and the block of the map, then enables the controls.
    void select_row(usize row);
    /// Enables the controls that fit the state.
    void set_state(State state);
    /// Opens a menu under a widget.
    void open_menu(const ui::Widget& anchor, std::vector<ui::MenuItem> items);
    /// Shows the dialog of a new partition in the selected free space.
    void new_partition_dialog();
    /// Shows the Resize/Move dialog of the selected partition.
    void resize_dialog();
    /// Tells if a new size of a partition resizes its file system, and checks the size against the limits.
    [[nodiscard]] Result<bool> fit_volume(u32 number, u64 sectors) const;
    /// Shows the dialog of the file system and the label of a format.
    void format_dialog(fs::VolumeKind kind);
    /// Shows the dialog of the name of the selected partition.
    void name_dialog();
    /// Shows the dialog of the size of a paste in the selected free space.
    void paste_dialog();
    /// Asks the user to confirm an erase of the selected partition (number 0: the whole drive), then queues it.
    void erase_dialog(u32 number, EraseMode mode);
    /// Gives the menu items of the erase modes, which call erase_dialog() for a partition (0: the whole drive).
    [[nodiscard]] std::vector<ui::MenuItem> erase_items(u32 number, bool enabled);
    /// Shows the facts of the selected partition.
    void information_dialog();
    /// Shows the MBR viewer: the fields of the first sector, the name of its boot code and a dump.
    void mbr_dialog();
    /// Adds Cancel and an OK button that runs an action to a dialog and shows it. A failed action shows a notice
    /// with a title.
    void show_form(std::unique_ptr<ui::Dialog> dialog, const std::string& ok, std::function<Result<void>()> action,
                   const char* fail_title);
    /// Shows the notice of a failed operation, or nothing for a success.
    void report_result(const Result<void>& result, const char* title);
    /// Shows the text of a check or a repair in a read-only text area.
    void check_result_dialog(const std::string& title);
    /// Asks for a disk image file with the file dialog.
    void choose_image();
    /// Asks for the file of an export with the save dialog.
    void choose_export(bool json);

    DiscSource& source_;
    State state_{State::idle};
    std::vector<fs::RemovableDrive> drives_;
    std::optional<fs::PartitionReport> report_;
    std::optional<fs::MbrView> mbr_;          ///< The first sector of the drive, for the MBR viewer.
    PartitionPlan plan_;                      ///< The table of the drive and the pending operations.
    std::optional<u32> clipboard_;            ///< The partition that Copy keeps for Paste.
    std::string layout_problem_;              ///< Why the table of the drive cannot change.
    std::map<u32, fs::ResizeLimits> limits_;  ///< The sizes of each file system of the drive that Dub can resize.
    bool deep_{false};
    std::vector<Row> rows_;  ///< The rows of the list and the blocks of the map, in the order of the disk.
    std::shared_ptr<ui::StringTableModel> partitions_;
    std::shared_ptr<ui::StringTableModel> operations_;
    std::shared_ptr<ui::StringTableModel> findings_;
    std::string check_text_;           ///< The report of the last check or repair.
    std::function<void()> after_job_;  ///< Runs once on the UI thread after the next job (the result dialog).

    ui::Dropdown* drive_list_{nullptr};
    ui::Button* refresh_button_{nullptr};
    ui::TextField* image_field_{nullptr};
    ui::Button* image_button_{nullptr};
    ui::CheckBox* deep_box_{nullptr};
    ui::Button* read_button_{nullptr};
    ui::Button* device_button_{nullptr};
    ui::Button* partition_button_{nullptr};
    ui::Button* new_button_{nullptr};
    ui::Button* delete_button_{nullptr};
    ui::Button* resize_button_{nullptr};
    ui::Button* copy_button_{nullptr};
    ui::Button* paste_button_{nullptr};
    ui::Button* format_button_{nullptr};
    ui::Button* info_button_{nullptr};
    ui::Button* undo_button_{nullptr};
    ui::Button* clear_button_{nullptr};
    ui::Button* apply_button_{nullptr};
    ui::Label* summary_{nullptr};
    PartitionMapView* map_{nullptr};
    ui::Table* table_{nullptr};
    ui::Table* operations_table_{nullptr};
    ui::Table* findings_table_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
    ui::Button* cancel_button_{nullptr};
};

}  // namespace dc::dub::app
