// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "floppy_page.hpp"

#include "sector_map_dialog.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/time_format.hpp>

#include <charconv>
#include <cstdio>
#include <utility>

namespace dc::dub::app {

namespace {

/// Gives the table columns: the name, the size, the date and the kind.
std::vector<ui::Column> entry_columns() {
    /// Makes one column that cannot sort, so that the rows keep the order of the folder list.
    auto col = [](std::string title, f32 width, f32 flex, bool numeric) {
        ui::Column c;
        c.title = std::move(title);
        c.width = width;
        c.flex = flex;
        c.numeric = numeric;
        c.sortable = false;
        return c;
    };
    return {col("Name", 280, 1, false), col("Size", 110, 0, true), col("Modified", 150, 0, false),
            col("Kind", 90, 0, false)};
}

/// Gives the names of the floppy formats, in the order of fs::floppy_formats().
std::vector<std::string> format_names() {
    std::vector<std::string> out;
    for (const auto& f : fs::floppy_formats()) {
        out.emplace_back(f.name);
    }
    return out;
}

/// Gives the index of the 1.44 MB format, the usual new floppy.
usize default_format() {
    const auto formats = fs::floppy_formats();
    for (usize i = 0; i < formats.size(); ++i) {
        if (formats[i].name == "1.44 MB") {
            return i;
        }
    }
    return 0;
}

/// Joins a folder of the image and a name with one '/'.
std::string join(const std::string& folder, const std::string& name) {
    return folder == "/" ? "/" + name : folder + "/" + name;
}

/// Gives a date as "YYYY-MM-DD hh:mm", or an empty text.
std::string date_text(const fs::DateTime& d) {
    if (!d.valid()) {
        return {};
    }
    char text[32];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d", d.year, d.month, d.day, d.hour, d.minute);
    return text;
}

/// The file dialog filters of floppy images.
std::vector<ui::FileFilter> image_filters() {
    return {{"Floppy images", {"*.ima", "*.img", "*.vfd", "*.flp", "*.dsk", "*.st", "*.msa", "*.imz"}},
            {"Flux images (SCP)", {"*.scp"}},
            {"PC-98 images (D88, FDI)", {"*.d88", "*.d77", "*.88d", "*.d98", "*.98d", "*.fdi"}},
            {"KryoFlux dumps (trackCC.H.raw)", {"*.raw"}},
            {"All files", {"*"}}};
}

/// Shows the track side of a drive job on the UI thread.
fs::FloppyProgress make_drive_progress(Poster post, ui::Label* label, const char* verb) {
    /// Posts the text of one track side.
    return [post = std::move(post), label, verb](u32 cylinder, u32 head) {
        /// Sets the text on the UI thread.
        post([label, verb, cylinder, head] {
            label->set_text(std::string(verb) + " cylinder " + std::to_string(cylinder) + ", head " +
                            std::to_string(head));
        });
    };
}

}  // namespace

/// Keeps the references and makes the widgets.
FloppyPage::FloppyPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : PageBase(root, shell, std::move(post)), settings_(settings), model_(std::make_shared<ui::StringTableModel>()) {
    build();
    refresh_adapters();
    update_controls();
}

/// Stops the drive job and joins the worker thread.
FloppyPage::~FloppyPage() {
    stop_worker();
}

/// Lists the adapters after the entry that picks the first board, then the floppy drives of the system.
void FloppyPage::refresh_adapters() {
    if (busy_) {
        return;
    }
    adapters_ = list_floppy_adapters();
    system_drives_ = list_system_floppy_drives();
    std::vector<std::string> names{"First Greaseweazle"};
    for (const auto& a : adapters_) {
        names.push_back(a.description.empty() ? a.path : a.path + " (" + a.description + ")");
    }
    for (const auto& d : system_drives_) {
        names.push_back("Drive " + d.device + (d.model.empty() ? "" : " (" + d.model + ")"));
    }
    adapter_list_->set_options(std::move(names));
    adapter_list_->set_selected(0);
}

/// Gives the port of the selected adapter or the device of the selected drive, and the default drive options.
FloppyDriveSettings FloppyPage::drive_settings() const {
    FloppyDriveSettings settings;
    const usize pick = adapter_list_->selected();
    if (pick >= 1 && pick - 1 < adapters_.size()) {
        settings.port = adapters_[pick - 1].path;
    } else if (pick >= 1 + adapters_.size() && pick - 1 - adapters_.size() < system_drives_.size()) {
        settings.device = system_drives_[pick - 1 - adapters_.size()].device;
    }
    settings.stop_on_error = stop_box_->checked();
    return settings;
}

/// Keeps the state and updates the controls.
void FloppyPage::set_busy(bool busy) {
    busy_ = busy;
    if (!busy) {
        drive_label_->set_text("");
    }
    update_controls();
}

/// Reads the disk on the worker thread, then opens the sectors as a new image.
void FloppyPage::start_read() {
    if (busy_) {
        return;
    }
    set_busy(true);
    show_notice(ui::NoticeKind::info, "Reading the floppy disk", "Dub finds the format from the boot sector");
    const auto settings = drive_settings();
    auto progress = make_drive_progress(post_, drive_label_, "Reading");
    /// Reads the disk and posts the result.
    run_worker([this, settings, progress] {
        auto read = std::make_shared<Result<FloppyDriveRead>>(read_floppy_drive(settings, progress, &cancel_));
        /// Opens the sectors as an image and shows the result.
        post_([this, read] {
            set_busy(false);
            if (!read->ok()) {
                show_notice(ui::NoticeKind::error, "The disk could not be read", read->error().message);
                return;
            }
            auto& done = read->value();
            if (done.format == nullptr) {
                show_notice(ui::NoticeKind::warning, "Read the " + done.format_name + " disk",
                            "This page changes FAT images only. To save Amiga disks as ADF files, use Batch read "
                            "with a name that ends in .adf");
                return;
            }
            auto opened = FloppyImage::from_sectors(std::move(done.report.image), {});
            if (!opened.ok()) {
                show_notice(ui::NoticeKind::error, "The disk has no FAT volume that this page changes",
                            opened.error().message);
                return;
            }
            image_.emplace(std::move(opened).value());
            // A Greaseweazle read keeps where each sector is: "Sector map..." shows it.
            image_->set_flux_map(std::move(done.report.flux));
            folder_ = "/";
            refresh();
            const std::string format(done.format_name);
            if (done.report.bad.empty()) {
                show_notice(ui::NoticeKind::success, "Read the " + format + " disk", "Save the image to keep it");
            } else {
                const auto lines = describe_bad_sectors(done.report);
                show_notice(ui::NoticeKind::warning,
                            "Read the " + format + " disk with " + std::to_string(lines.size()) + " bad sectors",
                            lines.front() + (lines.size() > 1 ? ", and more" : "") + ". Bad sectors are zeros");
            }
        });
    });
}

/// Writes a copy of the image on the worker thread.
void FloppyPage::start_write() {
    if (busy_ || !image_) {
        return;
    }
    set_busy(true);
    show_notice(ui::NoticeKind::info, "Writing the floppy disk", "Dub reads each track back to verify it");
    const auto settings = drive_settings();
    auto progress = make_drive_progress(post_, drive_label_, "Writing");
    /// Writes the disk and posts the result.
    run_worker([this, settings, progress, bytes = image_->bytes()] {
        auto written =
            std::make_shared<Result<fs::FloppyReport>>(write_floppy_drive(settings, bytes, progress, &cancel_));
        /// Shows the result of the write.
        post_([this, written] {
            set_busy(false);
            if (!written->ok()) {
                show_notice(ui::NoticeKind::error, "The disk could not be written", written->error().message);
            } else if (written->value().bad.empty()) {
                show_notice(ui::NoticeKind::success, "Wrote and verified the disk", "");
            } else {
                const auto lines = describe_bad_sectors(written->value());
                show_notice(ui::NoticeKind::warning, std::to_string(lines.size()) + " sectors did not verify",
                            lines.front());
            }
        });
    });
}

/// Stops the job: a read or a write stops at the next track side, and a batch that waits for a disk stops now.
void FloppyPage::cancel_drive() {
    cancel_job();
}

/// Runs run_floppy_batch() on the worker thread. Before each disk it posts the request and waits for next_disk().
void FloppyPage::start_batch(const std::filesystem::path& pattern, u32 first, u32 count) {
    if (busy_) {
        return;
    }
    if (pattern.empty() || !pattern.has_filename()) {
        show_notice(ui::NoticeKind::error, "Give the names of the images",
                    "For example a folder and disk###.img: # is the number of the disk, {label} is its label");
        return;
    }
    FloppyBatchSettings settings;
    settings.drive = drive_settings();
    settings.pattern = pattern;
    settings.first = first;
    settings.count = count;
    set_busy(true);
    batch_label_->set_text("");
    auto progress = make_drive_progress(post_, drive_label_, "Reading");
    /// Reads the disks and posts the summary.
    run_worker([this, settings, progress] {
        /// Asks for the disk on the UI thread and waits for the user.
        const NextDisk next = [this](u32 number) {
            waiting_disk_ = number;
            /// Shows the request and enables Next disk.
            post_([this, number] {
                show_notice(ui::NoticeKind::info, "Put disk " + std::to_string(number) + " in the drive",
                            "Then press Next disk. Cancel stops the batch");
                update_controls();
            });
            const bool go = wait_for_user();
            waiting_disk_ = 0;
            /// Disables Next disk.
            post_([this] { update_controls(); });
            return go;
        };
        /// Shows the result of one disk on the UI thread.
        const DiskDone done = [this](const FloppyBatchDisk& disk) {
            /// Sets the line of the disk.
            post_([this, line = describe_batch_disk(disk)] { batch_label_->set_text(line); });
        };
        auto result = std::make_shared<Result<std::vector<FloppyBatchDisk>>>(
            run_floppy_batch(settings, next, done, progress, &cancel_));
        /// Shows the summary of the batch.
        post_([this, result] {
            set_busy(false);
            if (!result->ok()) {
                const bool stopped = result->error().code == ErrorCode::conflict;
                show_notice(stopped ? ui::NoticeKind::info : ui::NoticeKind::error,
                            stopped ? "The batch stopped" : "The batch could not go on", result->error().message);
                return;
            }
            usize saved = 0;
            usize bad = 0;
            usize failed = 0;
            for (const auto& disk : result->value()) {
                if (!disk.error.empty()) {
                    ++failed;
                } else {
                    ++saved;
                    bad += disk.bad_sectors > 0 ? 1 : 0;
                }
            }
            const std::string title = "Saved " + std::to_string(saved) + (saved == 1 ? " disk" : " disks");
            std::string detail;
            if (bad > 0) {
                detail += std::to_string(bad) + " with bad sectors (zeros in the image). ";
            }
            if (failed > 0) {
                detail += std::to_string(failed) + " reads failed and were asked again. ";
            }
            show_notice(bad + failed > 0 ? ui::NoticeKind::warning : ui::NoticeKind::success, title,
                        detail.empty() ? batch_label_->text() : detail);
        });
    });
}

/// Resumes the batch only while it waits for a disk, so that an early press does not skip a request.
void FloppyPage::next_disk() {
    if (waiting_disk_ != 0) {
        resume_job();
    }
}

/// Parses the two number fields (empty is the default) and starts the batch with the pattern field.
void FloppyPage::start_batch_from_fields() {
    /// Parses a field as a number, or gives nothing.
    const auto number = [](const std::string& text, u32 empty) -> std::optional<u32> {
        if (text.empty()) {
            return empty;
        }
        u32 value = 0;
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (ec != std::errc{} || end != text.data() + text.size()) {
            return std::nullopt;
        }
        return value;
    };
    const auto first = number(batch_first_->text(), 1);
    const auto count = number(batch_count_->text(), 0);
    if (!first || !count) {
        show_notice(ui::NoticeKind::error, "The first disk and the count must be numbers",
                    "Count 0 reads disks until you press Cancel");
        return;
    }
    start_batch(path_from_utf8(batch_pattern_->text()), *first, *count);
}

/// Shows the save dialog and puts the chosen name in the pattern field.
void FloppyPage::choose_batch_pattern() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Names of the batch images (# is the disk number)";
    options.filters = image_filters();
    const auto current = path_from_utf8(batch_pattern_->text());
    options.folder = current.has_parent_path() ? current.parent_path() : settings_.output_dir;
    options.file_name = current.has_filename() ? path_to_utf8(current.filename()) : std::string("disk###.img");
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            batch_pattern_->set_text(path_to_utf8(result.paths.front()));
        }
    });
}

/// Lays out the page from the top: header, notices, status, folder bar, table, action rows.
void FloppyPage::build() {
    auto& page = shell_.page(Page::create_floppy);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Floppy image", ui::TextRole::heading);
    format_list_ = &header.emplace<ui::Dropdown>(format_names(), default_format());
    format_list_->set_fixed_size({260, 0});
    format_list_->set_tooltip("The floppy format of a new image");
    label_field_ = &header.emplace<ui::TextField>("", "Label");
    label_field_->set_fixed_size({160, 0});
    new_button_ = &header.emplace<ui::Button>("New", ui::ButtonKind::primary);
    new_button_->on_click([this] { new_image(format_list_->selected(), label_field_->text()); });
    header.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    open_button_ = &header.emplace<ui::Button>("Open...");
    open_button_->on_click([this] { choose_image(); });
    save_button_ = &header.emplace<ui::Button>("Save");
    save_button_->on_click([this] {
        if (image_ && !image_->file().empty()) {
            save_image(image_->file());
        } else {
            choose_save();
        }
    });
    save_as_button_ = &header.emplace<ui::Button>("Save as...");
    save_as_button_->set_tooltip("Save as IMA, IMG, VFD, FLP or DSK (the sectors) or as IMZ (a ZIP file)");
    save_as_button_->on_click([this] { choose_save(); });
    sector_map_button_ = &header.emplace<ui::Button>("Sector map...");
    sector_map_button_->set_tooltip(
        "Show where each sector is on the disk: how well a flux image was read, and what "
        "the FAT volume keeps in each sector");
    sector_map_button_->on_click([this] { show_sector_map(); });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    status_label_ = &page.emplace<ui::Label>("Make a new floppy image or open an image file.", ui::TextRole::body);
    status_label_->set_wrap(true);

    auto& folder_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    folder_row.set_align(ui::Align::center);
    up_button_ = &folder_row.emplace<ui::Button>("Up");
    up_button_->on_click([this] { go_up(); });
    folder_label_ = &folder_row.emplace<ui::Label>("/", ui::TextRole::body);
    folder_label_->set_flex(1);

    table_ = &page.emplace<ui::Table>(entry_columns(), model_, ui::SelectionMode::multiple);
    table_->set_flex(1);
    table_->on_activate([this](usize row) { activate_row(row); });
    table_->on_selection_change([this] { update_controls(); });

    auto& file_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    file_row.set_align(ui::Align::center);
    auto& inject_files = file_row.emplace<ui::Button>("Inject files...");
    inject_files.on_click([this] { choose_inject(false); });
    auto& inject_folder = file_row.emplace<ui::Button>("Inject folder...");
    inject_folder.on_click([this] { choose_inject(true); });
    auto& extract = file_row.emplace<ui::Button>("Extract...");
    extract.on_click([this] { choose_extract(); });
    auto& remove = file_row.emplace<ui::Button>("Delete");
    remove.on_click([this] { delete_selected(); });
    file_row.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    auto& boot_load = file_row.emplace<ui::Button>("Load boot sector...");
    boot_load.on_click([this] { choose_boot(true); });
    auto& boot_save = file_row.emplace<ui::Button>("Save boot sector...");
    boot_save.on_click([this] { choose_boot(false); });

    auto& name_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    name_row.set_align(ui::Align::center);
    name_field_ = &name_row.emplace<ui::TextField>("", "Name");
    name_field_->set_flex(1);
    auto& rename = name_row.emplace<ui::Button>("Rename");
    rename.on_click([this] { rename_selected(name_field_->text()); });
    auto& mkdir = name_row.emplace<ui::Button>("New folder");
    mkdir.on_click([this] { make_folder(name_field_->text()); });
    auto& label = name_row.emplace<ui::Button>("Set label");
    label.on_click([this] { set_label(name_field_->text()); });

    auto& drive_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    drive_row.set_align(ui::Align::center);
    drive_row.emplace<ui::Label>("Floppy drive", ui::TextRole::body);
    adapter_list_ = &drive_row.emplace<ui::Dropdown>(std::vector<std::string>{"First Greaseweazle"}, 0);
    adapter_list_->set_fixed_size({260, 0});
    adapter_list_->set_tooltip("The Greaseweazle USB floppy adapter, or a USB or built-in floppy drive of the system");
    auto& refresh_list = drive_row.emplace<ui::Button>("Refresh");
    refresh_list.on_click([this] { refresh_adapters(); });
    read_button_ = &drive_row.emplace<ui::Button>("Read disk");
    read_button_->set_tooltip("Read the disk in drive A into a new image");
    read_button_->on_click([this] { start_read(); });
    write_button_ = &drive_row.emplace<ui::Button>("Write to disk");
    write_button_->set_tooltip("Write the image to the disk in drive A and verify it");
    write_button_->on_click([this] { start_write(); });
    cancel_button_ = &drive_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel_drive(); });
    stop_box_ = &drive_row.emplace<ui::CheckBox>("Stop on disk reading error", false);
    stop_box_->set_tooltip("Stop at the first sector that stays bad after the retries (drives of the system)");
    drive_label_ = &drive_row.emplace<ui::Label>("", ui::TextRole::caption);
    drive_label_->set_flex(1);

    auto& batch_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    batch_row.set_align(ui::Align::center);
    batch_row.emplace<ui::Label>("Batch read", ui::TextRole::body);
    batch_pattern_ =
        &batch_row.emplace<ui::TextField>(path_to_utf8(settings_.output_dir / "disk###.img"), "Image names");
    batch_pattern_->set_fixed_size({300, 0});
    batch_pattern_->set_tooltip("The image files: # is the number of the disk, {label} is the label of the disk");
    auto& pattern_button = batch_row.emplace<ui::Button>("Choose...");
    pattern_button.on_click([this] { choose_batch_pattern(); });
    batch_row.emplace<ui::Label>("First", ui::TextRole::body);
    batch_first_ = &batch_row.emplace<ui::TextField>("1", "1");
    batch_first_->set_fixed_size({60, 0});
    batch_row.emplace<ui::Label>("Disks", ui::TextRole::body);
    batch_count_ = &batch_row.emplace<ui::TextField>("0", "0");
    batch_count_->set_fixed_size({60, 0});
    batch_count_->set_tooltip("The disks to read. 0 reads disks until you press Cancel");
    batch_button_ = &batch_row.emplace<ui::Button>("Start batch");
    batch_button_->set_tooltip("Read many disks, one after the other, into image files");
    batch_button_->on_click([this] { start_batch_from_fields(); });
    next_button_ = &batch_row.emplace<ui::Button>("Next disk", ui::ButtonKind::primary);
    next_button_->set_tooltip("The next disk is in the drive");
    next_button_->on_click([this] { next_disk(); });
    batch_label_ = &batch_row.emplace<ui::Label>("", ui::TextRole::caption);
    batch_label_->set_flex(1);

    build_other_row(page);

    image_buttons_ = {save_as_button_, sector_map_button_, up_button_, &inject_files, &inject_folder,
                      &boot_load,      &boot_save,         &mkdir,     &label};
    selection_buttons_ = {&extract, &remove, &rename};
}

/// Lays out the row: the computer, the format, the label, the file buttons, the count and Make image.
void FloppyPage::build_other_row(ui::Stack& page) {
    auto& row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    row.set_align(ui::Align::center);
    row.emplace<ui::Label>("Other computer", ui::TextRole::body);
    std::vector<std::string> systems;
    for (const auto* maker : disk_makers()) {
        systems.emplace_back(maker->title());
    }
    other_system_list_ = &row.emplace<ui::Dropdown>(std::move(systems), 0);
    other_system_list_->set_fixed_size({200, 0});
    other_system_list_->set_tooltip("The computer of the new image");
    other_system_list_->on_change([this](usize index) { select_other_system(index); });
    other_format_list_ = &row.emplace<ui::Dropdown>(std::vector<std::string>{}, 0);
    other_format_list_->set_fixed_size({280, 0});
    other_format_list_->set_tooltip("The disk format of the new image");
    other_label_ = &row.emplace<ui::TextField>("", "Disk name");
    other_label_->set_fixed_size({140, 0});
    auto& add_files = row.emplace<ui::Button>("Add files...");
    add_files.on_click([this] { choose_other_sources(false); });
    auto& add_folder = row.emplace<ui::Button>("Add folder...");
    add_folder.on_click([this] { choose_other_sources(true); });
    auto& clear = row.emplace<ui::Button>("Clear");
    clear.on_click([this] { clear_other_sources(); });
    other_count_ = &row.emplace<ui::Label>("", ui::TextRole::caption);
    other_count_->set_flex(1);
    auto& make = row.emplace<ui::Button>("Make image...");
    make.set_tooltip("Make the image with the chosen files and save it");
    make.on_click([this] { choose_other_image(); });
    select_other_system(0);
}

/// Lists the formats of the computer and shows its notes on names as the tooltip of the label field.
void FloppyPage::select_other_system(usize index) {
    const auto makers = disk_makers();
    if (index >= makers.size()) {
        return;
    }
    other_system_list_->set_selected(index);
    std::vector<std::string> formats;
    for (const auto& f : makers[index]->formats()) {
        formats.emplace_back(f.description);
    }
    other_format_list_->set_options(std::move(formats));
    other_format_list_->set_selected(0);
    other_label_->set_tooltip(std::string(makers[index]->file_notes()));
    update_other_count();
}

/// Appends the sources and shows the count.
void FloppyPage::add_other_sources(const std::vector<std::filesystem::path>& sources) {
    other_sources_.insert(other_sources_.end(), sources.begin(), sources.end());
    update_other_count();
}

/// Empties the list and shows the count.
void FloppyPage::clear_other_sources() {
    other_sources_.clear();
    update_other_count();
}

/// Shows "N files and folders chosen", or a hint when there are none.
void FloppyPage::update_other_count() {
    const auto n = other_sources_.size();
    other_count_->set_text(n == 0
                               ? std::string("No files chosen: the image will be empty")
                               : std::to_string(n) + (n == 1 ? " file or folder chosen" : " files and folders chosen"));
}

/// Reads the chosen files, makes the image with the maker and writes it.
bool FloppyPage::make_other_image(const std::filesystem::path& file) {
    const auto makers = disk_makers();
    const auto index = other_system_list_->selected();
    if (index >= makers.size()) {
        return false;
    }
    const auto& maker = *makers[index];
    const auto formats = maker.formats();
    const auto format = other_format_list_->selected();
    auto files = gather_disk_files(other_sources_, maker.folders());
    if (!report(files.ok() ? Result<void>{} : Result<void>{files.error()}, "Cannot read the files")) {
        return false;
    }
    DiskMakeRequest request;
    request.format = format < formats.size() ? std::string(formats[format].name) : std::string();
    request.label = other_label_->text();
    request.files = std::move(files).value();
    if (!report(make_disk_image_file(maker, request, file, true), "Cannot make the image")) {
        return false;
    }
    show_notice(ui::NoticeKind::success, "Made " + path_to_utf8(file.filename()),
                std::string(maker.title()) + ", " +
                    (format < formats.size() ? std::string(formats[format].description) : std::string()));
    return true;
}

/// Shows the open dialog for files, or the folder dialog, then adds the choice.
void FloppyPage::choose_other_sources(bool folders) {
    ui::FileDialogOptions options;
    options.mode = folders ? ui::FileDialogMode::folder : ui::FileDialogMode::open;
    options.title = folders ? "Add a folder" : "Add files";
    options.accept_label = "Add";
    options.multiple = !folders;
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen) {
            add_other_sources(result.paths);
        }
    });
}

/// Shows the save dialog with the usual extension of the format, then makes the image.
void FloppyPage::choose_other_image() {
    const auto makers = disk_makers();
    const auto index = other_system_list_->selected();
    if (index >= makers.size()) {
        return;
    }
    const auto formats = makers[index]->formats();
    const auto format = other_format_list_->selected();
    const std::string ext = format < formats.size() ? std::string(formats[format].extension) : std::string(".img");
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Save the new image";
    options.folder = settings_.output_dir;
    options.file_name = "disk" + ext;
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            make_other_image(result.paths.front());
        }
    });
}

/// Formats a new image and shows its root folder.
void FloppyPage::new_image(usize format, const std::string& label) {
    const auto formats = fs::floppy_formats();
    if (format >= formats.size()) {
        return;
    }
    fs::FloppyOptions options;
    options.label = label;
    options.volume_id = static_cast<u32>(std::chrono::system_clock::now().time_since_epoch().count());
    auto made = FloppyImage::create(formats[format].name, options);
    if (!report(made.ok() ? Result<void>{} : Result<void>(made.error()), "The image could not be made")) {
        return;
    }
    image_.emplace(std::move(made).value());
    folder_ = "/";
    refresh();
}

/// Reads the file and shows its root folder.
void FloppyPage::open_image(const std::filesystem::path& file) {
    auto opened = FloppyImage::open(file);
    if (!report(opened.ok() ? Result<void>{} : Result<void>(opened.error()), "The image could not be opened")) {
        return;
    }
    image_.emplace(std::move(opened).value());
    folder_ = "/";
    refresh();
}

/// Writes the file and shows a success notice.
void FloppyPage::save_image(const std::filesystem::path& file) {
    if (!image_) {
        return;
    }
    if (report(image_->save(file), "The image could not be saved")) {
        show_notice(ui::NoticeKind::success, "Saved", path_to_utf8(file));
        refresh();
    }
}

/// Lists the folder, or shows the error and keeps the old folder.
void FloppyPage::show_folder(const std::string& folder) {
    if (!image_) {
        return;
    }
    auto listed = image_->list(folder);
    if (!report(listed.ok() ? Result<void>{} : Result<void>(listed.error()), "The folder could not be opened")) {
        return;
    }
    folder_ = folder.empty() ? "/" : folder;
    refresh();
}

/// Cuts the last name of the shown folder.
void FloppyPage::go_up() {
    if (folder_ == "/") {
        return;
    }
    const auto slash = folder_.rfind('/');
    show_folder(slash == 0 || slash == std::string::npos ? "/" : folder_.substr(0, slash));
}

/// Opens a folder row; a file row does nothing.
void FloppyPage::activate_row(usize row) {
    if (row < entries_.size() && entries_[row].folder) {
        show_folder(join(folder_, entries_[row].name));
    }
}

/// Selects the row in the table.
void FloppyPage::select_row(usize row) {
    if (row < entries_.size()) {
        table_->select(root_.context(), row);
        update_controls();
    }
}

/// Injects each source, and stops at the first error.
void FloppyPage::inject(const std::vector<std::filesystem::path>& sources, bool replace) {
    if (!image_) {
        return;
    }
    for (const auto& source : sources) {
        if (!report(image_->inject(source, folder_, replace), "Not injected: " + path_to_utf8(source.filename()))) {
            break;
        }
    }
    refresh();
}

/// Extracts each selected entry, and stops at the first error.
void FloppyPage::extract_selected(const std::filesystem::path& target) {
    if (!image_) {
        return;
    }
    const auto paths = selected_paths();
    for (const auto& path : paths) {
        if (!report(image_->extract(path, target), "Not extracted: " + path)) {
            return;
        }
    }
    if (!paths.empty()) {
        show_notice(ui::NoticeKind::success, "Extracted",
                    std::to_string(paths.size()) + " items to " + path_to_utf8(target));
    }
}

/// Deletes each selected entry.
void FloppyPage::delete_selected() {
    if (!image_) {
        return;
    }
    for (const auto& path : selected_paths()) {
        if (!report(image_->remove(path), "Not deleted: " + path)) {
            break;
        }
    }
    refresh();
}

/// Renames the first selected entry.
void FloppyPage::rename_selected(const std::string& name) {
    const auto paths = selected_paths();
    if (!image_ || paths.empty() || name.empty()) {
        return;
    }
    report(image_->rename(paths.front(), name), "Not renamed");
    refresh();
}

/// Makes the folder in the shown folder.
void FloppyPage::make_folder(const std::string& name) {
    if (!image_ || name.empty()) {
        return;
    }
    report(image_->make_folder(join(folder_, name)), "The folder could not be made");
    refresh();
}

/// Sets the label.
void FloppyPage::set_label(const std::string& label) {
    if (!image_) {
        return;
    }
    report(image_->set_label(label), "The label could not be set");
    refresh();
}

/// Loads the boot code.
void FloppyPage::load_boot_sector(const std::filesystem::path& file) {
    if (!image_) {
        return;
    }
    if (report(image_->load_boot_sector(file), "The boot sector could not be loaded")) {
        show_notice(ui::NoticeKind::success, "Boot sector loaded", "The BIOS parameter block of the image stays.");
    }
    refresh();
}

/// Writes the boot sector.
void FloppyPage::save_boot_sector(const std::filesystem::path& file) {
    if (image_ && report(image_->save_boot_sector(file), "The boot sector could not be saved")) {
        show_notice(ui::NoticeKind::success, "Boot sector saved", path_to_utf8(file));
    }
}

/// Gives the first cell of each row.
std::vector<std::string> FloppyPage::row_names() const {
    std::vector<std::string> out;
    for (usize i = 0; i < model_->row_count(); ++i) {
        out.emplace_back(model_->cell(i, 0));
    }
    return out;
}

/// Gives the text of the status label.
std::string FloppyPage::status_text() const {
    return status_label_->text();
}

/// Lists the shown folder (the root folder when it is gone), and updates the rows, the status and the controls.
void FloppyPage::refresh() {
    const usize old_count = model_->row_count();
    entries_.clear();
    std::vector<std::vector<std::string>> rows;
    if (image_) {
        auto listed = image_->list(folder_);
        if (!listed.ok() && folder_ != "/") {
            folder_ = "/";
            listed = image_->list(folder_);
        }
        if (listed.ok()) {
            entries_ = std::move(listed).value();
        }
        for (const auto& e : entries_) {
            rows.push_back({e.name, e.folder ? std::string() : std::to_string(e.size), date_text(e.modified),
                            e.folder ? "Folder" : "File"});
        }
        const auto* format = image_->format();
        std::string status = std::string(format != nullptr ? format->name : std::string_view("Other size")) + ", " +
                             (image_->fat12() ? "FAT12" : "FAT16") + ", " + format_size(image_->free_bytes()) + " free";
        const std::string label = image_->label();
        if (!label.empty()) {
            status += ", label " + label;
        }
        status += image_->file().empty() ? std::string(", not saved") : ", " + path_to_utf8(image_->file());
        if (image_->changed() && !image_->file().empty()) {
            status += " (changed)";
        }
        status_label_->set_text(status);
    }
    folder_label_->set_text(folder_);
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    update_controls();
}

/// Hides the notices for a good result, else shows the error. Gives true for a good result.
bool FloppyPage::report(const Result<void>& result, const std::string& what) {
    if (result.ok()) {
        show_notice(ui::NoticeKind::info, "", "");
        return true;
    }
    show_notice(ui::NoticeKind::error, what, result.error().message);
    return false;
}

/// Enables Save when the image has changes or no file, and the other buttons when an image or a selection is there.
void FloppyPage::update_controls() {
    save_button_->set_enabled(image_.has_value() && (image_->changed() || image_->file().empty()));
    read_button_->set_enabled(!busy_);
    write_button_->set_enabled(!busy_ && image_.has_value());
    cancel_button_->set_enabled(busy_);
    adapter_list_->set_enabled(!busy_);
    stop_box_->set_enabled(!busy_);
    batch_button_->set_enabled(!busy_);
    next_button_->set_enabled(waiting_disk_ != 0);
    for (auto* b : image_buttons_) {
        b->set_enabled(image_.has_value());
    }
    up_button_->set_enabled(image_.has_value() && folder_ != "/");
    const bool selected = image_.has_value() && !table_->selected_rows().empty();
    for (auto* b : selection_buttons_) {
        b->set_enabled(selected);
    }
    relayout();
}

/// Joins the shown folder and the name of each selected row.
std::vector<std::string> FloppyPage::selected_paths() const {
    std::vector<std::string> out;
    for (const usize row : table_->selected_rows()) {
        if (row < entries_.size()) {
            out.push_back(join(folder_, entries_[row].name));
        }
    }
    return out;
}

/// Shows the open dialog, then opens the chosen image.
void FloppyPage::choose_image() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Open a floppy image";
    options.filters = image_filters();
    if (image_ && !image_->file().empty()) {
        options.folder = image_->file().parent_path();
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            open_image(result.paths.front());
        }
    });
}

/// Shows the save dialog, then saves the image.
void FloppyPage::choose_save() {
    if (!image_) {
        return;
    }
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Save the floppy image";
    options.filters = image_filters();
    options.folder = image_->file().empty() ? settings_.output_dir : image_->file().parent_path();
    options.file_name = image_->file().empty() ? std::string("floppy.ima") : path_to_utf8(image_->file().filename());
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            save_image(result.paths.front());
        }
    });
}

/// Shows the open dialog for files, or the folder dialog, then injects the choice.
void FloppyPage::choose_inject(bool folders) {
    if (!image_) {
        return;
    }
    ui::FileDialogOptions options;
    options.mode = folders ? ui::FileDialogMode::folder : ui::FileDialogMode::open;
    options.title = folders ? "Inject a folder" : "Inject files";
    options.accept_label = "Inject";
    options.multiple = !folders;
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen) {
            inject(result.paths);
        }
    });
}

/// Shows the folder dialog, then extracts the selected entries into the chosen folder.
void FloppyPage::choose_extract() {
    if (!image_ || selected_paths().empty()) {
        return;
    }
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Extract to a folder";
    options.accept_label = "Extract here";
    options.folder = settings_.output_dir;
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            extract_selected(result.paths.front());
        }
    });
}

/// Shows the open or the save dialog for a boot sector file, then loads or saves it.
void FloppyPage::choose_boot(bool load) {
    if (!image_) {
        return;
    }
    ui::FileDialogOptions options;
    options.mode = load ? ui::FileDialogMode::open : ui::FileDialogMode::save;
    options.title = load ? "Load a boot sector (512 bytes)" : "Save the boot sector";
    options.file_name = load ? std::string() : std::string("bootsect.bin");
    options.filters = {{"Boot sectors", {"*.bin", "*.bs", "*.sec"}}, {"All files", {"*"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this, load](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        if (load) {
            load_boot_sector(result.paths.front());
        } else {
            save_boot_sector(result.paths.front());
        }
    });
}

/// Gives the read map of a flux image first (from the flux map that the image kept when it opened), then the use map
/// of the FAT volume.
std::vector<std::shared_ptr<const SectorMap>> FloppyPage::sector_maps() const {
    std::vector<std::shared_ptr<const SectorMap>> maps;
    if (!image_) {
        return maps;
    }
    if (!image_->flux_map().empty()) {
        maps.push_back(std::make_shared<SurfaceMap>(surface_from_flux(image_->flux_map())));
    }
    if (auto usage = map_floppy_usage(image_->bytes()); usage.ok()) {
        maps.push_back(std::make_shared<SurfaceMap>(std::move(usage).value()));
    }
    return maps;
}

/// Opens the dialog with the maps of the image, or shows why there is none.
SectorMapPanel* FloppyPage::show_sector_map() {
    auto maps = sector_maps();
    if (maps.empty()) {
        show_notice(ui::NoticeKind::warning, "No sector map", "Open or make an image first.");
        return nullptr;
    }
    const std::string name =
        image_->file().empty() ? std::string("new image") : path_to_utf8(image_->file().filename());
    return show_sector_map_dialog(root_.context(), "Sector map: " + name, std::move(maps));
}

}  // namespace dc::dub::app
