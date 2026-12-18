// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "partition_page.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/time_format.hpp>
#include <deckcast/dub/usb_write.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <initializer_list>
#include <utility>

namespace dc::dub::app {

namespace {

/// The file systems of the format list, in its order.
constexpr std::array<fs::VolumeKind, 3> kVolumeKinds{fs::VolumeKind::fat32, fs::VolumeKind::exfat,
                                                     fs::VolumeKind::ntfs};

/// The schemes of the new table list, in its order.
constexpr std::array<fs::PartitionScheme, 2> kSchemes{fs::PartitionScheme::gpt, fs::PartitionScheme::mbr};

/// The columns of the partitions table.
enum PartCol : usize { kNumber, kStart, kSize, kType, kFileSystem, kLabel, kPartColumnCount };

/// The columns of the findings table.
enum FindCol : usize { kLevel, kFinding, kFindColumnCount };

/// Gives a column with a title, a width and a flex.
ui::Column column(const char* title, f32 width, f32 flex = 0.0f) {
    ui::Column c;
    c.title = title;
    c.width = width;
    c.flex = flex;
    c.sortable = false;
    return c;
}

/// Puts rows in a model and tells the table when the count changed.
void set_rows(ui::Root& root, ui::Table& table, ui::StringTableModel& model,
              std::vector<std::vector<std::string>> rows) {
    const usize old_count = model.row_count();
    model.set_rows(std::move(rows));
    if (model.row_count() != old_count) {
        table.rows_changed(root.context());
    }
    root.context().invalidate();
}

/// Gives the sector after the end of the space after a partition: the next partition or the end of the usable
/// sectors, rounded down to a whole MiB when that is past the end of the partition.
u64 end_of_space_after(const fs::PartitionLayout& layout, const fs::LayoutEntry& entry) {
    u64 limit = layout.last_usable() + 1;
    for (const auto& other : layout.entries()) {
        if (other.number != entry.number && other.logical == entry.logical && other.first >= entry.end()) {
            limit = std::min(limit, other.first);
        }
    }
    const u64 align = fs::PartitionLayout::align_bytes / layout.sector_bytes();
    const u64 rounded = limit / align * align;
    return rounded > entry.end() ? rounded : limit;
}

}  // namespace

/// Keeps the references, makes the widgets and lists the drives.
PartitionPage::PartitionPage(ui::Root& root, Shell& shell, Poster post, DiscSource& source)
    : PageBase(root, shell, std::move(post)),
      source_(source),
      partitions_(std::make_shared<ui::StringTableModel>()),
      findings_(std::make_shared<ui::StringTableModel>()) {
    build();
    refresh_drives();
    set_state(State::idle);
}

/// Stops the job and waits for the worker.
PartitionPage::~PartitionPage() {
    stop_worker();
}

/// Lays out the page from the top: the drive and the image, the read row, the notices and the summary, the
/// partitions table, the edit row, the format row, the findings table and the progress.
void PartitionPage::build() {
    auto& page = shell_.page(Page::explore_partitions);
    page.set_gap(10.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Partitions", ui::TextRole::heading);
    drive_list_ = &header.emplace<ui::Dropdown>(std::vector<std::string>{"Image file"});
    drive_list_->set_fixed_size({380, 0});
    drive_list_->on_change([this](usize) { set_state(state_); });
    refresh_button_ = &header.emplace<ui::Button>("Refresh");
    refresh_button_->on_click([this] { refresh_drives(); });
    image_field_ = &header.emplace<ui::TextField>("", "A disk image file (.img, .bin, .dd, .raw)");
    image_field_->set_flex(1);
    image_field_->on_submit([this](const std::string& text) { set_image(path_from_utf8(text)); });
    image_field_->on_change([this](const std::string&) { set_state(state_); });
    image_button_ = &header.emplace<ui::Button>("Browse...");
    image_button_->on_click([this] { choose_image(); });

    auto& read_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    read_row.set_align(ui::Align::center);
    read_button_ = &read_row.emplace<ui::Button>("Read partitions", ui::ButtonKind::primary);
    read_button_->set_tooltip("Read the tables and the file systems, and look for volumes in the free space");
    read_button_->on_click([this] { start_report(); });
    deep_box_ = &read_row.emplace<ui::CheckBox>("Deep scan of the free space");
    deep_box_->on_change([this](bool checked) { deep_ = checked; });
    summary_ = &read_row.emplace<ui::Label>("", ui::TextRole::caption);
    summary_->set_flex(1);
    export_text_button_ = &read_row.emplace<ui::Button>("Export text...");
    export_text_button_->on_click([this] { choose_export(false); });
    export_json_button_ = &read_row.emplace<ui::Button>("Export JSON...");
    export_json_button_->on_click([this] { choose_export(true); });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    table_ = &page.emplace<ui::Table>(
        std::vector<ui::Column>{column("#", 48), column("Start", 110), column("Size", 100), column("Type", 200, 1),
                                column("File system", 110), column("Label", 140)},
        partitions_, ui::SelectionMode::single);
    table_->set_flex(2);
    table_->set_grid_lines(ui::GridLines::horizontal);
    table_->on_selection_change([this] { set_state(state_); });

    auto& edit_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    edit_row.set_align(ui::Align::center);
    scheme_list_ = &edit_row.emplace<ui::Dropdown>(std::vector<std::string>{"GPT", "MBR"});
    scheme_list_->set_fixed_size({80, 0});
    new_table_button_ = &edit_row.emplace<ui::Button>("New table");
    new_table_button_->set_tooltip("Replace the table with an empty table. Nothing is written before Write table.");
    new_table_button_->on_click([this] {
        if (auto made = new_table(kSchemes[std::min(scheme_list_->selected(), kSchemes.size() - 1)]); !made.ok()) {
            show_notice(ui::NoticeKind::error, "No new table", made.error().message);
        }
    });
    std::vector<std::string> kinds;
    for (const auto& k : fs::partition_kinds()) {
        kinds.emplace_back(k.name);
    }
    kind_list_ = &edit_row.emplace<ui::Dropdown>(std::move(kinds));
    kind_list_->set_fixed_size({170, 0});
    size_field_ = &edit_row.emplace<ui::TextField>("", "Size: 512M, 4G, or empty for the rest");
    size_field_->set_fixed_size({200, 0});
    add_button_ = &edit_row.emplace<ui::Button>("Add");
    add_button_->on_click([this] {
        const auto kind = fs::partition_kinds()[std::min(kind_list_->selected(), fs::partition_kinds().size() - 1)];
        if (auto added = add_partition(kind.key, size_field_->text()); !added.ok()) {
            show_notice(ui::NoticeKind::error, "The partition was not added", added.error().message);
        }
    });
    resize_button_ = &edit_row.emplace<ui::Button>("Resize");
    resize_button_->set_tooltip("Set the size of the selected partition. The file system in it does not change.");
    resize_button_->on_click([this] {
        if (const auto number = selected_partition()) {
            if (auto resized = resize_partition(*number, size_field_->text()); !resized.ok()) {
                show_notice(ui::NoticeKind::error, "The partition was not resized", resized.error().message);
            }
        }
    });
    remove_button_ = &edit_row.emplace<ui::Button>("Delete");
    remove_button_->on_click([this] {
        if (const auto number = selected_partition()) {
            if (auto removed = remove_partition(*number); !removed.ok()) {
                show_notice(ui::NoticeKind::error, "The partition was not deleted", removed.error().message);
            }
        }
    });
    discard_button_ = &edit_row.emplace<ui::Button>("Undo changes");
    discard_button_->on_click([this] { discard_changes(); });
    write_button_ = &edit_row.emplace<ui::Button>("Write table...", ui::ButtonKind::primary);
    write_button_->on_click([this] { confirm_write(); });

    auto& format_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    format_row.set_align(ui::Align::center);
    format_row.emplace<ui::Label>("Format the selected partition as", ui::TextRole::caption);
    fs_list_ = &format_row.emplace<ui::Dropdown>(std::vector<std::string>{"FAT32", "exFAT", "NTFS"});
    fs_list_->set_fixed_size({100, 0});
    label_field_ = &format_row.emplace<ui::TextField>("", "Volume label");
    label_field_->set_fixed_size({200, 0});
    format_button_ = &format_row.emplace<ui::Button>("Format...");
    format_button_->on_click([this] { confirm_format(); });

    findings_table_ = &page.emplace<ui::Table>(std::vector<ui::Column>{column("Level", 90), column("Finding", 400, 1)},
                                               findings_, ui::SelectionMode::single);
    findings_table_->set_flex(1);
    findings_table_->set_grid_lines(ui::GridLines::horizontal);

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
    cancel_button_ = &progress_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
}

/// Asks the source for the drives and puts them before the "Image file" entry. The selected drive stays selected.
void PartitionPage::refresh_drives() {
    if (state_ != State::idle) {
        return;
    }
    const usize old = drive_list_->selected();
    const std::string device = old < drives_.size() ? drives_[old].device : std::string();
    drives_ = source_.usb_drives();
    std::vector<std::string> labels;
    usize selected = drives_.empty()                                                            ? 0
                     : old >= drives_.size() && device.empty() && !image_field_->text().empty() ? drives_.size()
                                                                                                : 0;
    for (usize i = 0; i < drives_.size(); ++i) {
        labels.push_back(describe_removable_drive(drives_[i]));
        if (drives_[i].device == device) {
            selected = i;
        }
    }
    labels.emplace_back("Image file");
    drive_list_->set_options(std::move(labels));
    drive_list_->set_selected(selected);
    set_state(state_);
}

/// Selects the row of the drive in the list.
void PartitionPage::choose_drive(const std::string& device) {
    for (usize i = 0; i < drives_.size(); ++i) {
        if (drives_[i].device == device) {
            drive_list_->set_selected(i);
        }
    }
    set_state(state_);
}

/// Puts the path in the image field and selects the "Image file" entry.
void PartitionPage::set_image(const std::filesystem::path& image) {
    image_field_->set_text(path_to_utf8(image));
    drive_list_->set_selected(drives_.size());
    set_state(state_);
}

/// Keeps the choice and shows it in the box.
void PartitionPage::set_deep_scan(bool deep) {
    deep_ = deep;
    deep_box_->set_checked(deep);
}

/// Reads the drive list and the image field.
Result<PartitionPage::Target> PartitionPage::target() const {
    const usize i = drive_list_->selected();
    if (i < drives_.size()) {
        return Target{drives_[i].device, {}, describe_removable_drive(drives_[i])};
    }
    if (image_field_->text().empty()) {
        return fail(ErrorCode::invalid_argument, "Select a drive, or a disk image file");
    }
    return Target{{}, path_from_utf8(image_field_->text()), image_field_->text()};
}

/// Opens a drive with the source, or an image file with PartitionEditor::open_image().
Result<PartitionEditor> PartitionPage::open(const Target& target, fs::DriveAccess access) {
    if (target.device.empty()) {
        return PartitionEditor::open_image(target.image, access);
    }
    auto drive = source_.open_usb(target.device, access);
    if (!drive.ok()) {
        return drive.error();
    }
    return PartitionEditor(std::move(drive).value());
}

/// Makes the report, then reads the table. A table that the editor cannot change gives its reason and no layout.
Result<PartitionPage::Snapshot> PartitionPage::snapshot(PartitionEditor& editor, bool deep,
                                                        const std::function<void(f64)>& progress) {
    fs::PartitionScanOptions options;
    options.deep = deep;
    options.progress = progress;
    options.cancel = &cancel_;
    auto report = editor.report(options);
    if (!report.ok()) {
        return report.error();
    }
    Snapshot snap{std::move(report).value(), std::nullopt, {}};
    auto layout = editor.layout();
    if (layout.ok()) {
        snap.layout = std::move(layout).value();
    } else if (layout.error().code != ErrorCode::not_found) {
        snap.layout_problem = layout.error().message;
    }
    return snap;
}

/// Opens the target, runs the change, reads the drive again and posts the result.
void PartitionPage::run_job(
    State state, const std::string& job, fs::DriveAccess access,
    std::function<Result<std::string>(PartitionEditor&, const std::function<void(f64)>&)> change) {
    auto chosen = target();
    if (!chosen.ok()) {
        show_notice(ui::NoticeKind::error, "No drive", chosen.error().message);
        return;
    }
    set_state(state);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Starting");
    shell_.set_job(job + " · " + chosen.value().text, "Starting", 0.0f);
    run_worker([this, t = std::move(chosen).value(), access, deep = deep_, change = std::move(change),
                progress = progress_function(job)] {
        auto result = [&]() -> Result<std::pair<Snapshot, std::string>> {
            auto editor = open(t, access);
            if (!editor.ok()) {
                return editor.error();
            }
            std::string done;
            if (change) {
                auto changed = change(editor.value(), progress);
                if (!changed.ok()) {
                    return changed.error();
                }
                done = std::move(changed).value();
            }
            auto snap = snapshot(editor.value(), deep, change ? std::function<void(f64)>{} : progress);
            if (!snap.ok()) {
                return snap.error();
            }
            return std::pair{std::move(snap).value(), std::move(done)};
        }();
        post_([this, result = std::move(result)]() mutable {
            if (!result.ok()) {
                apply(result.error(), "");
                return;
            }
            auto [snap, done] = std::move(result).value();
            apply(std::move(snap), done);
        });
    });
}

/// Reads the drive for reads only.
void PartitionPage::start_report() {
    if (state_ != State::idle) {
        return;
    }
    run_job(State::reading, "Partitions", fs::DriveAccess::read_only, {});
}

/// Ends the job, shows the error or keeps the report and the table, and shows the result.
void PartitionPage::apply(Result<Snapshot> snapshot, const std::string& done) {
    const State was = state_;
    shell_.set_job("", "", 0.0f);
    set_state(State::idle);
    if (!snapshot.ok()) {
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        const bool cancelled = cancel_ && snapshot.error().code == ErrorCode::conflict;
        const char* title = was == State::writing      ? "The partition table was not written"
                            : was == State::formatting ? "The partition was not formatted"
                                                       : "The partitions could not be read";
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error, cancelled ? "Cancelled" : title,
                    snapshot.error().message);
        return;
    }
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    auto snap = std::move(snapshot).value();
    report_ = std::move(snap.report);
    disk_ = snap.layout;
    pending_ = std::move(snap.layout);
    layout_problem_ = std::move(snap.layout_problem);
    changed_ = false;
    update_partitions();
    update_findings();
    set_state(State::idle);
    if (!done.empty()) {
        show_notice(ui::NoticeKind::success, done, "Dub read the drive again. The table shows the new state.");
    } else if (!layout_problem_.empty()) {
        show_notice(ui::NoticeKind::warning, "The table cannot be changed here",
                    layout_problem_ + ". The findings tell more. New table replaces it.");
    } else if (report_->cancelled) {
        show_notice(ui::NoticeKind::warning, "The scan was cancelled",
                    "The report has the facts that the scan found before it stopped.");
    }
}

/// Gives a function that posts the fraction of the job to the bar and the Jobs rail.
std::function<void(f64)> PartitionPage::progress_function(const std::string& job) {
    return [this, job](f64 fraction) {
        /// Shows the fraction on the UI thread, while the job runs.
        post_([this, job, fraction] {
            if (state_ == State::idle) {
                return;
            }
            const int percent = static_cast<int>(fraction * 100.0);
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text(std::to_string(percent) + "%");
            shell_.set_job(job, std::to_string(percent) + "%", static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
}

/// Fails when the page is busy or has no report.
Result<void> PartitionPage::check_edit() const {
    if (state_ != State::idle) {
        return fail(ErrorCode::conflict, "Wait until the job ends");
    }
    if (!report_) {
        return fail(ErrorCode::conflict, "Select Read partitions first");
    }
    return {};
}

/// Marks the change and shows the table.
void PartitionPage::edited() {
    changed_ = true;
    update_partitions();
    set_state(state_);
    show_notice(ui::NoticeKind::info, "Changes wait", "Nothing is written to the drive before Write table.");
}

/// Makes the empty layout for the size of the drive in the report.
Result<void> PartitionPage::new_table(fs::PartitionScheme scheme) {
    if (auto ok = check_edit(); !ok.ok()) {
        return ok;
    }
    const u32 sector = disk_ ? disk_->sector_bytes() : report_->sector_bytes;
    auto made = fs::PartitionLayout::make(scheme, report_->disk_bytes, sector);
    if (!made.ok()) {
        return made.error();
    }
    pending_ = std::move(made).value();
    edited();
    return {};
}

/// Adds an entry of the kind with the MBR type and the GPT type of the kind.
Result<u32> PartitionPage::add_partition(std::string_view kind, std::string_view size) {
    if (auto ok = check_edit(); !ok.ok()) {
        return ok.error();
    }
    if (!pending_) {
        return fail(ErrorCode::conflict, "The drive has no partition table. Make a new table first.");
    }
    const auto* k = fs::find_partition_kind(kind);
    if (k == nullptr) {
        return fail(ErrorCode::invalid_argument, "Unknown partition kind: " + std::string(kind));
    }
    auto sectors = parse_partition_size(size, pending_->sector_bytes());
    if (!sectors.ok()) {
        return sectors.error();
    }
    fs::LayoutEntry entry;
    entry.sectors = sectors.value();
    entry.mbr_type = k->mbr_type;
    entry.type_guid = fs::parse_guid(k->gpt_type).value_or(std::array<u8, 16>{});
    auto number = pending_->add(entry);
    if (!number.ok()) {
        return number;
    }
    edited();
    select_partition(number.value());
    return number;
}

/// Removes the entry from the table that waits.
Result<void> PartitionPage::remove_partition(u32 number) {
    if (auto ok = check_edit(); !ok.ok()) {
        return ok;
    }
    if (!pending_) {
        return fail(ErrorCode::conflict, "The drive has no partition table");
    }
    if (auto removed = pending_->remove(number); !removed.ok()) {
        return removed;
    }
    edited();
    return {};
}

/// Sets the new size. An empty size (0) grows the partition to the next partition or the end of the usable space.
Result<void> PartitionPage::resize_partition(u32 number, std::string_view size) {
    if (auto ok = check_edit(); !ok.ok()) {
        return ok;
    }
    if (!pending_) {
        return fail(ErrorCode::conflict, "The drive has no partition table");
    }
    const auto* entry = pending_->find(number);
    if (entry == nullptr) {
        return fail(ErrorCode::not_found, "There is no partition " + std::to_string(number));
    }
    auto sectors = parse_partition_size(size, pending_->sector_bytes());
    if (!sectors.ok()) {
        return sectors.error();
    }
    const u64 want = sectors.value() != 0 ? sectors.value() : end_of_space_after(*pending_, *entry) - entry->first;
    if (auto resized = pending_->resize(number, want); !resized.ok()) {
        return resized;
    }
    edited();
    select_partition(number);
    return {};
}

/// Puts the table of the drive back.
void PartitionPage::discard_changes() {
    if (state_ != State::idle) {
        return;
    }
    pending_ = disk_;
    changed_ = false;
    update_partitions();
    set_state(state_);
    show_notice(ui::NoticeKind::info, "", "");
}

/// Shows the dialog with the drive and the table that waits.
void PartitionPage::confirm_write() {
    auto chosen = target();
    if (state_ != State::idle || !changed_ || !pending_ || !chosen.ok()) {
        return;
    }
    if (auto valid = pending_->validate(); !valid.ok()) {
        show_notice(ui::NoticeKind::error, "The table is not valid", valid.error().message);
        return;
    }
    const std::string text =
        "Dub writes this partition table to " + chosen.value().text +
        ". Partitions that are not in it can no longer be opened, and their data can be lost:\n\n" +
        partition_layout_text(*pending_);
    auto dialog = std::make_unique<ui::Dialog>("Write the partition table?", 600.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(text, ui::TextRole::body));
    label.set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button("Write table", [this] { post_([this] { start_write(); }); }, ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Writes the table that waits on the worker thread.
void PartitionPage::start_write() {
    if (state_ != State::idle || !pending_) {
        return;
    }
    run_job(State::writing, "Write table", fs::DriveAccess::read_write,
            [layout = *pending_](PartitionEditor& editor, const std::function<void(f64)>&) -> Result<std::string> {
                if (auto written = editor.write(layout); !written.ok()) {
                    return written.error();
                }
                return std::string("Partition table written");
            });
}

/// Shows the dialog with the partition, the file system and the label.
void PartitionPage::confirm_format() {
    const auto number = selected_partition();
    auto chosen = target();
    if (state_ != State::idle || !number || !pending_ || !chosen.ok()) {
        return;
    }
    if (changed_) {
        show_notice(ui::NoticeKind::warning, "Write the table first",
                    "Changes to the table wait. Write the table or undo the changes, then format.");
        return;
    }
    fs::FormatOptions options;
    options.kind = kVolumeKinds[std::min(fs_list_->selected(), kVolumeKinds.size() - 1)];
    options.label = label_field_->text();
    const auto* entry = pending_->find(*number);
    const std::string text = "All data on partition " + std::to_string(*number) + " (" +
                             format_size(entry->sectors * pending_->sector_bytes()) + ") of " + chosen.value().text +
                             " will be removed. Dub writes a new, empty " + fs::to_string(options.kind) +
                             " file system on it and sets its partition type.";
    auto dialog = std::make_unique<ui::Dialog>("Format this partition?", 560.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(text, ui::TextRole::body));
    label.set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button(
        "Format", [this, n = *number, options] { post_([this, n, options] { start_format(n, options); }); },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Formats the partition on the worker thread.
void PartitionPage::start_format(u32 number, const fs::FormatOptions& options) {
    if (state_ != State::idle) {
        return;
    }
    if (changed_) {
        show_notice(ui::NoticeKind::warning, "Write the table first",
                    "Changes to the table wait. Write the table or undo the changes, then format.");
        return;
    }
    run_job(State::formatting, "Format", fs::DriveAccess::read_write,
            [this, number, options](PartitionEditor& editor,
                                    const std::function<void(f64)>& progress) -> Result<std::string> {
                auto entry = editor.format(number, options, progress, &cancel_);
                if (!entry.ok()) {
                    return entry.error();
                }
                return "Partition " + std::to_string(number) + " formatted as " + fs::to_string(options.kind);
            });
}

/// Asks the worker to stop.
void PartitionPage::cancel() {
    if (state_ != State::idle) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Writes the text or the JSON of the report.
Result<void> PartitionPage::export_report(const std::filesystem::path& file, bool json) const {
    if (!report_) {
        return fail(ErrorCode::conflict, "There is no report yet");
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    const std::string text = json ? fs::partition_report_json(*report_) : fs::partition_report_text(*report_);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    return {};
}

/// Reads the partition of the selected row.
std::optional<u32> PartitionPage::selected_partition() const {
    const auto rows = table_->selected_rows();
    if (rows.empty() || rows.front() >= row_numbers_.size() || row_numbers_[rows.front()] == 0) {
        return std::nullopt;
    }
    return row_numbers_[rows.front()];
}

/// Finds the row of the partition and selects it.
void PartitionPage::select_partition(u32 number) {
    const auto it = std::find(row_numbers_.begin(), row_numbers_.end(), number);
    if (it != row_numbers_.end() && number != 0) {
        table_->preselect(static_cast<usize>(it - row_numbers_.begin()));
    }
    set_state(state_);
}

/// Makes one row for each entry of the table that waits, with the file system of the report when the partition is
/// at the same place, and one row for each free range. With no table, the rows come from the report.
void PartitionPage::update_partitions() {
    std::vector<std::vector<std::string>> rows;
    row_numbers_.clear();
    if (pending_) {
        const u64 sector = pending_->sector_bytes();
        std::vector<std::pair<u64, std::vector<std::string>>> sorted;
        for (const auto& e : pending_->entries()) {
            std::vector<std::string> row(kPartColumnCount);
            row[kNumber] = std::to_string(e.number);
            row[kStart] = std::to_string(e.first);
            row[kSize] = format_size(e.sectors * sector);
            row[kType] =
                layout_entry_type(*pending_, e) + (e.logical ? ", logical" : "") + (e.bootable ? ", bootable" : "");
            if (report_) {
                for (const auto& d : report_->partitions) {
                    if (d.partition.number == e.number && d.partition.offset == e.first * sector && d.volume) {
                        row[kFileSystem] = d.volume->file_system;
                        row[kLabel] = d.volume->label;
                    }
                }
            }
            sorted.emplace_back(e.first, std::move(row));
        }
        for (const auto& [first, end] : pending_->free_ranges()) {
            std::vector<std::string> row(kPartColumnCount);
            row[kStart] = std::to_string(first);
            row[kSize] = format_size((end - first) * sector);
            row[kType] = "Free space";
            sorted.emplace_back(first, std::move(row));
        }
        std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (auto& [first, row] : sorted) {
            row_numbers_.push_back(row[kNumber].empty() ? 0 : static_cast<u32>(std::stoul(row[kNumber])));
            rows.push_back(std::move(row));
        }
    } else if (report_) {
        for (const auto& d : report_->partitions) {
            std::vector<std::string> row(kPartColumnCount);
            row[kNumber] = std::to_string(d.partition.number);
            row[kStart] = std::to_string(d.partition.offset / report_->sector_bytes);
            row[kSize] = format_size(d.partition.bytes);
            row[kType] = d.partition.type;
            if (d.volume) {
                row[kFileSystem] = d.volume->file_system;
                row[kLabel] = d.volume->label;
            }
            row_numbers_.push_back(0);
            rows.push_back(std::move(row));
        }
    }
    set_rows(root_, *table_, *partitions_, std::move(rows));
}

/// Makes one row for each finding and the summary line of the scheme, the size and the volumes found.
void PartitionPage::update_findings() {
    std::vector<std::vector<std::string>> rows;
    if (report_) {
        for (const auto& f : report_->findings) {
            std::vector<std::string> row(kFindColumnCount);
            row[kLevel] = fs::to_string(f.level);
            row[kFinding] = f.text;
            rows.push_back(std::move(row));
        }
        std::string summary = std::string(partition_scheme_name(report_->table.scheme)) + ", " +
                              format_size(report_->disk_bytes) + ", " + std::to_string(report_->partitions.size()) +
                              (report_->partitions.size() == 1 ? " partition" : " partitions");
        if (!report_->found.empty()) {
            summary += ", " + std::to_string(report_->found.size()) + " volume(s) in the free space";
        }
        summary_->set_text(summary);
    } else {
        summary_->set_text("");
    }
    set_rows(root_, *findings_table_, *findings_, std::move(rows));
}

/// Keeps the state and enables the controls that fit it.
void PartitionPage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::idle;
    const bool image = drive_list_->selected() >= drives_.size();
    const bool has_target = !image || !image_field_->text().empty();
    const bool partition = selected_partition().has_value();
    drive_list_->set_enabled(idle);
    refresh_button_->set_enabled(idle);
    image_field_->set_enabled(idle && image);
    image_button_->set_enabled(idle);
    deep_box_->set_enabled(idle);
    read_button_->set_enabled(idle && has_target);
    export_text_button_->set_enabled(idle && report_.has_value());
    export_json_button_->set_enabled(idle && report_.has_value());
    for (auto* w : std::initializer_list<ui::Widget*>{scheme_list_, new_table_button_}) {
        w->set_enabled(idle && report_.has_value());
    }
    for (auto* w : std::initializer_list<ui::Widget*>{kind_list_, size_field_, add_button_}) {
        w->set_enabled(idle && pending_.has_value());
    }
    resize_button_->set_enabled(idle && partition);
    remove_button_->set_enabled(idle && partition);
    discard_button_->set_enabled(idle && changed_);
    write_button_->set_enabled(idle && changed_);
    fs_list_->set_enabled(idle);
    label_field_->set_enabled(idle);
    format_button_->set_enabled(idle && partition && !changed_);
    cancel_button_->set_enabled(!idle);
    relayout();
}

/// Shows the file dialog for a disk image, then selects it.
void PartitionPage::choose_image() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Select the disk image";
    options.filters = {{"Disk images", {"*.img", "*.bin", "*.dd", "*.raw", "*.ima"}}, {"All files", {"*"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            set_image(result.paths.front());
        }
    });
}

/// Shows the save dialog, then writes the report.
void PartitionPage::choose_export(bool json) {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = json ? "Save the report as JSON" : "Save the report as text";
    options.filters = {json ? ui::FileFilter{"JSON files", {"*.json"}} : ui::FileFilter{"Text files", {"*.txt"}},
                       {"All files", {"*"}}};
    options.file_name = json ? "partitions.json" : "partitions.txt";
    ui::show_file_dialog(root_.context(), std::move(options), [this, json](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            if (auto written = export_report(result.paths.front(), json); !written.ok()) {
                show_notice(ui::NoticeKind::error, "The report was not saved", written.error().message);
            } else {
                show_notice(ui::NoticeKind::success, "Report saved", path_to_utf8(result.paths.front()));
            }
        }
    });
}

}  // namespace dc::dub::app
