// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "usb_page.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/time_format.hpp>

#include <algorithm>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the drive table.
enum Col : usize { kDevice, kModel, kBus, kSize, kMounted, kStatus, kColumnCount };

/// Gives the table columns.
std::vector<ui::Column> drive_columns() {
    auto col = [](std::string title, f32 width, f32 flex, bool numeric) {
        ui::Column c;
        c.title = std::move(title);
        c.width = width;
        c.flex = flex;
        c.numeric = numeric;
        c.sortable = false;
        return c;
    };
    return {col("Device", 150, 0, false), col("Model", 180, 2, false),      col("Bus", 70, 0, false),
            col("Size", 90, 0, true),     col("Mounted at", 140, 1, false), col("Status", 240, 1, false)};
}

/// Joins texts with a comma and a space.
std::string join(const std::vector<std::string>& texts) {
    std::string out;
    for (const auto& t : texts) {
        out += (out.empty() ? "" : ", ") + t;
    }
    return out;
}

}  // namespace

/// Keeps the references, makes the widgets and lists the drives.
UsbPage::UsbPage(ui::Root& root, Shell& shell, Poster post, DiscSource& source, AppSettings& settings)
    : root_(root),
      shell_(shell),
      post_(std::move(post)),
      source_(source),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    build();
    refresh_drives();
    set_state(State::idle);
}

/// Stops a write and waits for the worker.
UsbPage::~UsbPage() {
    cancel_ = true;
    wait_for_worker();
}

/// Lays out the page from the top: header, notices, drive list, write row, progress.
void UsbPage::build() {
    auto& page = shell_.page(Page::burn_usb);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Write an image to a USB drive", ui::TextRole::heading);
    image_field_ = &header.emplace<ui::TextField>("", "Image file (.iso, .img, .vhd)");
    image_field_->set_flex(1);
    image_field_->on_change([this](const std::string& /*text*/) { set_state(state_); });
    browse_button_ = &header.emplace<ui::Button>("Browse...");
    browse_button_->on_click([this] { choose_image(); });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    auto& mode_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    mode_row.set_align(ui::Align::center);
    mode_list_ = &mode_row.emplace<ui::Dropdown>(
        std::vector<std::string>{"As it is (hybrid ISO or drive image)", "Bootable copy for UEFI (FAT32)"});
    mode_list_->set_fixed_size({300, 0});
    mode_list_->on_change([this](usize i) { set_mode(i == 1 ? UsbWriteMode::uefi : UsbWriteMode::as_is); });
    facts_label_ = &mode_row.emplace<ui::Label>("No image is chosen.", ui::TextRole::caption);
    facts_label_->set_flex(1);

    auto& list_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    list_row.set_align(ui::Align::center);
    hint_ = &list_row.emplace<ui::Label>(
        "Choose the drives to write. Ctrl+click (Command+click on macOS) chooses more than one.",
        ui::TextRole::caption);
    hint_->set_flex(1);
    refresh_button_ = &list_row.emplace<ui::Button>("Refresh");
    refresh_button_->on_click([this] { refresh_drives(); });

    table_ = &page.emplace<ui::Table>(drive_columns(), model_, ui::SelectionMode::multiple);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);
    table_->on_selection_change([this] { read_selection(); });

    auto& write_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    write_row.set_align(ui::Align::center);
    verify_box_ = &write_row.emplace<ui::CheckBox>("Verify each drive after the write", settings_.usb_verify);
    verify_box_->on_change([this](bool on) { settings_.usb_verify = on; });
    verify_box_->set_flex(1);
    cancel_button_ = &write_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    read_button_ = &write_row.emplace<ui::Button>("Read to image...");
    read_button_->on_click([this] { choose_read_image(); });
    write_button_ = &write_row.emplace<ui::Button>("Write", ui::ButtonKind::primary);
    write_button_->on_click([this] { confirm_write(); });

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
}

/// Starts a job on a new worker thread, after the previous one ended.
void UsbPage::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Joins the worker thread.
void UsbPage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Asks the source for the drives, keeps the chosen drives that are still there, and preselects the only drive.
void UsbPage::refresh_drives() {
    if (state_ == State::writing || state_ == State::reading) {
        return;
    }
    drives_ = source_.usb_drives();
    status_.assign(drives_.size(), "");
    std::erase_if(chosen_, [this](const std::string& device) {
        return std::none_of(drives_.begin(), drives_.end(),
                            [&device](const fs::RemovableDrive& d) { return d.device == device; });
    });
    update_rows();
    if (drives_.size() == 1 && chosen_.empty()) {
        chosen_.push_back(drives_.front().device);
        table_->preselect(0);
    }
    if (drives_.empty()) {
        show_notice(ui::NoticeKind::info, "No USB drive or memory card",
                    "Connect a USB drive or put a card in the reader, then click Refresh.");
    } else {
        show_notice(ui::NoticeKind::info, "", "");
    }
    set_state(state_);
}

/// Puts the image in the field and reads its facts on the worker thread.
void UsbPage::set_image(const std::filesystem::path& image) {
    if (state_ != State::idle) {
        return;
    }
    image_field_->set_text(path_to_utf8(image));
    facts_.reset();
    facts_label_->set_text("Reading the image...");
    set_state(State::checking);
    run_worker([this, image] {
        auto facts = inspect_usb_image(image);
        post_([this, facts = std::move(facts)]() mutable { apply_facts(std::move(facts)); });
    });
}

/// Shows the facts in one line and selects the mode of the image. A file of 4 GiB or more gets a note about the
/// split install.wim or the NTFS partition.
void UsbPage::apply_facts(Result<UsbImageFacts> facts) {
    set_state(State::idle);
    if (!facts.ok()) {
        facts_label_->set_text("");
        show_notice(ui::NoticeKind::error, "The image could not be read", facts.error().message);
        return;
    }
    facts_ = std::move(facts).value();
    facts_label_->set_text(describe_usb_image(*facts_));
    set_mode(facts_->suggested_mode());
    if (facts_->volume && !facts_->hybrid && facts_->efi_loader.empty()) {
        show_notice(ui::NoticeKind::warning, "This ISO has no UEFI boot file and no partition table",
                    "A drive written as it is may not start a computer. The ISO may boot only from a disc.");
    } else if (facts_->wim_parts > 0) {
        show_notice(ui::NoticeKind::info, "A file is 4 GiB or larger",
                    facts_->large_files.front() + ": FAT32 cannot keep it. For a bootable copy, Dub splits it into " +
                        std::to_string(facts_->wim_parts) +
                        " parts (install.swm, install2.swm, ...), which Windows Setup reads.");
    } else if (!facts_->large_files.empty()) {
        show_notice(ui::NoticeKind::info, "A file is 4 GiB or larger",
                    facts_->large_files.front() +
                        ": FAT32 cannot keep it. For a bootable copy, Dub makes a FAT32 boot partition and an NTFS "
                        "partition with all the files.");
    } else {
        show_notice(ui::NoticeKind::info, "", "");
    }
}

/// Keeps the mode and selects it in the list.
void UsbPage::set_mode(UsbWriteMode mode) {
    mode_ = mode;
    const usize index = mode == UsbWriteMode::uefi ? 1 : 0;
    if (mode_list_->selected() != index) {
        mode_list_->set_selected(index);
    }
}

/// Keeps the names that are listed, in the order of the list.
void UsbPage::choose_drives(const std::vector<std::string>& devices) {
    chosen_.clear();
    for (const auto& d : drives_) {
        if (std::find(devices.begin(), devices.end(), d.device) != devices.end()) {
            chosen_.push_back(d.device);
        }
    }
    set_state(state_);
}

/// Keeps the device names of the selected rows.
void UsbPage::read_selection() {
    std::vector<std::string> devices;
    for (const usize row : table_->selected_rows()) {
        if (row < drives_.size()) {
            devices.push_back(drives_[row].device);
        }
    }
    chosen_ = std::move(devices);
    set_state(state_);
}

/// Sets the box and the setting.
void UsbPage::set_verify(bool verify) {
    verify_box_->set_checked(verify);
    settings_.usb_verify = verify;
}

/// Tells if an image and a drive are chosen and the page is idle.
bool UsbPage::can_write() const noexcept {
    return state_ == State::idle && !chosen_.empty() && !image_field_->text().empty();
}

/// Shows a dialog that names each drive and its volumes, because the write removes all their data.
void UsbPage::confirm_write() {
    if (!can_write()) {
        return;
    }
    std::string text = "All data on these drives will be removed:";
    for (const auto& d : drives_) {
        if (std::find(chosen_.begin(), chosen_.end(), d.device) != chosen_.end()) {
            text += "\n" + describe_removable_drive(d);
        }
    }
    const bool split = facts_ && !facts_->large_files.empty() && facts_->wim_parts == 0;
    if (mode_ != UsbWriteMode::uefi) {
        text += "\n\nDub writes " + image_field_->text() + " to them from the first sector.";
    } else if (split) {
        text += "\n\nDub makes a FAT32 boot partition and an NTFS partition on each drive and copies the files of " +
                image_field_->text() + " to them.";
    } else {
        text +=
            "\n\nDub makes a FAT32 partition on each drive and copies the files of " + image_field_->text() + " to it.";
    }
    auto dialog = std::make_unique<ui::Dialog>(
        chosen_.size() == 1 ? "Write to this drive?" : "Write to " + std::to_string(chosen_.size()) + " drives?",
        560.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(text, ui::TextRole::body));
    label.set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button(
        chosen_.size() == 1 ? "Write to the drive" : "Write to the drives",
        [this] { post_([this] { start_write(); }); }, ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Writes on the worker thread, with the progress in the bar and in the job of the shell.
void UsbPage::start_write() {
    if (!can_write()) {
        return;
    }
    const auto image = path_from_utf8(image_field_->text());
    UsbWriteSettings settings;
    settings.verify = verify_box_->checked();
    settings.mode = mode_;
    result_.reset();
    for (usize i = 0; i < drives_.size(); ++i) {
        const bool chosen = std::find(chosen_.begin(), chosen_.end(), drives_[i].device) != chosen_.end();
        status_[i] = chosen ? "Writing" : "";
    }
    update_rows();
    set_state(State::writing);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Writing");
    const bool verify = settings.verify;
    auto progress = [this, verify](f64 fraction) {
        post_([this, verify, fraction] {
            if (state_ != State::writing) {
                return;
            }
            const bool verifying = verify && fraction >= 0.5;
            const int percent = static_cast<int>(fraction * 100.0);
            const std::string step = verifying ? "Verifying" : "Writing";
            for (usize i = 0; i < status_.size(); ++i) {
                if (!status_[i].empty()) {
                    status_[i] = step;
                }
            }
            update_rows();
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text(step + " " + std::to_string(percent) + "%");
            shell_.set_job("USB drive", step, static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
    shell_.set_job("USB drive", "Starting", 0.0f);
    run_worker([this, image, devices = chosen_, settings, progress] {
        auto result = source_.write_usb(image, devices, settings, progress, &cancel_);
        post_([this, result = std::move(result)]() mutable { apply_result(std::move(result)); });
    });
}

/// Asks the worker to stop after the next part.
void UsbPage::cancel() {
    if (state_ == State::writing || state_ == State::reading) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Shows the status of each drive and a notice with the result.
void UsbPage::apply_result(Result<UsbWriteResult> result) {
    shell_.set_job("", "", 0.0f);
    set_state(State::idle);
    if (!result.ok()) {
        for (auto& s : status_) {
            if (!s.empty()) {
                s = "Not written";
            }
        }
        update_rows();
        progress_text_->set_text("");
        const bool cancelled = cancel_ && result.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The write was cancelled. The drives are not usable until you write them again."
                              : "The write failed",
                    result.error().message);
        return;
    }
    result_ = std::move(result).value();
    const bool verify = verify_box_->checked();
    usize good = 0;
    for (const auto& r : result_->drives) {
        good += r.ok() ? usize{1} : usize{0};
        for (usize i = 0; i < drives_.size(); ++i) {
            if (drives_[i].device != r.device) {
                continue;
            }
            if (!r.error.empty()) {
                status_[i] = "Failed: " + r.error;
            } else if (r.first_difference >= 0) {
                status_[i] = "Different at byte " + std::to_string(r.first_difference);
            } else {
                status_[i] = verify ? "Written and verified" : "Written";
            }
        }
    }
    update_rows();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    const std::string detail = result_->image.filename().string() + ", " + format_size(result_->image_bytes) +
                               ", MD5 " + result_->image_md5 +
                               (result_->mode == UsbWriteMode::uefi ? " (of the files)" : "");
    if (result_->ok()) {
        const usize n = result_->drives.size();
        show_notice(ui::NoticeKind::success,
                    std::string(verify ? "Written and verified: " : "Written: ") + std::to_string(n) +
                        (n == 1 ? " drive" : " drives"),
                    detail);
    } else {
        std::vector<std::string> bad;
        for (const auto& r : result_->drives) {
            if (!r.ok()) {
                bad.push_back(describe_usb_drive(r, verify));
            }
        }
        show_notice(good == 0 ? ui::NoticeKind::error : ui::NoticeKind::warning,
                    std::to_string(bad.size()) + (bad.size() == 1 ? " drive is not good" : " drives are not good"),
                    join(bad));
    }
}

/// Makes one row for each drive, with the status of the last write.
void UsbPage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    for (usize i = 0; i < drives_.size(); ++i) {
        const auto& d = drives_[i];
        std::vector<std::string> row(kColumnCount);
        row[kDevice] = d.device;
        row[kModel] = d.model.empty() ? "Removable drive" : d.model;
        row[kBus] = fs::drive_bus_name(d.bus);
        row[kSize] = format_size(d.size);
        row[kMounted] = join(d.volumes);
        row[kStatus] = i < status_.size() ? status_[i] : "";
        rows.push_back(std::move(row));
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    root_.context().invalidate();
}

/// Keeps the state and enables the controls that fit it.
void UsbPage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::idle;
    image_field_->set_enabled(idle);
    mode_list_->set_enabled(idle);
    browse_button_->set_enabled(idle);
    refresh_button_->set_enabled(idle);
    table_->set_enabled(idle);
    verify_box_->set_enabled(idle);
    cancel_button_->set_enabled(state == State::writing || state == State::reading);
    write_button_->set_enabled(can_write());
    read_button_->set_enabled(can_read());
    write_button_->set_text(chosen_.size() > 1 ? "Write to " + std::to_string(chosen_.size()) + " drives" : "Write");
    relayout();
}

/// Shows the notice of the kind with the text, and hides the others.
void UsbPage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
    for (auto* n : notices_) {
        const bool show = !title.empty() && n->kind() == kind;
        n->set_visible(show);
        if (show) {
            n->set_text(title, detail);
        }
    }
    relayout();
}

/// Gives the accessible name of the visible notice: its title and detail.
std::string UsbPage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Shows the file dialog for disc and drive images, then puts the chosen file in the field.
void UsbPage::choose_image() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Choose the image to write";
    options.filters = {{"Images", {"*.iso", "*.img", "*.bin", "*.raw"}},
                       {"Virtual disks", {"*.vhd", "*.vhdx", "*.vmdk", "*.vdi", "*.qcow2"}},
                       {"All files", {"*"}}};
    if (!image_field_->text().empty()) {
        options.folder = path_from_utf8(image_field_->text()).parent_path();
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        set_image(result.paths.front());
    });
}

/// Tells if one drive is chosen and the page is idle.
bool UsbPage::can_read() const noexcept {
    return state_ == State::idle && chosen_.size() == 1;
}

/// Shows the save dialog for drive images, then reads the drive into the chosen file.
void UsbPage::choose_read_image() {
    if (!can_read()) {
        return;
    }
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Read the drive to an image";
    options.filters = {{"Drive image (IMG)", {"*.img"}},
                       {"Virtual disks", {"*.vhd", "*.vhdx", "*.vmdk", "*.vdi", "*.qcow2"}},
                       {"All files", {"*"}}};
    options.file_name = path_to_utf8(path_from_utf8(chosen_.front()).filename()) + ".img";
    ui::show_file_dialog(root_.context(), std::move(options),
                         /// Reads the drive into the chosen file.
                         [this](ui::FileDialogResult result) {
                             if (result.status == ui::FileDialogStatus::failed) {
                                 show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
                             }
                             if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
                                 return;
                             }
                             start_read(result.paths.front());
                         });
}

/// Reads on the worker thread, with the progress in the bar and in the job of the shell.
void UsbPage::start_read(const std::filesystem::path& image) {
    if (!can_read()) {
        return;
    }
    const std::string device = chosen_.front();
    const bool verify = verify_box_->checked();
    read_result_.reset();
    for (usize i = 0; i < drives_.size(); ++i) {
        status_[i] = drives_[i].device == device ? "Reading" : "";
    }
    update_rows();
    set_state(State::reading);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Reading");
    /// Shows the progress of the read on the UI thread.
    auto progress = [this, verify](f64 fraction) {
        post_([this, verify, fraction] {
            if (state_ != State::reading) {
                return;
            }
            const std::string step = verify && fraction >= 0.8 ? "Verifying" : "Reading";
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text(step + " " + std::to_string(static_cast<int>(fraction * 100.0)) + "%");
            shell_.set_job("USB drive", step, static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
    shell_.set_job("USB drive", "Starting", 0.0f);
    run_worker(
        /// Reads the drive, then shows the result on the UI thread.
        [this, device, image, verify, progress] {
            auto result = source_.read_usb(device, image, drive_image_format_of(image), verify, progress, &cancel_);
            post_([this, result = std::move(result), image]() mutable { apply_read(std::move(result), image); });
        });
}

/// Shows the size, the MD5 and the verify of the read.
void UsbPage::apply_read(Result<DriveImageResult> result, const std::filesystem::path& image) {
    shell_.set_job("", "", 0.0f);
    set_state(State::idle);
    for (auto& s : status_) {
        s.clear();
    }
    update_rows();
    if (!result.ok()) {
        progress_text_->set_text("");
        const bool cancelled = cancel_ && result.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The read was cancelled" : "The read failed", result.error().message);
        return;
    }
    read_result_ = std::move(result).value();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    const std::string detail =
        path_to_utf8(image.filename()) + ", " + format_size(read_result_->bytes) + ", MD5 " + read_result_->drive_md5;
    const bool verify = !read_result_->image_md5.empty();
    if (!verify || read_result_->verified) {
        show_notice(ui::NoticeKind::success, verify ? "Read and verified" : "Read", detail);
    } else {
        show_notice(ui::NoticeKind::error, "The image is not the same as the drive",
                    detail + ". MD5 of the image: " + read_result_->image_md5);
    }
}

/// Asks for a layout and a repaint.
void UsbPage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
