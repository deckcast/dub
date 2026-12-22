// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "partition_page.hpp"
#include "erase_menu.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/time_format.hpp>
#include <deckcast/dub/usb_write.hpp>
#include <deckcast/fs/volume_check.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <utility>

namespace dc::dub::app {

namespace {

/// The file systems of a format, in the order of the menus.
constexpr std::array<fs::VolumeKind, 3> kVolumeKinds{fs::VolumeKind::fat32, fs::VolumeKind::exfat,
                                                     fs::VolumeKind::ntfs};

/// The columns of the findings table.
enum FindCol : usize { kLevel, kFinding, kFindColumnCount };

/// The width of the labels of the dialog forms, in pixels.
constexpr f32 kFormLabelWidth = 150.0f;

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

/// Reads a space as sectors: empty gives nothing, "0" gives 0, and other text is a size of parse_partition_size().
Result<std::optional<u64>> parse_space(std::string_view text, u32 sector_bytes) {
    if (text.find_first_not_of(' ') == std::string_view::npos) {
        return std::optional<u64>{};
    }
    if (text.find_first_not_of("0 ") == std::string_view::npos) {
        return std::optional<u64>{0};
    }
    auto sectors = parse_partition_size(text, sector_bytes);
    if (!sectors.ok()) {
        return sectors.error();
    }
    return std::optional<u64>{sectors.value()};
}

/// Rounds a sector up to a multiple of an alignment.
u64 align_up(u64 sector, u64 align) {
    return align <= 1 ? sector : (sector + align - 1) / align * align;
}

/// Adds a row of a label and a widget to a form, and gives the widget.
template <class T, class... Args>
T& form_row(ui::Stack& body, const char* label, Args&&... args) {
    auto& row = body.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    row.set_align(ui::Align::center);
    row.emplace<ui::Label>(label, ui::TextRole::body).set_fixed_size({kFormLabelWidth, 0});
    auto& widget = row.emplace<T>(std::forward<Args>(args)...);
    widget.set_flex(1);
    return widget;
}

/// Gives a menu command that is enabled or not.
ui::MenuItem command(std::string text, std::function<void()> action, bool enabled) {
    ui::MenuItem item(std::move(text), std::move(action));
    item.enabled = enabled;
    return item;
}

/// Gives the names of the partition kinds, in their order.
std::vector<std::string> kind_names() {
    std::vector<std::string> names;
    for (const auto& k : fs::partition_kinds()) {
        names.emplace_back(k.name);
    }
    return names;
}

}  // namespace

/// Keeps the references, makes the widgets and lists the drives.
PartitionPage::PartitionPage(ui::Root& root, Shell& shell, Poster post, DiscSource& source)
    : PageBase(root, shell, std::move(post)),
      source_(source),
      partitions_(std::make_shared<ui::StringTableModel>()),
      operations_(std::make_shared<ui::StringTableModel>()),
      findings_(std::make_shared<ui::StringTableModel>()) {
    build();
    refresh_drives();
    update_partitions();
    set_state(State::idle);
}

/// Stops the job and waits for the worker.
PartitionPage::~PartitionPage() {
    stop_worker();
}

/// Lays out the page from the top, as GParted does: the device row, the toolbar, the notices, the summary line, the
/// disk map, the partition list, the pending operations next to the findings, and the progress.
void PartitionPage::build() {
    auto& page = shell_.page(Page::explore_partitions);
    page.set_gap(10.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Partitions", ui::TextRole::heading);
    drive_list_ = &header.emplace<ui::Dropdown>(std::vector<std::string>{"Image file"});
    drive_list_->set_fixed_size({360, 0});
    drive_list_->on_change([this](usize) { set_state(state_); });
    refresh_button_ = &header.emplace<ui::Button>("Refresh");
    refresh_button_->on_click([this] { refresh_drives(); });
    image_field_ = &header.emplace<ui::TextField>("", "A disk image file (.img, .bin, .dd, .raw)");
    image_field_->set_flex(1);
    image_field_->on_submit([this](const std::string& text) { set_image(path_from_utf8(text)); });
    image_field_->on_change([this](const std::string&) { set_state(state_); });
    image_button_ = &header.emplace<ui::Button>("Browse...");
    image_button_->on_click([this] { choose_image(); });
    deep_box_ = &header.emplace<ui::CheckBox>("Deep scan");
    deep_box_->set_tooltip("Read each sector of the free space to find lost volumes");
    deep_box_->on_change([this](bool checked) { deep_ = checked; });
    read_button_ = &header.emplace<ui::Button>("Read", ui::ButtonKind::primary);
    read_button_->set_tooltip("Read the table and the file systems, and look for volumes in the free space");
    read_button_->on_click([this] { start_report(); });

    build_toolbar(page);

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    summary_ = &page.emplace<ui::Label>("", ui::TextRole::caption);
    map_ = &page.emplace<PartitionMapView>();
    map_->on_select([this](usize index) { select_row(index); });
    map_->on_activate([this](usize) { information_dialog(); });
    map_->on_context([this](usize, ui::Point p) {
        if (state_ == State::idle && report_) {
            ui::Menu::open_at(root_.context(), p, partition_menu_items());
        }
    });

    table_ = &page.emplace<ui::Table>(
        std::vector<ui::Column>{column("Partition", 110), column("File system", 110), column("Label", 140),
                                column("Size", 100), column("Start", 110), column("Type", 200, 1),
                                column("Flags", 160)},
        partitions_, ui::SelectionMode::single);
    table_->set_flex(2);
    table_->set_grid_lines(ui::GridLines::horizontal);
    table_->on_selection_change([this] {
        const auto rows = table_->selected_rows();
        map_->select(rows.empty() ? PartitionMapView::npos : rows.front());
        set_state(state_);
    });
    table_->on_activate([this](usize) { information_dialog(); });

    auto& lower = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    lower.set_flex(1);
    operations_table_ = &lower.emplace<ui::Table>(std::vector<ui::Column>{column("Pending operations", 360, 1)},
                                                  operations_, ui::SelectionMode::single);
    operations_table_->set_flex(1);
    operations_table_->set_grid_lines(ui::GridLines::horizontal);
    findings_table_ = &lower.emplace<ui::Table>(std::vector<ui::Column>{column("Level", 80), column("Finding", 360, 1)},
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

/// Makes the Device and Partition menu buttons, the buttons of the toolbar of GParted (New, Delete, Resize/Move,
/// Format, Information, Undo, Clear and Apply).
void PartitionPage::build_toolbar(ui::Stack& page) {
    auto& bar = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    bar.set_align(ui::Align::center);
    device_button_ = &bar.emplace<ui::Button>("Device");
    device_button_->set_tooltip("Read the drive, create a partition table, export the report");
    device_button_->on_click([this] { open_menu(*device_button_, device_menu_items()); });
    partition_button_ = &bar.emplace<ui::Button>("Partition");
    partition_button_->set_tooltip("The operations on the selected partition or free space");
    partition_button_->on_click([this] { open_menu(*partition_button_, partition_menu_items()); });
    bar.emplace<ui::Spacer>(0.0f).set_fixed_size({4, 0});
    new_button_ = &bar.emplace<ui::Button>("New");
    new_button_->set_tooltip("Create a partition in the selected free space");
    new_button_->on_click([this] { new_partition_dialog(); });
    delete_button_ = &bar.emplace<ui::Button>("Delete");
    delete_button_->on_click([this] {
        if (const auto n = selected_partition()) {
            report_result(remove_partition(*n), "The partition was not deleted");
        }
    });
    resize_button_ = &bar.emplace<ui::Button>("Resize/Move");
    resize_button_->on_click([this] { resize_dialog(); });
    copy_button_ = &bar.emplace<ui::Button>("Copy");
    copy_button_->set_tooltip("Keep the selected partition for Paste");
    copy_button_->on_click([this] {
        if (const auto n = selected_partition()) {
            report_result(copy_partition(*n), "The partition was not copied");
        }
    });
    paste_button_ = &bar.emplace<ui::Button>("Paste");
    paste_button_->set_tooltip("Put a copy of the copied partition, with its data, in the selected free space");
    paste_button_->on_click([this] { paste_dialog(); });
    format_button_ = &bar.emplace<ui::Button>("Format as");
    format_button_->on_click([this] {
        std::vector<ui::MenuItem> items;
        for (const auto kind : kVolumeKinds) {
            items.emplace_back(fs::to_string(kind), [this, kind] { format_dialog(kind); });
        }
        open_menu(*format_button_, std::move(items));
    });
    info_button_ = &bar.emplace<ui::Button>("Info");
    info_button_->set_tooltip("The facts of the selected partition");
    info_button_->on_click([this] { information_dialog(); });
    bar.emplace<ui::Spacer>(0.0f).set_fixed_size({4, 0});
    undo_button_ = &bar.emplace<ui::Button>("Undo");
    undo_button_->set_tooltip("Remove the last pending operation");
    undo_button_->on_click([this] { undo(); });
    clear_button_ = &bar.emplace<ui::Button>("Clear");
    clear_button_->set_tooltip("Remove all pending operations");
    clear_button_->on_click([this] { clear_operations(); });
    apply_button_ = &bar.emplace<ui::Button>("Apply...", ui::ButtonKind::primary);
    apply_button_->set_tooltip("Do all pending operations on the drive");
    apply_button_->on_click([this] { confirm_apply(); });
}

/// Opens the menu below the widget.
void PartitionPage::open_menu(const ui::Widget& anchor, std::vector<ui::MenuItem> items) {
    ui::PopupOptions options;
    options.anchor = anchor.bounds();
    ui::Menu::open(root_.context(), std::move(items), options);
}

/// Gives Read, Refresh, the submenu of the table types and the exports.
std::vector<ui::MenuItem> PartitionPage::device_menu_items() {
    const bool idle = state_ == State::idle;
    std::vector<ui::MenuItem> tables;
    for (const auto& k : partition_scheme_keys()) {
        const auto scheme = k.scheme;
        tables.push_back(command(
            partition_scheme_name(scheme),
            [this, scheme] { report_result(new_table(scheme), "No new partition table"); },
            idle && report_.has_value()));
    }
    std::vector<ui::MenuItem> items;
    items.push_back(command("Read partitions", [this] { start_report(); }, idle));
    items.push_back(command("Refresh drives", [this] { refresh_drives(); }, idle));
    items.push_back(ui::MenuItem::separator());
    ui::MenuItem create("Create partition table", std::move(tables));
    create.enabled = idle && report_.has_value();
    items.push_back(std::move(create));
    ui::MenuItem erase("Erase drive", erase_items(0, idle && report_.has_value()));
    erase.enabled = idle && report_.has_value();
    items.push_back(std::move(erase));
    items.push_back(ui::MenuItem::separator());
    items.push_back(command("View MBR...", [this] { mbr_dialog(); }, idle && mbr_.has_value()));
    items.push_back(command("Export report as text...", [this] { choose_export(false); }, idle && report_));
    items.push_back(command("Export report as JSON...", [this] { choose_export(true); }, idle && report_));
    return items;
}

/// Gives the operations of the selection: New for free space; Delete, Resize/Move, Format to, Name, Type, Boot flag
/// and Information for a partition.
std::vector<ui::MenuItem> PartitionPage::partition_menu_items() {
    const bool idle = state_ == State::idle;
    const auto number = selected_partition();
    const bool part = idle && number.has_value();
    const auto rows = table_->selected_rows();
    const bool free =
        idle && layout().has_value() && !rows.empty() && rows.front() < rows_.size() && rows_[rows.front()].number == 0;
    const fs::LayoutEntry* entry = part && layout() ? layout()->find(*number) : nullptr;

    std::vector<ui::MenuItem> formats;
    for (const auto kind : kVolumeKinds) {
        formats.push_back(command(fs::to_string(kind), [this, kind] { format_dialog(kind); }, part));
    }
    std::vector<ui::MenuItem> kinds;
    for (const auto& k : fs::partition_kinds()) {
        const std::string key(k.key);
        kinds.push_back(command(
            std::string(k.name),
            [this, key] {
                if (const auto n = selected_partition()) {
                    report_result(set_partition_kind(*n, key), "The type was not changed");
                }
            },
            part));
    }
    std::vector<ui::MenuItem> items;
    items.push_back(command("New...", [this] { new_partition_dialog(); }, free));
    items.push_back(command(
        "Delete",
        [this] {
            if (const auto n = selected_partition()) {
                report_result(remove_partition(*n), "The partition was not deleted");
            }
        },
        part));
    items.push_back(command("Resize/Move...", [this] { resize_dialog(); }, part));
    const bool resizable = part && number && volume_limits(*number).has_value();
    items.push_back(command(
        "Grow to the free space after it",
        [this] {
            if (const auto n = selected_partition()) {
                report_result(resize_partition(*n, ""), "The partition was not grown");
            }
        },
        part));
    items.push_back(command(
        "Shrink to the smallest size",
        [this] {
            if (const auto n = selected_partition()) {
                report_result(shrink_partition(*n), "The partition was not shrunk");
            }
        },
        resizable));
    items.push_back(command(
        "Copy",
        [this] {
            if (const auto n = selected_partition()) {
                report_result(copy_partition(*n), "The partition was not copied");
            }
        },
        part));
    items.push_back(command("Paste...", [this] { paste_dialog(); }, free && clipboard_.has_value()));
    items.push_back(ui::MenuItem::separator());
    ui::MenuItem format("Format to", std::move(formats));
    format.enabled = part;
    items.push_back(std::move(format));
    ui::MenuItem erase("Erase", erase_items(number.value_or(0), part));
    erase.enabled = part;
    items.push_back(std::move(erase));
    items.push_back(command("Name partition...", [this] { name_dialog(); }, part));
    ui::MenuItem type("Change type", std::move(kinds));
    type.enabled = part;
    items.push_back(std::move(type));
    auto boot = command(
        "Boot flag",
        [this] {
            if (const auto n = selected_partition()) {
                const auto* e = layout() ? layout()->find(*n) : nullptr;
                report_result(set_bootable(*n, e == nullptr || !e->bootable), "The flag was not changed");
            }
        },
        part);
    boot.checked = entry != nullptr && entry->bootable;
    items.push_back(std::move(boot));
    items.push_back(ui::MenuItem::separator());
    // The check and the repair read the drive as it is, so they wait until the queue is empty.
    items.push_back(command(
        "Check file system",
        [this] {
            if (const auto n = selected_partition()) {
                report_result(start_check(*n), "The file system was not checked");
            }
        },
        part && !changed()));
    items.push_back(command(
        "Repair file system...",
        [this] {
            if (const auto n = selected_partition()) {
                confirm_repair(*n);
            }
        },
        part && !changed() && !source_.forensic_mode() && number && repairable(*number)));
    items.push_back(command("Information", [this] { information_dialog(); }, idle && number.has_value()));
    return items;
}

/// The repair knows FAT12, FAT16, FAT32, exFAT, ext2, ext3, ext4, HFS+, HFSX and NTFS, which the report names as the
/// volume of the partition.
bool PartitionPage::repairable(u32 number) const {
    static constexpr std::array<std::string_view, 10> kNames{"FAT12", "FAT16", "FAT32", "exFAT", "ext2",
                                                             "ext3",  "ext4",  "HFS+",  "HFSX",  "NTFS"};
    const auto fs_name = volume_of(number).first;
    return std::find(kNames.begin(), kNames.end(), fs_name) != kNames.end();
}

/// Runs a job that reads the drive, checks the partition and keeps the text of the report for the dialog.
Result<void> PartitionPage::start_check(u32 number) {
    if (state_ != State::idle || changed()) {
        return fail(ErrorCode::conflict, "Apply or clear the pending operations first");
    }
    auto text = std::make_shared<std::string>();
    after_job_ = [this, text, number] {
        check_text_ = *text;
        if (!check_text_.empty()) {
            check_result_dialog("File system of partition " + std::to_string(number));
        }
    };
    run_job(
        State::reading, "Check", fs::DriveAccess::read_only,
        [this, number, text](PartitionEditor& editor, const std::function<void(f64)>& progress) -> Result<std::string> {
            fs::CheckOptions options;
            options.progress = progress;
            options.cancel = &cancel_;
            auto report = editor.check(number, options);
            if (!report.ok()) {
                return report.error();
            }
            *text = fs::consistency_report_text(report.value());
            return std::string(report.value().clean() ? "The file system has no problems"
                                                      : "The file system has problems: see the report");
        });
    return {};
}

/// Shows the warning of the core: a repair can delete damaged files.
void PartitionPage::confirm_repair(u32 number) {
    auto chosen = target();
    if (state_ != State::idle || !chosen.ok()) {
        return;
    }
    const std::string text = std::string(fs::repair_warning_text()) + "\n\nDub repairs the " + volume_of(number).first +
                             " file system of partition " + std::to_string(number) + " on " + chosen.value().text +
                             ", as fsck does. Dub unmounts the volumes of a drive first.";
    auto dialog = std::make_unique<ui::Dialog>("Repair the file system? This may cause data loss", 600.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(text, ui::TextRole::body));
    label.set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button(
        "Repair",
        [this, number] {
            post_([this, number] { report_result(start_repair(number), "The file system was not repaired"); });
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Runs a job that opens the drive for writes, repairs the partition and keeps the text of the report.
Result<void> PartitionPage::start_repair(u32 number) {
    if (state_ != State::idle || changed()) {
        return fail(ErrorCode::conflict, "Apply or clear the pending operations first");
    }
    if (source_.forensic_mode()) {
        return fail(ErrorCode::unsupported, std::string(kForensicRefusal));
    }
    auto text = std::make_shared<std::string>();
    after_job_ = [this, text, number] {
        check_text_ = *text;
        if (!check_text_.empty()) {
            check_result_dialog("Repair of partition " + std::to_string(number));
        }
    };
    run_job(
        State::applying, "Repair", fs::DriveAccess::read_write,
        [this, number, text](PartitionEditor& editor, const std::function<void(f64)>& progress) -> Result<std::string> {
            fs::RepairOptions options;
            options.check.progress = progress;
            options.check.cancel = &cancel_;
            auto report = editor.repair(number, options);
            if (!report.ok()) {
                return report.error();
            }
            *text = fs::repair_report_text(report.value());
            const usize n = report.value().actions.size();
            if (n == 0) {
                return std::string("The file system needed no repair");
            }
            return std::to_string(n) + (n == 1 ? " change" : " changes") +
                   (report.value().repaired() ? ": the file system is clean now"
                                              : ": the file system still has problems, see the report");
        });
    return {};
}

/// Shows the report in a text area that the user can select and copy.
void PartitionPage::check_result_dialog(const std::string& title) {
    auto dialog = std::make_unique<ui::Dialog>(title, 860.0F);
    auto& text = dialog->set_body(std::make_unique<ui::TextArea>());
    text.set_text(check_text_);
    text.set_read_only(true);
    text.set_rows(24);
    dialog->add_button("Close", {}, ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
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
    if (access == fs::DriveAccess::read_write && source_.forensic_mode()) {
        return fail(ErrorCode::unsupported, std::string(kForensicRefusal));  // Image files are evidence too.
    }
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
    Snapshot snap{std::move(report).value(), std::nullopt, {}, {}, {}};
    if (auto mbr = editor.mbr_view(); mbr.ok()) {
        snap.mbr = std::move(mbr).value();
    }
    auto layout = editor.layout();
    if (layout.ok()) {
        for (const auto& e : layout.value().entries()) {
            if (auto limits = editor.volume_limits(e); limits.ok()) {
                snap.limits.emplace(e.number, std::move(limits).value());
            }
        }
        snap.layout = std::move(layout).value();
    } else if (layout.error().code != ErrorCode::not_found) {
        snap.layout_problem = layout.error().message;
    }
    return snap;
}

/// Opens the target, runs the change, reads the drive again (also after a failed change) and posts the result.
void PartitionPage::run_job(
    State state, const std::string& job, fs::DriveAccess access,
    std::function<Result<std::string>(PartitionEditor&, const std::function<void(f64)>&)> change) {
    auto chosen = target();
    if (!chosen.ok()) {
        after_job_ = {};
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
        std::string done;
        std::optional<Error> change_error;
        Result<Snapshot> snap = fail(ErrorCode::io, "The drive was not read");
        auto editor = open(t, access);
        if (!editor.ok()) {
            snap = editor.error();
        } else {
            if (change) {
                auto changed = change(editor.value(), progress);
                if (changed.ok()) {
                    done = std::move(changed).value();
                } else {
                    change_error = changed.error();
                }
            }
            snap = snapshot(editor.value(), deep, change ? std::function<void(f64)>{} : progress);
        }
        post_([this, snap = std::move(snap), done = std::move(done), change_error]() mutable {
            apply(std::move(snap), done, change_error);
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

/// Ends the job, shows the error or keeps the report and makes a new plan from the table of the drive, and shows the
/// result.
void PartitionPage::apply(Result<Snapshot> snapshot, const std::string& done,
                          const std::optional<Error>& change_error) {
    const State was = state_;
    // The result dialog of a check or a repair shows after the notice of the job.
    struct AfterJob {
        std::function<void()> run;
        /// Runs the function when the job result is shown.
        ~AfterJob() {
            if (run) {
                run();
            }
        }
    } after{std::exchange(after_job_, {})};
    shell_.set_job("", "", 0.0f);
    set_state(State::idle);
    const bool cancelled = cancel_ && ((change_error && change_error->code == ErrorCode::conflict) ||
                                       (!snapshot.ok() && snapshot.error().code == ErrorCode::conflict));
    if (!snapshot.ok()) {
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        const Error& error = change_error ? *change_error : snapshot.error();
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled                ? "Cancelled"
                    : was == State::applying ? "The operations were not applied"
                                             : "The partitions could not be read",
                    error.message);
        return;
    }
    progress_->set_progress(1.0f);
    progress_text_->set_text(change_error ? "Stopped" : "Done");
    auto snap = std::move(snapshot).value();
    report_ = std::move(snap.report);
    mbr_ = std::move(snap.mbr);
    const u32 sector = snap.layout ? snap.layout->sector_bytes() : report_->sector_bytes;
    plan_ = PartitionPlan(std::move(snap.layout), report_->disk_bytes, sector);
    clipboard_.reset();
    layout_problem_ = std::move(snap.layout_problem);
    limits_ = std::move(snap.limits);
    update_partitions();
    update_operations();
    update_findings();
    set_state(State::idle);
    if (change_error) {
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled                ? "Cancelled"
                    : was == State::applying ? "The operations were not all applied"
                                             : "The job did not finish",
                    change_error->message + ". Dub read the drive again: the list shows the drive as it is now.");
    } else if (!done.empty()) {
        show_notice(ui::NoticeKind::success, done, "Dub read the drive again. The list shows the new state.");
    } else if (!layout_problem_.empty()) {
        show_notice(ui::NoticeKind::warning, "The table cannot be changed here",
                    layout_problem_ + ". The findings tell more. Device › Create partition table replaces it.");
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
        return fail(ErrorCode::conflict, "Read the drive first");
    }
    return {};
}

/// Checks the page, the table and the partition, and copies its entry.
Result<fs::LayoutEntry> PartitionPage::check_partition(u32 number) const {
    if (auto ok = check_edit(); !ok.ok()) {
        return ok.error();
    }
    if (!layout()) {
        return fail(ErrorCode::conflict, "The drive has no partition table. Create a partition table first.");
    }
    const auto* entry = layout()->find(number);
    if (entry == nullptr) {
        return fail(ErrorCode::not_found, "There is no partition " + std::to_string(number));
    }
    return *entry;
}

/// Pushes the operation, then shows the list, the map and the queue with the partition of the operation selected.
Result<u32> PartitionPage::queue(PartitionOp op) {
    if (auto ok = check_edit(); !ok.ok()) {
        return ok.error();
    }
    auto number = plan_.push(std::move(op));
    if (!number.ok()) {
        return number;
    }
    update_partitions();
    update_operations();
    if (number.value() != 0) {
        select_partition(number.value());
    }
    show_notice(ui::NoticeKind::info, "Operations wait",
                std::to_string(plan_.operations().size()) + " pending. Nothing is written to the drive before Apply.");
    return number;
}

/// Queues the new table.
Result<void> PartitionPage::new_table(fs::PartitionScheme scheme) {
    auto queued = queue(PartitionOp::new_table(scheme));
    return queued.ok() ? Result<void>{} : Result<void>(queued.error());
}

/// Queues an entry of the kind with the MBR type and the GPT type of the kind.
Result<u32> PartitionPage::add_partition(std::string_view kind, std::string_view size, u64 first, bool logical) {
    if (auto ok = check_edit(); !ok.ok()) {
        return ok.error();
    }
    if (!layout()) {
        return fail(ErrorCode::conflict, "The drive has no partition table. Create a partition table first.");
    }
    const auto* k = fs::find_partition_kind(kind);
    if (k == nullptr) {
        return fail(ErrorCode::invalid_argument, "Unknown partition kind: " + std::string(kind));
    }
    auto sectors = parse_partition_size(size, layout()->sector_bytes());
    if (!sectors.ok()) {
        return sectors.error();
    }
    fs::LayoutEntry entry;
    entry.first = first;
    entry.sectors = sectors.value();
    entry.logical = logical;
    entry.mbr_type = k->mbr_type;
    entry.type_guid = fs::parse_guid(k->gpt_type).value_or(std::array<u8, 16>{});
    if (first != 0 && entry.sectors == 0) {
        entry.sectors = end_of_space_after(*layout(), 0, first, logical) - first;
    }
    return queue(PartitionOp::create(entry));
}

/// Queues the delete.
Result<void> PartitionPage::remove_partition(u32 number) {
    if (auto entry = check_partition(number); !entry.ok()) {
        return entry.error();
    }
    auto queued = queue(PartitionOp::remove(number));
    return queued.ok() ? Result<void>{} : Result<void>(queued.error());
}

/// Queues a move to the same first sector with the new size. An empty size (0) grows the partition to the next
/// partition or the end of the usable space.
Result<void> PartitionPage::resize_partition(u32 number, std::string_view size) {
    auto entry = check_partition(number);
    if (!entry.ok()) {
        return entry.error();
    }
    const auto& e = entry.value();
    auto sectors = parse_partition_size(size, layout()->sector_bytes());
    if (!sectors.ok()) {
        return sectors.error();
    }
    u64 want =
        sectors.value() != 0 ? sectors.value() : end_of_space_after(*layout(), number, e.end(), e.logical) - e.first;
    if (const auto limits = volume_limits(number); limits && sectors.value() == 0) {
        want = std::min(want, limits->max_bytes / layout()->sector_bytes());
    }
    auto fit = fit_volume(number, want);
    if (!fit.ok()) {
        return fit.error();
    }
    auto queued = queue(PartitionOp::move(number, e.first, want, fit.value()));
    return queued.ok() ? Result<void>{} : Result<void>(queued.error());
}

/// Rounds the smallest size of the file system up to the alignment of the table, and queues it.
Result<void> PartitionPage::shrink_partition(u32 number) {
    auto entry = check_partition(number);
    if (!entry.ok()) {
        return entry.error();
    }
    const auto limits = volume_limits(number);
    if (!limits) {
        return fail(ErrorCode::unsupported,
                    "Dub can shrink only FAT, exFAT, NTFS, ext2, ext3, ext4, HFS+ and Linux swap file systems, and "
                    "only before other changes to the data of the partition");
    }
    const u64 sector = layout()->sector_bytes();
    const u64 align = std::max<u64>(layout()->alignment(), 1);
    const u64 want = (limits->min_bytes + sector - 1) / sector;
    const u64 sectors = std::min(entry.value().sectors, (want + align - 1) / align * align);
    auto queued = queue(PartitionOp::move(number, entry.value().first, sectors, true));
    return queued.ok() ? Result<void>{} : Result<void>(queued.error());
}

/// Gives the limits of the drive when the data of the partition is the data of the drive.
std::optional<fs::ResizeLimits> PartitionPage::volume_limits(u32 number) const {
    const auto it = limits_.find(number);
    if (it == limits_.end() || !plan_.keeps_data(number)) {
        return std::nullopt;
    }
    return it->second;
}

/// A partition with limits resizes its file system; a pending format resizes the new one. The size must be inside
/// the limits of a file system of the drive.
Result<bool> PartitionPage::fit_volume(u32 number, u64 sectors) const {
    const u64 sector = layout()->sector_bytes();
    if (const auto limits = volume_limits(number)) {
        if (sectors * sector < limits->min_bytes) {
            return fail(ErrorCode::invalid_argument, "The " + limits->file_system + " file system needs at least " +
                                                         format_size(limits->min_bytes) +
                                                         ". Use Shrink to make it "
                                                         "as small as it can be.");
        }
        if (sectors * sector > limits->max_bytes) {
            return fail(ErrorCode::invalid_argument,
                        "The " + limits->file_system + " file system can be at most " + format_size(limits->max_bytes));
        }
        return true;
    }
    return plan_.pending_format(number) != nullptr;
}

/// Puts the start at the end of the partition before plus the free space before, aligned up to the alignment of
/// the layout, and queues the move with the new size.
Result<void> PartitionPage::move_partition(u32 number, std::string_view free_before, std::string_view size) {
    auto entry = check_partition(number);
    if (!entry.ok()) {
        return entry.error();
    }
    const auto& e = entry.value();
    const u32 sector = layout()->sector_bytes();
    auto before = parse_space(free_before, sector);
    if (!before.ok()) {
        return before.error();
    }
    auto sectors = parse_space(size, sector);
    if (!sectors.ok()) {
        return sectors.error();
    }
    u64 first = e.first;
    if (before.value()) {
        const u64 start = end_of_partition_before(*layout(), number, e.first, e.logical);
        first = align_up(start + *before.value(), layout()->alignment());
    }
    u64 want = sectors.value().value_or(e.sectors);
    if (want == 0) {
        want = end_of_space_after(*layout(), number, first + 1, e.logical) - first;
    }
    auto fit = fit_volume(number, want);
    if (!fit.ok()) {
        return fit.error();
    }
    auto queued = queue(PartitionOp::move(number, first, want, fit.value()));
    return queued.ok() ? Result<void>{} : Result<void>(queued.error());
}

/// Queues the format.
Result<void> PartitionPage::format_partition(u32 number, const fs::FormatOptions& options) {
    if (auto entry = check_partition(number); !entry.ok()) {
        return entry.error();
    }
    auto queued = queue(PartitionOp::format_as(number, options));
    return queued.ok() ? Result<void>{} : Result<void>(queued.error());
}

/// Queues a change with the new name.
Result<void> PartitionPage::set_partition_name(u32 number, const std::string& name) {
    auto entry = check_partition(number);
    if (!entry.ok()) {
        return entry.error();
    }
    auto fields = entry.value();
    fields.name = name;
    auto queued = queue(PartitionOp::change(number, fields));
    return queued.ok() ? Result<void>{} : Result<void>(queued.error());
}

/// Queues a change with the types of the kind and no type of the label, so that the scheme takes the type of the
/// label that agrees with them.
Result<void> PartitionPage::set_partition_kind(u32 number, std::string_view kind) {
    auto entry = check_partition(number);
    if (!entry.ok()) {
        return entry.error();
    }
    const auto* k = fs::find_partition_kind(kind);
    if (k == nullptr) {
        return fail(ErrorCode::invalid_argument, "Unknown partition kind: " + std::string(kind));
    }
    auto fields = entry.value();
    fields.mbr_type = k->mbr_type;
    fields.type_guid = fs::parse_guid(k->gpt_type).value_or(std::array<u8, 16>{});
    fields.type_code = 0;
    fields.type_id.clear();
    auto queued = queue(PartitionOp::change(number, fields));
    return queued.ok() ? Result<void>{} : Result<void>(queued.error());
}

/// Queues a change with the flag.
Result<void> PartitionPage::set_bootable(u32 number, bool bootable) {
    auto entry = check_partition(number);
    if (!entry.ok()) {
        return entry.error();
    }
    auto fields = entry.value();
    fields.bootable = bootable;
    auto queued = queue(PartitionOp::change(number, fields));
    return queued.ok() ? Result<void>{} : Result<void>(queued.error());
}

/// Keeps the number when the partition is in the preview.
Result<void> PartitionPage::copy_partition(u32 number) {
    if (auto entry = check_partition(number); !entry.ok()) {
        return entry.error();
    }
    clipboard_ = number;
    set_state(state_);
    show_notice(ui::NoticeKind::info, "Partition " + std::to_string(number) + " copied",
                "Select free space and click Paste.");
    return {};
}

/// Queues the copy at the aligned start of the selected free space.
Result<u32> PartitionPage::paste_partition(std::string_view size) {
    if (!clipboard_) {
        return fail(ErrorCode::conflict, "Copy a partition first");
    }
    if (auto entry = check_partition(*clipboard_); !entry.ok()) {
        return entry.error();
    }
    const usize row = map_->selected();
    if (row >= rows_.size() || rows_[row].number != 0) {
        return fail(ErrorCode::conflict, "Select free space for the copy");
    }
    auto sectors = parse_space(size, layout()->sector_bytes());
    if (!sectors.ok()) {
        return sectors.error();
    }
    const u64 first = align_up(rows_[row].first, layout()->alignment());
    return queue(PartitionOp::copy(*clipboard_, first, sectors.value().value_or(0)));
}

/// Queues the erase of the partition.
Result<void> PartitionPage::erase_partition(u32 number, EraseMode mode) {
    if (auto entry = check_partition(number); !entry.ok()) {
        return entry.error();
    }
    auto queued = queue(PartitionOp::erase(number, mode));
    return queued.ok() ? Result<void>{} : Result<void>(queued.error());
}

/// Queues the erase of the drive. The copied partition is gone with the table.
Result<void> PartitionPage::erase_drive(EraseMode mode) {
    auto queued = queue(PartitionOp::erase(0, mode));
    if (!queued.ok()) {
        return queued.error();
    }
    clipboard_.reset();
    set_state(state_);
    return {};
}

/// Undoes the last operation and shows the result.
bool PartitionPage::undo() {
    if (state_ != State::idle || !plan_.undo()) {
        return false;
    }
    update_partitions();
    update_operations();
    show_notice(ui::NoticeKind::info, "", "");
    return true;
}

/// Clears the queue and shows the table of the drive.
void PartitionPage::clear_operations() {
    if (state_ != State::idle) {
        return;
    }
    plan_.clear();
    update_partitions();
    update_operations();
    show_notice(ui::NoticeKind::info, "", "");
}

/// Shows the dialog with the drive and the list of the operations.
void PartitionPage::confirm_apply() {
    auto chosen = target();
    if (state_ != State::idle || plan_.empty() || !chosen.ok()) {
        return;
    }
    std::string text = "Dub does these operations on " + chosen.value().text +
                       ". Partitions that are deleted, formatted or erased lose their data. Make a copy of the data "
                       "that you need first.\n\n";
    for (usize i = 0; i < plan_.operations().size(); ++i) {
        text += std::to_string(i + 1) + ". " + plan_.operations()[i].text + "\n";
    }
    if (plan_.preview()) {
        text += "\nThe new table:\n" + partition_layout_text(*plan_.preview());
    }
    auto dialog = std::make_unique<ui::Dialog>("Apply the pending operations?", 640.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(text, ui::TextRole::body));
    label.set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button("Apply", [this] { post_([this] { start_apply(); }); }, ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Applies a copy of the plan on the worker thread.
void PartitionPage::start_apply() {
    if (state_ != State::idle || plan_.empty()) {
        return;
    }
    const usize count = plan_.operations().size();
    run_job(State::applying, "Apply", fs::DriveAccess::read_write,
            [this, plan = plan_, count](PartitionEditor& editor,
                                        const std::function<void(f64)>& progress) -> Result<std::string> {
                if (auto applied = plan.apply(editor, progress, &cancel_); !applied.ok()) {
                    return applied.error();
                }
                return std::to_string(count) + (count == 1 ? " operation applied" : " operations applied");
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

/// Gives the facts of the entry, the file system of the report when the partition keeps its data, and the
/// pending operations of the partition.
std::string PartitionPage::partition_information(u32 number) const {
    if (!layout() || layout()->find(number) == nullptr) {
        return {};
    }
    const auto& table = *layout();
    const auto& e = *table.find(number);
    const u64 sector = table.sector_bytes();
    std::string text = "Partition " + std::to_string(number) + (e.logical ? " (logical)" : "") + " of a " +
                       partition_scheme_name(table.scheme()) + " table\n";
    text += "Type: " + table.type_text(e) + "\n";
    text += "First sector: " + std::to_string(e.first) + "\nLast sector: " + std::to_string(e.end() - 1) +
            "\nSectors: " + std::to_string(e.sectors) + " (" + format_size(e.sectors * sector) + ")\n";
    text += std::string("Aligned to 1 MiB: ") + ((e.first * sector) % (1024 * 1024) == 0 ? "yes" : "no") + "\n";
    if (e.bootable) {
        text += "Flags: boot\n";
    }
    if (!e.name.empty()) {
        text += "Name: " + e.name + "\n";
    }
    if (table.scheme() == fs::PartitionScheme::gpt) {
        text += "Type GUID: " + fs::guid_text(e.type_guid) + "\n";
        if (std::any_of(e.guid.begin(), e.guid.end(), [](u8 b) { return b != 0; })) {
            text += "Unique GUID: " + fs::guid_text(e.guid) + "\n";
        }
    }
    const auto [file_system, label] = volume_of(number);
    text += "File system: " + file_system + "\n";
    if (!label.empty()) {
        text += "Label: " + label + "\n";
    }
    if (const u32 source = plan_.data_source(number); source != 0 && report_) {
        for (const auto& d : report_->partitions) {
            if (d.partition.number == source && d.volume && !d.volume->serial.empty()) {
                text += "Serial: " + d.volume->serial + "\n";
            }
        }
    }
    std::string pending;
    for (const auto& op : plan_.operations()) {
        if (op.number == number) {
            pending += "  " + op.text + "\n";
        }
    }
    if (!pending.empty()) {
        text += "Pending:\n" + pending;
    }
    return text;
}

/// Reads the row of the selected block, and gives nothing for free space or a drive with no table to change.
std::optional<u32> PartitionPage::selected_partition() const {
    const usize row = map_->selected();
    if (!layout() || row >= rows_.size() || rows_[row].number == 0) {
        return std::nullopt;
    }
    return rows_[row].number;
}

/// Finds the row of the partition and selects it.
void PartitionPage::select_partition(u32 number) {
    for (usize i = 0; i < rows_.size(); ++i) {
        if (rows_[i].number == number && number != 0) {
            select_row(i);
            return;
        }
    }
}

/// Finds the first row of free space and selects it.
bool PartitionPage::select_free_space() {
    for (usize i = 0; i < rows_.size(); ++i) {
        if (rows_[i].number == 0) {
            select_row(i);
            return true;
        }
    }
    return false;
}

/// Selects the row in the list and the block in the map.
void PartitionPage::select_row(usize row) {
    if (row < rows_.size()) {
        table_->preselect(row);
    }
    map_->select(row);
    set_state(state_);
}

/// A pending format gives its file system and label. A partition with data of the drive (its own, or of the source of
/// a copy) gives the volume of the report. An erased partition is "Erased", and a new partition "Unformatted".
std::pair<std::string, std::string> PartitionPage::volume_of(u32 number) const {
    if (const auto* format = plan_.pending_format(number)) {
        return {fs::to_string(format->kind), format->label};
    }
    if (plan_.erased(number)) {
        return {"Erased", ""};
    }
    const u32 source = plan_.data_source(number);
    if (source == 0) {
        return {"Unformatted", ""};
    }
    if (report_) {
        for (const auto& d : report_->partitions) {
            if (d.partition.number == source && d.volume) {
                return {d.volume->file_system, d.volume->label};
            }
        }
    }
    return {"Unknown", ""};
}

/// Makes one row and one block for each entry of the preview and each free range, in the order of the disk. With no
/// table, the rows come from the report, or one free block is the whole drive.
void PartitionPage::update_partitions() {
    const std::optional<u32> keep = selected_partition();
    std::vector<std::pair<Row, std::vector<std::string>>> sorted;
    std::vector<PartitionBlock> blocks;
    if (layout()) {
        const auto& table = *layout();
        const u64 sector = table.sector_bytes();
        for (const auto& e : table.entries()) {
            std::vector<std::string> row(column_count);
            const auto [file_system, label] = volume_of(e.number);
            row[col_partition] = "#" + std::to_string(e.number) + (e.logical ? " (logical)" : "");
            row[col_file_system] = file_system;
            row[col_label] = label;
            row[col_size] = format_size(e.sectors * sector);
            row[col_start] = std::to_string(e.first);
            row[col_type] = table.type_text(e);
            row[col_flags] = std::string(e.bootable ? "boot" : "") + (e.bootable && !e.name.empty() ? ", " : "") +
                             (e.name.empty() ? "" : "\"" + e.name + "\"");
            sorted.emplace_back(Row{e.first, e.end(), e.number}, std::move(row));
        }
        for (const auto& [first, end] : table.free_ranges()) {
            std::vector<std::string> row(column_count);
            row[col_partition] = "Free space";
            row[col_size] = format_size((end - first) * sector);
            row[col_start] = std::to_string(first);
            sorted.emplace_back(Row{first, end, 0}, std::move(row));
        }
    } else if (report_) {
        const u64 sector = std::max<u64>(report_->sector_bytes, 1);
        for (const auto& d : report_->partitions) {
            std::vector<std::string> row(column_count);
            row[col_partition] = "#" + std::to_string(d.partition.number);
            row[col_size] = format_size(d.partition.bytes);
            row[col_start] = std::to_string(d.partition.offset / sector);
            row[col_type] = d.partition.type;
            if (d.volume) {
                row[col_file_system] = d.volume->file_system;
                row[col_label] = d.volume->label;
            }
            const u64 first = d.partition.offset / sector;
            sorted.emplace_back(Row{first, first + d.partition.bytes / sector, d.partition.number}, std::move(row));
        }
        if (sorted.empty() && report_->disk_bytes >= sector) {
            std::vector<std::string> row(column_count);
            row[col_partition] = "Free space";
            row[col_size] = format_size(report_->disk_bytes);
            row[col_start] = "0";
            row[col_type] = "No partition table";
            sorted.emplace_back(Row{0, report_->disk_bytes / sector, 0}, std::move(row));
        }
    }
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const auto& a, const auto& b) { return a.first.first < b.first.first; });
    rows_.clear();
    std::vector<std::vector<std::string>> cells;
    for (auto& [row, text] : sorted) {
        PartitionBlock block;
        block.first = row.first;
        block.sectors = row.end - row.first;
        block.number = row.number;
        block.logical = text[col_partition].find("logical") != std::string::npos;
        block.title = row.number == 0 ? "Free space" : "#" + std::to_string(row.number) + "  " + text[col_file_system];
        block.detail = text[col_size] + (text[col_label].empty() ? "" : "  " + text[col_label]);
        block.file_system = text[col_file_system];
        blocks.push_back(std::move(block));
        rows_.push_back(row);
        cells.push_back(std::move(text));
    }
    map_->set_blocks(std::move(blocks));
    set_rows(root_, *table_, *partitions_, std::move(cells));
    if (keep) {
        select_partition(*keep);
    }
    set_state(state_);
}

/// Makes one row for each pending operation, with its place in the queue.
void PartitionPage::update_operations() {
    std::vector<std::vector<std::string>> rows;
    for (usize i = 0; i < plan_.operations().size(); ++i) {
        rows.push_back({std::to_string(i + 1) + ". " + plan_.operations()[i].text});
    }
    set_rows(root_, *operations_table_, *operations_, std::move(rows));
}

/// Makes one row for each finding of the report.
void PartitionPage::update_findings() {
    std::vector<std::vector<std::string>> rows;
    if (report_) {
        for (const auto& f : report_->findings) {
            std::vector<std::string> row(kFindColumnCount);
            row[kLevel] = fs::to_string(f.level);
            row[kFinding] = f.text;
            rows.push_back(std::move(row));
        }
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
    const usize row = map_->selected();
    const bool free = layout().has_value() && row < rows_.size() && rows_[row].number == 0;
    drive_list_->set_enabled(idle);
    refresh_button_->set_enabled(idle);
    image_field_->set_enabled(idle && image);
    image_button_->set_enabled(idle);
    deep_box_->set_enabled(idle);
    read_button_->set_enabled(idle && has_target);
    device_button_->set_enabled(idle);
    partition_button_->set_enabled(idle && report_.has_value());
    new_button_->set_enabled(idle && free);
    for (auto* w : std::initializer_list<ui::Widget*>{delete_button_, resize_button_, copy_button_, format_button_,
                                                      info_button_}) {
        w->set_enabled(idle && partition);
    }
    paste_button_->set_enabled(idle && free && clipboard_.has_value());
    for (auto* w : std::initializer_list<ui::Widget*>{undo_button_, clear_button_}) {
        w->set_enabled(idle && changed());
    }
    apply_button_->set_enabled(idle && changed() && !source_.forensic_mode());
    apply_button_->set_tooltip(source_.forensic_mode() ? std::string(kForensicRefusal)
                                                       : "Do all pending operations on the drive");
    cancel_button_->set_enabled(!idle);
    std::string summary;
    if (report_) {
        summary = std::string(partition_scheme_name(layout() ? layout()->scheme() : report_->table.scheme)) + ", " +
                  format_size(report_->disk_bytes);
        if (!report_->found.empty()) {
            summary += ", " + std::to_string(report_->found.size()) + " volume(s) in the free space";
        }
        if (changed()) {
            summary += ", " + std::to_string(plan_.operations().size()) + " pending";
        }
    }
    summary_->set_text(summary);
    relayout();
}

/// Adds Cancel and the OK button, which runs the action, closes the dialog and shows a failure.
void PartitionPage::show_form(std::unique_ptr<ui::Dialog> dialog, const std::string& ok,
                              std::function<Result<void>()> action, const char* fail_title) {
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button(
        ok, [this, action = std::move(action), fail_title] { report_result(action(), fail_title); },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Shows an error notice for a failure.
void PartitionPage::report_result(const Result<void>& result, const char* title) {
    if (!result.ok()) {
        show_notice(ui::NoticeKind::error, title, result.error().message);
    }
}

/// Asks for the space before, the size, the type, a logical partition (MBR and Atari) and a file system, as the
/// Create new partition dialog of GParted does. The new partition and its format are two pending operations.
void PartitionPage::new_partition_dialog() {
    const usize row = map_->selected();
    if (state_ != State::idle || !layout() || row >= rows_.size() || rows_[row].number != 0) {
        return;
    }
    const Row space = rows_[row];
    const u32 sector = layout()->sector_bytes();
    const bool extended =
        layout()->scheme() == fs::PartitionScheme::mbr || layout()->scheme() == fs::PartitionScheme::atari;
    auto dialog = std::make_unique<ui::Dialog>("Create a new partition", 560.0F);
    auto& body = dialog->set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0f));
    body.emplace<ui::Label>("Free space: " + format_size((space.end - space.first) * sector) + " from sector " +
                                std::to_string(space.first),
                            ui::TextRole::caption);
    auto& before = form_row<ui::TextField>(body, "Free space before", "0", "0, 1M, 2048s...");
    auto& size = form_row<ui::TextField>(body, "New size", "", "Empty: all of the free space");
    const auto kinds = kind_names();
    auto& kind = form_row<ui::Dropdown>(body, "Type", kinds, 0);
    auto& fs_list = form_row<ui::Dropdown>(body, "File system",
                                           std::vector<std::string>{"Unformatted", "FAT32", "exFAT", "NTFS"}, 1);
    auto& label = form_row<ui::TextField>(body, "Label", "", "Volume label");
    ui::CheckBox* logical =
        extended ? &body.emplace<ui::CheckBox>("Logical partition (in the extended partition)") : nullptr;
    show_form(
        std::move(dialog), "Add",
        [this, space, sector, &before, &size, &kind, &fs_list, &label, logical]() -> Result<void> {
            auto gap = parse_space(before.text(), sector);
            if (!gap.ok()) {
                return gap.error();
            }
            const bool in_extended = logical != nullptr && logical->checked();
            const u64 gap_sectors = gap.value().value_or(0);
            // A logical partition with no space before it lets the layout leave room for its boot record.
            const u64 first =
                in_extended && gap_sectors == 0 ? 0 : align_up(space.first + gap_sectors, layout()->alignment());
            const auto& k = fs::partition_kinds()[std::min(kind.selected(), fs::partition_kinds().size() - 1)];
            auto number = add_partition(k.key, size.text(), first, in_extended);
            if (!number.ok()) {
                return number.error();
            }
            if (fs_list.selected() == 0) {
                return {};
            }
            fs::FormatOptions options;
            options.kind = kVolumeKinds[std::min(fs_list.selected() - 1, kVolumeKinds.size() - 1)];
            options.label = label.text();
            return format_partition(number.value(), options);
        },
        "The partition was not added");
}

/// Asks for the free space before and the new size, filled with the values of now.
void PartitionPage::resize_dialog() {
    const auto number = selected_partition();
    if (state_ != State::idle || !number) {
        return;
    }
    const auto& e = *layout()->find(*number);
    const u32 sector = layout()->sector_bytes();
    const u64 start = end_of_partition_before(*layout(), *number, e.first, e.logical);
    const u64 limit = end_of_space_after(*layout(), *number, e.end(), e.logical);
    auto dialog = std::make_unique<ui::Dialog>("Resize/Move partition " + std::to_string(*number), 560.0F);
    auto& body = dialog->set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0f));
    body.emplace<ui::Label>("Most size: " + format_size((limit - start) * sector) + ". Sizes are 512M, 4G, 2048s...",
                            ui::TextRole::caption);
    auto& before =
        form_row<ui::TextField>(body, "Free space before", std::to_string(e.first - start) + "s", "0, 1M, 2048s...");
    auto& size = form_row<ui::TextField>(body, "New size", std::to_string(e.sectors) + "s", "Empty: grow to the end");
    const auto limits = volume_limits(*number);
    if (limits) {
        body.emplace<ui::Label>(limits->file_system + ": " + format_size(limits->used_bytes) + " used. Smallest size " +
                                    format_size(limits->min_bytes) + ".",
                                ui::TextRole::caption);
    }
    auto& note = body.emplace<ui::Label>(
        limits ? "Apply copies the data when the start moves, and makes the file system larger or smaller with the "
                 "partition. Make a copy of the data first: if the resize stops (a power cut, a removed drive), the "
                 "file system can be damaged."
               : "Apply copies the data when the start moves. Dub can resize only FAT, exFAT, NTFS, ext2, ext3, ext4, "
                 "HFS+, XFS (grow only) and Linux swap: another file system keeps its size. Shrink it first with the "
                 "tools of its system, and grow it after.",
        ui::TextRole::caption);
    note.set_wrap(true);
    show_form(
        std::move(dialog), "Resize/Move",
        [this, n = *number, &before, &size]() -> Result<void> {
            const std::string text = size.text();
            return move_partition(n, before.text(), text.empty() ? std::string_view("max") : std::string_view(text));
        },
        "The partition was not resized");
}

/// Asks for the label of the new file system.
void PartitionPage::format_dialog(fs::VolumeKind kind) {
    const auto number = selected_partition();
    if (state_ != State::idle || !number) {
        return;
    }
    auto dialog = std::make_unique<ui::Dialog>(
        "Format partition " + std::to_string(*number) + " as " + fs::to_string(kind), 520.0F);
    auto& body = dialog->set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0f));
    auto& label = form_row<ui::TextField>(body, "Label", "", "Volume label");
    auto& note = body.emplace<ui::Label>("All data on the partition is lost when you apply this operation.",
                                         ui::TextRole::caption);
    note.set_wrap(true);
    show_form(
        std::move(dialog), "Format",
        [this, n = *number, kind, &label]() -> Result<void> {
            fs::FormatOptions options;
            options.kind = kind;
            options.label = label.text();
            return format_partition(n, options);
        },
        "The format was not added");
}

/// Asks for the name, filled with the name of now.
void PartitionPage::name_dialog() {
    const auto number = selected_partition();
    if (state_ != State::idle || !number) {
        return;
    }
    auto dialog = std::make_unique<ui::Dialog>("Name partition " + std::to_string(*number), 480.0F);
    auto& body = dialog->set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0f));
    auto& name = form_row<ui::TextField>(body, "Name", layout()->find(*number)->name, "Partition name");
    show_form(
        std::move(dialog), "Set name", [this, n = *number, &name]() { return set_partition_name(n, name.text()); },
        "The name was not set");
}

/// Asks for the size of the copy, filled with the size of the source.
void PartitionPage::paste_dialog() {
    const usize row = map_->selected();
    if (state_ != State::idle || !clipboard_ || !layout() || row >= rows_.size() || rows_[row].number != 0 ||
        layout()->find(*clipboard_) == nullptr) {
        return;
    }
    const auto& source = *layout()->find(*clipboard_);
    const u32 sector = layout()->sector_bytes();
    auto dialog = std::make_unique<ui::Dialog>("Paste a copy of partition " + std::to_string(*clipboard_), 520.0F);
    auto& body = dialog->set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0f));
    body.emplace<ui::Label>("Free space: " + format_size((rows_[row].end - rows_[row].first) * sector) +
                                ". The copy is not smaller than the source (" + format_size(source.sectors * sector) +
                                ").",
                            ui::TextRole::caption);
    auto& size = form_row<ui::TextField>(body, "Size", std::to_string(source.sectors) + "s", "Empty: the same size");
    show_form(
        std::move(dialog), "Paste",
        [this, &size]() -> Result<void> {
            auto pasted = paste_partition(size.text());
            return pasted.ok() ? Result<void>{} : Result<void>(pasted.error());
        },
        "The copy was not added");
}

/// Gives one item for each mode: Erase (quick) first, then the three secure modes.
std::vector<ui::MenuItem> PartitionPage::erase_items(u32 number, bool enabled) {
    return erase_mode_items(true, enabled, [this, number](EraseMode m) {
        const auto selected = selected_partition();
        erase_dialog(number != 0 ? selected.value_or(number) : 0, m);
    });
}

/// Tells what the erase removes and that it cannot be undone after Apply, then queues it.
void PartitionPage::erase_dialog(u32 number, EraseMode mode) {
    if (state_ != State::idle || !report_) {
        return;
    }
    const std::string what =
        number == 0 ? "the whole drive, with its partition table" : "partition " + std::to_string(number);
    std::string text = mode == EraseMode::signatures
                           ? "Dub writes zeros over the first and the last MiB of " + what +
                                 ": the boot sectors and the signatures. Recovery tools can still find files in the "
                                 "rest."
                           : "Dub writes over each sector of " + what + " (" + to_string(mode) +
                                 "). The data cannot be recovered after Apply. This can take a long time.";
    text +=
        " On flash memory (USB drives, memory cards and SSDs), the controller can keep old copies of sectors that "
        "no write reaches.";
    auto dialog = std::make_unique<ui::Dialog>(number == 0 ? "Erase the drive?" : "Erase the partition?", 540.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(text, ui::TextRole::body));
    label.set_wrap(true);
    show_form(
        std::move(dialog), "Add to the queue",
        [this, number, mode]() { return number == 0 ? erase_drive(mode) : erase_partition(number, mode); },
        "The erase was not added");
}

/// Shows partition_information() of the selection.
void PartitionPage::information_dialog() {
    const auto number = selected_partition();
    if (!number) {
        return;
    }
    auto dialog = std::make_unique<ui::Dialog>("Information about partition " + std::to_string(*number), 560.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(partition_information(*number), ui::TextRole::body));
    label.set_wrap(true);
    dialog->add_button("Close", {}, ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Shows the text of the MBR viewer in a read-only text area: the fields, the boot code and the dump.
void PartitionPage::mbr_dialog() {
    if (!mbr_) {
        return;
    }
    const auto& id = mbr_->boot_code;
    auto dialog = std::make_unique<ui::Dialog>("Master boot record: " + id.name, 860.0F);
    auto& text = dialog->set_body(std::make_unique<ui::TextArea>());
    text.set_text(fs::mbr_view_text(*mbr_));
    text.set_read_only(true);
    text.set_rows(30);
    dialog->add_button("Close", {}, ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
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
