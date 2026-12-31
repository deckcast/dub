// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "explore_files_page.hpp"

#include "erase_menu.hpp"

#include <deckcast/audio/file_reader.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/base/text_format.hpp>
#include <deckcast/dub/drive_tools.hpp>
#include <deckcast/dub/image_formats.hpp>
#include <deckcast/formats/emu_bank.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/disc_keys.hpp>
#include <deckcast/fs/file_drive.hpp>

#include <deckcast/fs/archive.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <random>
#include <system_error>
#include <utility>

namespace dc::dub::app {

namespace {

/// The sample rate of the audio preview: the player and the output use it, and FFmpeg converts each file to it.
constexpr u32 kPreviewRate = 48000;

/// The columns of the file table.
enum Col : usize { kName, kSize, kModified, kKind, kColumnCount };

/// Gives the table columns.
std::vector<ui::Column> file_columns() {
    return {table_column("Name", 320, 1, false), table_column("Size", 100, 0, true),
            table_column("Modified", 140, 0, false), table_column("Type", 200, 0, false)};
}

/// Gives the path of a child of a folder of the image.
std::string child_path(const std::string& folder, const std::string& name) {
    return (folder == "/" ? std::string() : folder) + "/" + name;
}

using text::same_name_ascii;

/// Copies a file of the image to the work folder and gives the path of the copy. It fails when the copy fails.
Result<std::filesystem::path> copy_out(ImageBrowser& browser, const std::string& path,
                                       const std::filesystem::path& work, const std::atomic<bool>* cancel) {
    auto copied = browser.extract(path, work, {}, cancel);
    if (!copied.ok()) {
        return copied.error();
    }
    if (!copied.value().failed.empty()) {
        return fail(ErrorCode::io, copied.value().failed.front());
    }
    return work / path_from_utf8(safe_file_name(path.substr(path.find_last_of('/') + 1)));
}

/// Copies an E-mu file of the image (and, for an Emulator X bank, the sample files of its SamplePool folder) to the
/// work folder, then writes its samples as WAV files in the folder (save_emu_samples()). The names of the sample
/// files are found without the case of the letters, because a disc can give them in capitals.
Result<EmuSampleReport> copy_and_save_samples(ImageBrowser& browser, const std::string& path,
                                              const std::filesystem::path& work, const std::filesystem::path& folder,
                                              const std::atomic<bool>* cancel) {
    auto file = copy_out(browser, path, work, cancel);
    if (!file.ok()) {
        return file.error();
    }
    std::ifstream in(file.value(), std::ios::binary);
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto bank = formats::read_emu_bank(bytes);
    if (!bank.ok()) {
        return bank.error();
    }
    const auto cut = path.find_last_of('/');
    const std::string pool = path.substr(0, cut) + "/SamplePool";
    const auto name = path_from_utf8(path.substr(cut + 1));
    std::optional<std::vector<BrowseEntry>> pool_entries;
    for (const auto& item : bank.value().items) {
        if (formats::emu_item_kind(item.type) != formats::EmuItemKind::sample_link) {
            continue;
        }
        if (!pool_entries) {
            auto listed = browser.list(pool);
            pool_entries = listed.ok() ? std::move(listed).value() : std::vector<BrowseEntry>{};
        }
        const auto wanted = path_to_utf8(emulator_x_sample_file(name, item.number).filename());
        const auto target = emulator_x_sample_file(file.value(), item.number);
        for (const auto& entry : *pool_entries) {
            if (entry.folder || !same_name_ascii(entry.name, wanted)) {
                continue;
            }
            auto copied = copy_out(browser, pool + "/" + entry.name, target.parent_path(), cancel);
            if (!copied.ok()) {
                return copied.error();
            }
            if (copied.value() != target) {
                std::error_code ec;
                std::filesystem::rename(copied.value(), target, ec);
            }
            break;
        }
    }
    return save_emu_samples(file.value(), folder, true);
}

}  // namespace

/// Names the container, the session, the file system and the label. An archive gives its format and its name.
std::string describe_browse(const BrowseInfo& info) {
    if (info.file_system == BrowseFileSystem::archive) {
        std::string text = info.archive_format + " archive";
        if (!info.label.empty()) {
            text += " · " + info.label;
        }
        if (info.needs_password) {
            text += " · encrypted files";
        }
        return text;
    }
    std::string text = info.removable ? "USB drive" : info.disc ? "Disc" : fs::to_string(info.format);
    if (info.partition != 0) {
        text += " · partition " + std::to_string(info.partition) + " of " + std::to_string(info.partitions.size());
    } else if (!info.removable) {
        text += " · session " + std::to_string(info.session) + " of " + std::to_string(info.sessions);
    }
    text += " · ";
    text += to_string(info.file_system);
    if (!info.label.empty()) {
        text += " · " + info.label;
    }
    if (info.estimated) {
        text += " · track layout estimated from the sectors";
    }
    if (const auto console = describe_console(info.console); !console.empty()) {
        text += " · " + console;
    }
    return text;
}

/// Keeps the references, makes the widgets and shows the empty state.
ExploreFilesPage::ExploreFilesPage(ui::Root& root, Shell& shell, Post post, DiscSource& source, AppSettings& settings)
    : PageBase(root, shell, std::move(post)),
      source_(source),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    build();
    refresh_drives();
    set_state(State::empty);
}

/// Stops an extract, waits for the worker, closes the image and removes the temporary files.
ExploreFilesPage::~ExploreFilesPage() {
    stop_worker();
    output_.reset();
    player_.reset();
    browser_.reset();
    if (!nested_root_.empty()) {
        std::error_code ignored;
        std::filesystem::remove_all(nested_root_, ignored);
    }
}

/// Lays out the page from the top: header, drive row, notices, facts, path row, table, destination row, progress.
void ExploreFilesPage::build() {
    auto& page = shell_.page(PageId::explore_files);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Files", ui::TextRole::heading);
    image_field_ = &header.emplace<ui::TextField>("",
                                                  "Disc image or archive (.iso, .cue, .ccd, .mds, .nrg, .dmg, .zip, "
                                                  ".7z, .rar, .tar.gz, .sit, .chm, .arj and more)");
    image_field_->set_flex(1);
    browse_button_ = &header.emplace<ui::Button>("Browse...");
    browse_button_->on_click([this] { choose_image(); });
    open_button_ = &header.emplace<ui::Button>("Open");
    open_button_->on_click([this] {
        if (!image_field_->text().empty()) {
            open_image(path_from_utf8(image_field_->text()));
        }
    });

    // The password of an encrypted DMG. The row shows when an image needs one.
    password_row_ = &page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    password_row_->set_align(ui::Align::center);
    password_row_->emplace<ui::Label>("Password", ui::TextRole::caption);
    password_field_ = &password_row_->emplace<ui::TextField>("", "The password of the encrypted image");
    password_field_->set_masked(true);
    password_field_->set_flex(1);
    password_field_->on_submit([this](const std::string& text) { unlock(text); });
    unlock_button_ = &password_row_->emplace<ui::Button>("Unlock", ui::ButtonKind::primary);
    unlock_button_->on_click([this] { unlock(password_field_->text()); });
    password_row_->set_visible(false);

    // The keys of an encrypted game disc. The row shows when an image needs keys.
    keys_row_ = &page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    keys_row_->set_align(ui::Align::center);
    auto& keys_text = keys_row_->emplace<ui::Label>("This game disc has encrypted files", ui::TextRole::caption);
    keys_text.set_flex(1);
    keys_button_ = &keys_row_->emplace<ui::Button>("Choose key file…");
    keys_button_->on_click([this] { choose_keys(); });
    keys_row_->set_visible(false);

    // The partitions of a hard disk image (E01, VHD and others). The row shows when the image has a partition table.
    partition_row_ = &page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    partition_row_->set_align(ui::Align::center);
    partition_row_->emplace<ui::Label>("Partition", ui::TextRole::caption);
    partition_list_ = &partition_row_->emplace<ui::Dropdown>(std::vector<std::string>{});
    partition_list_->set_fixed_size({480, 0});
    partition_list_->set_tooltip("Open the file system of another partition of the disk");
    partition_list_->on_change([this](usize i) {
        if (i < partitions_.size()) {
            open_partition(partitions_[i].number);
        }
    });
    partition_row_->set_visible(false);

    // The file systems of a disc (ISO 9660, Joliet, UDF and others). The row shows when the disc has more than one.
    volume_row_ = &page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    volume_row_->set_align(ui::Align::center);
    volume_row_->emplace<ui::Label>("File system", ui::TextRole::caption);
    volume_list_ = &volume_row_->emplace<ui::Dropdown>(std::vector<std::string>{});
    volume_list_->set_fixed_size({480, 0});
    volume_list_->set_tooltip("Show the files of another file system of the disc");
    volume_list_->on_change([this](usize i) {
        if (i < volumes_.size()) {
            open_volume(volumes_[i].number);
        }
    });
    volume_row_->set_visible(false);

    auto& drive_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    drive_row.set_align(ui::Align::center);
    drive_row.emplace<ui::Label>("Or the drive", ui::TextRole::caption);
    drive_list_ = &drive_row.emplace<ui::Dropdown>(std::vector<std::string>{"No drive"});
    drive_list_->set_fixed_size({420, 0});
    refresh_button_ = &drive_row.emplace<ui::Button>("Refresh");
    refresh_button_->set_tooltip("List the drives again");
    refresh_button_->on_click([this] { refresh_drives(); });
    open_disc_button_ = &drive_row.emplace<ui::Button>("Open drive");
    open_disc_button_->set_tooltip(
        "Show the files of the CD, DVD or BD in the drive, or of the USB drive or memory card. A USB drive stays "
        "mounted: Dub only reads it");
    open_disc_button_->on_click([this] {
        if (const auto drive = selected_drive(); !drive.empty()) {
            open_disc(drive);
        }
    });

    add_notices(page);

    facts_ = &page.emplace<ui::Label>("No image is open.", ui::TextRole::body);

    auto& path_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    path_row.set_align(ui::Align::center);
    back_button_ = &path_row.emplace<ui::Button>("Back");
    back_button_->on_click([this] { go_back(); });
    back_button_->set_visible(false);
    up_button_ = &path_row.emplace<ui::Button>("Up");
    up_button_->set_tooltip("Show the folder above");
    up_button_->on_click([this] { go_up(); });
    path_label_ = &path_row.emplace<ui::Label>("/", ui::TextRole::value);
    path_label_->set_flex(1);
    lost_box_ = &path_row.emplace<ui::CheckBox>("Also search free space", false);
    lost_box_->set_tooltip("Also find files without a record in the free space by their headers (FAT, exFAT, NTFS)");
    recover_button_ = &path_row.emplace<ui::Button>("Find deleted files");
    recover_button_->set_tooltip(
        "Find deleted files (FAT, exFAT, NTFS) and the files that a later session of a disc deleted or replaced");
    recover_button_->on_click([this] { start_recover_scan(lost_box_->checked()); });
    preview_button_ = &path_row.emplace<ui::Button>("Preview");
    preview_button_->set_tooltip("Play, show or read the selected file before you extract it");
    preview_button_->on_click([this] { preview_selected(); });
    files_button_ = &path_row.emplace<ui::Button>("Show folders");
    files_button_->set_tooltip("Show the folders of the image again");
    files_button_->on_click([this] { show_files(); });
    files_button_->set_visible(false);
    list_button_ = &path_row.emplace<ui::Button>("Save list...");
    list_button_->set_tooltip("Write the list of the files below this folder as text, HTML or XML");
    list_button_->on_click([this] { choose_list_file(); });
    change_button_ = &path_row.emplace<ui::Button>("Change");
    change_button_->set_tooltip(
        "Add files and folders, make a folder, rename or delete (FAT, exFAT and NTFS on a USB drive, a memory card "
        "or a disk image)");
    change_button_->on_click([this] {
        ui::PopupOptions options;
        options.anchor = change_button_->bounds();
        ui::Menu::open(root_.context(), change_menu_items(), options);
    });
    erase_button_ = &path_row.emplace<ui::Button>("Secure erase");
    erase_button_->set_tooltip(
        "Write over the selected files, the selected deleted files or the free space, so that no tool can recover "
        "them (FAT, exFAT and NTFS on a USB drive, a memory card or a disk image)");
    erase_button_->on_click([this] {
        ui::PopupOptions options;
        options.anchor = erase_button_->bounds();
        ui::Menu::open(root_.context(), secure_erase_menu_items(), options);
    });

    auto& body = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    body.set_flex(1);
    table_ = &body.emplace<ui::Table>(file_columns(), model_, ui::SelectionMode::multiple);
    table_->set_flex(1);

    // The preview pane: the name, the facts, and a picture, a text, or the play buttons.
    preview_pane_ = &body.emplace<ui::Stack>(ui::Axis::vertical, 8.0f);
    preview_pane_->set_fixed_size({340, 0});
    auto& preview_head = preview_pane_->emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    preview_head.set_align(ui::Align::center);
    preview_title_ = &preview_head.emplace<ui::Label>("", ui::TextRole::heading);
    preview_title_->set_flex(1);
    auto& close = preview_head.emplace<ui::Button>("Close");
    close.set_tooltip("Close the preview");
    close.on_click([this] { close_preview(); });
    preview_facts_ = &preview_pane_->emplace<ui::Label>("", ui::TextRole::caption);
    preview_image_ = &preview_pane_->emplace<ui::ImageView>(340.0f, 260.0f);
    preview_image_->set_fit(ui::ImageFit::contain);
    play_row_ = &preview_pane_->emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    play_button_ = &play_row_->emplace<ui::Button>("Play", ui::ButtonKind::primary);
    play_button_->on_click([this] { play_preview(); });
    stop_button_ = &play_row_->emplace<ui::Button>("Stop");
    stop_button_->on_click([this] { stop_preview(); });
    save_samples_button_ = &preview_pane_->emplace<ui::Button>("Save samples as WAV");
    save_samples_button_->set_tooltip("Write each sample of the bank as a WAV file in the destination folder");
    save_samples_button_->on_click([this] { start_save_samples(); });
    preview_text_ = &preview_pane_->emplace<ui::TextArea>();
    preview_text_->set_read_only(true);
    preview_text_->set_rows(18);
    preview_text_->set_flex(1);
    preview_pane_->set_visible(false);
    table_->set_grid_lines(ui::GridLines::horizontal);
    table_->on_activate([this](usize row) { activate_row(row); });

    auto& destination_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    destination_row.set_align(ui::Align::center);
    destination_row.emplace<ui::Label>("Extract to", ui::TextRole::caption);
    destination_field_ = &destination_row.emplace<ui::TextField>("", "Destination folder");
    destination_field_->set_flex(1);
    destination_field_->on_change([this](const std::string&) { set_state(state_); });
    destination_button_ = &destination_row.emplace<ui::Button>("Browse...");
    destination_button_->on_click([this] { choose_destination(); });
    cancel_button_ = &destination_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    extract_selected_button_ = &destination_row.emplace<ui::Button>("Extract selected");
    extract_selected_button_->set_tooltip(
        "Extract the selected files and folders, or this folder when none is selected");
    extract_selected_button_->on_click([this] { start_extract_selected(); });
    extract_all_button_ = &destination_row.emplace<ui::Button>("Extract all", ui::ButtonKind::primary);
    extract_all_button_->on_click([this] { start_extract_all(); });

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
}

/// Forgets the files that hold the image, then opens it.
void ExploreFilesPage::open_image(const std::filesystem::path& image, std::string password,
                                  std::optional<int> partition) {
    if (busy()) {
        return;
    }
    clear_nesting();
    open_path(image, std::move(password), {partition, {}});
}

/// Closes the image and removes the temporary folder.
void ExploreFilesPage::clear_nesting() {
    parents_.clear();
    restore_folder_.clear();
    next_destination_.reset();
    if (!nested_root_.empty()) {
        browser_.reset();
        std::error_code ignored;
        std::filesystem::remove_all(nested_root_, ignored);
        nested_root_.clear();
    }
}

/// Sets the partition and the file system.
BrowseOptions ExploreFilesPage::BrowsePart::options() const {
    BrowseOptions out;
    out.partition = partition;
    out.volume = volume;
    return out;
}

/// Opens the image on the worker thread. An extract in progress keeps the image.
void ExploreFilesPage::open_path(const std::filesystem::path& image, std::string password, BrowsePart part) {
    if (busy()) {
        return;
    }
    part_ = part;
    job_image_ = image;
    job_drive_.clear();
    password_ = password;
    image_field_->set_text(path_to_utf8(image));
    // The worker gets a new browser; the old one closes on the UI thread first.
    browser_.reset();
    entries_.clear();
    update_rows();
    set_state(State::opening);
    show_notice(ui::NoticeKind::info, "Opening the image", "The sessions, the tracks and the file system");
    run_worker([this, image, password = std::move(password), part, keys = keys_] {
        auto options = part.options();
        options.password = password;
        options.keys = keys;
        // The post function keeps copies, so the browser goes through a shared pointer.
        auto browser = std::make_shared<Result<std::unique_ptr<ImageBrowser>>>(open_image_browser(image, options));
        // Ask for a password only when the image or archive needs one: a wrong password and a missing one look the
        // same.
        const bool locked = !browser->ok() && browser->error().code == ErrorCode::invalid_argument &&
                            (fs::image_needs_password(image) || fs::looks_like_archive(image));
        post_([this, image, browser, locked, wrong = !password.empty()] {
            if (locked) {
                ask_password(image, wrong);
                return;
            }
            apply_open(image, {}, std::move(*browser));
        });
    });
}

/// Opens the partition when it is not the open one.
void ExploreFilesPage::open_partition(int number) {
    if (browser_ && browser_->info().partition == number) {
        return;
    }
    open_part({number, {}});
}

/// Opens the file system when it is not the open one.
void ExploreFilesPage::open_volume(int number) {
    if (browser_ && browser_->info().volume == number) {
        return;
    }
    open_part({{}, number});
}

/// Opens the drive or the image of the last open job again, with the same password.
void ExploreFilesPage::open_part(BrowsePart part) {
    if (!job_drive_.empty()) {
        open_disc_path(std::string(job_drive_), part);
    } else if (!job_image_.empty()) {
        open_path(std::filesystem::path(job_image_), password_, part);
    }
}

/// Shows the partitions of the open disk: the number, the type, the file system, the name and the size. A partition
/// that Dub cannot read yet says so.
void ExploreFilesPage::update_partitions() {
    if (browser_) {
        partitions_ = browser_->info().partitions;
    } else if (!part_.chosen()) {
        partitions_.clear();
    }
    std::vector<std::string> options;
    usize selected = 0;
    for (usize i = 0; i < partitions_.size(); ++i) {
        const auto& p = partitions_[i];
        std::string text = std::to_string(p.number) + " · " + p.type;
        if (!p.file_system.empty()) {
            text += " · " + p.file_system;
        }
        if (!p.name.empty()) {
            text += " · " + p.name;
        }
        text += " · " + format_size(p.bytes);
        if (!p.readable) {
            text += " (Dub cannot read it)";
        }
        options.push_back(std::move(text));
        if (browser_ && p.number == browser_->info().partition) {
            selected = i;
        }
    }
    partition_list_->set_options(std::move(options));
    if (!partitions_.empty()) {
        partition_list_->set_selected(selected);
    }
    partition_row_->set_visible(!partitions_.empty());
}

/// Shows the file systems of the open disc. When the selected one does not open, the list stays, so that the user can
/// select another one.
void ExploreFilesPage::update_volumes() {
    if (browser_) {
        volumes_ = browser_->info().volumes;
    } else if (!part_.chosen()) {
        volumes_.clear();
    }
    const int open = browser_ ? browser_->info().volume : part_.volume.value_or(0);
    std::vector<std::string> options;
    usize selected = 0;
    for (usize i = 0; i < volumes_.size(); ++i) {
        options.push_back(std::to_string(volumes_[i].number) + " · " + fs_jobs::describe_volume(volumes_[i]));
        if (volumes_[i].number == open) {
            selected = i;
        }
    }
    volume_list_->set_options(std::move(options));
    if (!volumes_.empty()) {
        volume_list_->set_selected(selected);
    }
    volume_row_->set_visible(volumes_.size() > 1);
}

/// Opens the image of the field with the password.
void ExploreFilesPage::unlock(const std::string& password) {
    if (!image_field_->text().empty() && !password.empty()) {
        open_path(path_from_utf8(image_field_->text()), password, {});
    }
}

/// Reads the keys and opens the image or the disc again. The keys stay in the memory of the page only.
void ExploreFilesPage::use_key_file(const std::filesystem::path& file) {
    if (busy()) {
        return;
    }
    auto keys = fs::read_disc_keys(file);
    if (!keys.ok()) {
        show_notice(ui::NoticeKind::error, "The key file could not be read", keys.error().message);
        return;
    }
    keys_ = std::move(keys).value();
    open_part(part_);
}

/// Closes the image and shows the password row.
void ExploreFilesPage::ask_password(const std::filesystem::path& image, bool wrong) {
    apply_open(image, {}, fail(ErrorCode::invalid_argument, "The image is encrypted"));
    image_field_->set_text(path_to_utf8(image));
    password_field_->set_text("");
    password_row_->set_visible(true);
    root_.set_focus(password_field_);
    show_notice(ui::NoticeKind::warning, wrong ? "The password is wrong" : "This image is encrypted",
                "Type the password of the image, then select Unlock.");
}

/// Forgets the files that held the image on the screen, then opens the disc.
void ExploreFilesPage::open_disc(const std::string& drive) {
    if (busy()) {
        return;
    }
    clear_nesting();
    open_disc_path(drive, {});
}

/// Opens the disc or the USB drive on the worker thread, as open_path() does for an image.
void ExploreFilesPage::open_disc_path(const std::string& drive, BrowsePart part) {
    if (busy()) {
        return;
    }
    const bool usb = removable_device(drive);
    part_ = part;
    job_image_.clear();
    job_drive_ = drive;
    password_.clear();
    browser_.reset();
    entries_.clear();
    update_rows();
    set_state(State::opening);
    if (usb) {
        show_notice(ui::NoticeKind::info, "Reading the drive", "The partition table and the file system");
    } else {
        show_notice(ui::NoticeKind::info, "Reading the disc", "The table of contents and the file system");
    }
    run_worker([this, drive, usb, part, keys = keys_] {
        auto options = part.options();
        options.keys = keys;
        auto browser = std::make_shared<Result<std::unique_ptr<ImageBrowser>>>(
            usb ? source_.browse_usb(drive, options) : source_.browse_disc(drive, options));
        post_([this, drive, browser] { apply_open({}, drive, std::move(*browser)); });
    });
}

/// Fills the drive list from the source: the CD, DVD and BD drives, then the USB drives and memory cards.
void ExploreFilesPage::refresh_drives() {
    drives_.clear();
    for (auto& drive : source_.drives()) {
        drives_.push_back({drive, drive, false});
    }
    for (const auto& usb : source_.usb_drives()) {
        drives_.push_back({usb.device, describe_removable_drive(usb), true});
    }
    std::vector<std::string> labels;
    labels.reserve(drives_.size());
    for (const auto& d : drives_) {
        labels.push_back(d.label);
    }
    drive_list_->set_options(labels.empty() ? std::vector<std::string>{"No drive"} : std::move(labels));
    set_state(state_);
}

/// Gives the device of the list, or an empty text when the list has no drive.
std::string ExploreFilesPage::selected_drive() const {
    const auto i = drive_list_->selected();
    return i < drives_.size() ? drives_[i].device : std::string{};
}

/// Looks for the device in the drive list.
bool ExploreFilesPage::removable_device(const std::string& device) const {
    return std::any_of(drives_.begin(), drives_.end(),
                       [&](const DriveChoice& d) { return d.removable && d.device == device; });
}

/// Gives the file name of the image, or the label (else the drive) of the disc.
std::string ExploreFilesPage::source_name() const {
    if (!image_.empty()) {
        return path_to_utf8(image_.filename());
    }
    if (browser_ && !browser_->info().label.empty()) {
        return browser_->info().label;
    }
    return drive_;
}

/// Keeps the browser, suggests a destination next to the image (or in the output folder for a disc) and shows the
/// root folder.
void ExploreFilesPage::apply_open(std::filesystem::path image, std::string drive,
                                  Result<std::unique_ptr<ImageBrowser>> browser) {
    report_.reset();
    recovering_ = false;
    recovered_.clear();
    files_button_->set_visible(false);
    close_preview();
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    const bool disc = image.empty();
    keys_row_->set_visible(browser.ok() && browser.value()->info().needs_keys);
    if (!browser.ok()) {
        password_row_->set_visible(false);
        image_.clear();
        drive_.clear();
        facts_->set_text("No image is open.");
        update_partitions();
        update_volumes();
        set_state(State::empty);
        const auto code = browser.error().code;
        const bool usb = disc && removable_device(drive);
        const char* title =
            usb                              ? (code == ErrorCode::not_found     ? "The drive has no such partition"
                                                : code == ErrorCode::unsupported ? "Dub cannot read the file system of this drive"
                                                                                 : "The drive could not be read")
            : code == ErrorCode::not_found   ? (disc ? "The disc has no data track" : "The image has no data track")
            : code == ErrorCode::unsupported ? (disc ? "Dub cannot read the file system of this disc"
                                                     : "Dub cannot read the file system of this image")
                                             : (disc ? "The disc could not be read" : "The image could not be opened");
        show_notice(ui::NoticeKind::error, title, browser.error().message);
        return;
    }
    password_row_->set_visible(false);
    image_ = std::move(image);
    drive_ = std::move(drive);
    browser_ = std::move(browser).value();
    facts_->set_text(describe_browse(browser_->info()));
    update_partitions();
    update_volumes();
    auto destination =
        disc ? settings_.output_dir / safe_file_name(source_name()) : image_.parent_path() / image_.stem();
    if (const int partition = browser_->info().partition; partition != 0) {
        // Each partition gets its own folder, so the files of two partitions do not mix.
        destination += path_from_utf8(" partition " + std::to_string(partition));
    }
    if (part_.volume) {
        // The names of two file systems of a disc are different, so each selected one gets its own folder.
        destination += path_from_utf8(" " + safe_file_name(to_string(browser_->info().file_system)) + " " +
                                      std::to_string(browser_->info().volume));
    }
    if (next_destination_) {
        destination = *next_destination_;
        next_destination_.reset();
    }
    destination_field_->set_text(path_to_utf8(destination));
    if (!parents_.empty()) {
        const auto& outer = parents_.back();
        const std::string name = outer.image.empty() ? outer.drive : path_to_utf8(outer.image.filename());
        facts_->set_text(describe_browse(browser_->info()) + " · inside " + name);
        back_button_->set_tooltip("Close this file and show " + name + " again");
    }
    back_button_->set_visible(!parents_.empty());
    if (browser_->info().needs_password) {
        password_field_->set_text("");
        password_row_->set_visible(true);
        show_notice(ui::NoticeKind::warning, "Some files of this archive are encrypted",
                    "The list shows all files. Type the password, then select Unlock to extract the encrypted files.");
    } else if (browser_->info().needs_keys) {
        show_notice(ui::NoticeKind::warning,
                    keys_.empty() ? "This game disc is encrypted" : "Your keys do not open this game disc",
                    missing_keys_text(browser_->info().console.system));
    } else if (notice_after_open_) {
        show_notice(notice_after_open_->kind, notice_after_open_->title, notice_after_open_->detail);
    } else {
        show_notice(ui::NoticeKind::info, "", "");
    }
    notice_after_open_.reset();
    set_state(State::ready);
    const std::string folder = restore_folder_.empty() ? std::string("/") : restore_folder_;
    restore_folder_.clear();
    open_folder(folder);
    if (state_ == State::ready && folder_ != folder) {
        open_folder("/");
    }
}

/// Lists the folder and shows its entries, folders first.
void ExploreFilesPage::open_folder(const std::string& path) {
    if (state_ != State::ready || !browser_) {
        return;
    }
    auto items = browser_->list(path);
    if (!items.ok()) {
        show_notice(ui::NoticeKind::error, "The folder could not be read", items.error().message);
        return;
    }
    folder_ = path.empty() ? std::string("/") : path;
    entries_ = std::move(items).value();
    recovering_ = false;
    files_button_->set_visible(false);
    path_label_->set_text(folder_);
    update_rows();
    set_state(state_);
}

/// Cuts the last part of the path.
void ExploreFilesPage::go_up() {
    if (folder_ == "/") {
        return;
    }
    const auto cut = folder_.find_last_of('/');
    open_folder(cut == 0 || cut == std::string::npos ? std::string("/") : folder_.substr(0, cut));
}

/// Opens a folder row, or an archive or image row.
void ExploreFilesPage::activate_row(usize row) {
    if (recovering_ || row >= entries_.size()) {
        return;
    }
    const auto& entry = entries_[row];
    const auto path = child_path(folder_, entry.name);
    if (entry.folder) {
        open_folder(path);
    } else if (entry.link.empty() &&
               (is_archive_file(path_from_utf8(entry.name)) || is_disc_image_file(path_from_utf8(entry.name)))) {
        open_inner(path);
    }
}

/// Extracts the file into a new folder below the temporary folder of the page, then opens it on the same worker. A
/// file that does not open leaves the image on the screen as it was.
void ExploreFilesPage::open_inner(const std::string& path) {
    if (state_ != State::ready || !browser_) {
        return;
    }
    if (nested_root_.empty()) {
        std::random_device random;
        nested_root_ = std::filesystem::temp_directory_path() / ("dub-explore-" + std::to_string(random()));
    }
    const auto folder = nested_root_ / std::to_string(parents_.size() + 1);
    const auto cut = path.find_last_of('/');
    const auto file = folder / path_from_utf8(safe_file_name(path.substr(cut + 1)));
    set_state(State::opening);
    show_notice(ui::NoticeKind::info, "Opening " + path.substr(cut + 1), "Dub copies the file out, then opens it");
    auto* browser = browser_.get();
    run_worker([this, browser, path, folder, file, keys = keys_] {
        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);
        auto copied = browser->extract(path, folder, {}, &cancel_);
        Result<std::unique_ptr<ImageBrowser>> opened = fail(ErrorCode::io, "The file could not be copied out");
        BrowseOptions options;
        options.keys = keys;
        if (!copied.ok()) {
            opened = copied.error();
        } else if (!copied.value().failed.empty()) {
            opened = fail(ErrorCode::io, copied.value().failed.front());
        } else {
            opened = open_image_browser(file, options);
        }
        const bool locked = !opened.ok() && opened.error().code == ErrorCode::invalid_argument &&
                            (fs::image_needs_password(file) || fs::looks_like_archive(file));
        auto result = std::make_shared<Result<std::unique_ptr<ImageBrowser>>>(std::move(opened));
        post_([this, folder, file, result, locked] {
            if (!result->ok() && !locked) {
                std::error_code ec;
                std::filesystem::remove_all(folder, ec);
                set_state(State::ready);
                show_notice(ui::NoticeKind::error, "The file could not be opened", result->error().message);
                return;
            }
            parents_.push_back({image_, drive_, password_, part_, folder_, destination()});
            next_destination_ = destination() / file.stem();
            part_ = {};
            job_image_ = file;
            job_drive_.clear();
            if (locked) {
                ask_password(file, false);
                back_button_->set_visible(true);
                set_state(state_);
                return;
            }
            password_.clear();
            apply_open(file, {}, std::move(*result));
        });
    });
}

/// Closes the file on the screen, removes its temporary folder and opens the file or disc that held it.
void ExploreFilesPage::go_back() {
    if (parents_.empty() || busy()) {
        return;
    }
    Level outer = std::move(parents_.back());
    parents_.pop_back();
    browser_.reset();
    std::error_code ignored;
    std::filesystem::remove_all(nested_root_ / std::to_string(parents_.size() + 1), ignored);
    restore_folder_ = outer.folder;
    next_destination_ = outer.destination;
    if (outer.image.empty()) {
        open_disc_path(outer.drive, outer.part);
    } else {
        open_path(outer.image, outer.password, outer.part);
    }
}

/// Selects the rows in the table.
void ExploreFilesPage::select_rows(const std::vector<usize>& rows) {
    table_->rows_changed(root_.context());
    bool first = true;
    for (const usize row : rows) {
        if (row >= entries_.size()) {
            continue;
        }
        if (first) {
            table_->select(root_.context(), row);
            first = false;
        } else {
            table_->preselect(row);
        }
    }
}

/// Puts the folder in the field.
void ExploreFilesPage::set_destination(const std::filesystem::path& folder) {
    destination_field_->set_text(path_to_utf8(folder));
    set_state(state_);
}

/// Gives the folder of the field.
std::filesystem::path ExploreFilesPage::destination() const {
    return path_from_utf8(destination_field_->text());
}

/// Gives the facts of the open file system.
std::optional<BrowseInfo> ExploreFilesPage::info() const {
    if (!browser_) {
        return std::nullopt;
    }
    return browser_->info();
}

/// Extracts the selected entries, or the current folder.
void ExploreFilesPage::start_extract_selected() {
    if (recovering_) {
        std::vector<usize> indexes;
        for (const usize row : table_->selected_rows()) {
            if (row < recovered_.size()) {
                indexes.push_back(row);
            }
        }
        if (!indexes.empty()) {
            start_extract_recovered(std::move(indexes));
        }
        return;
    }
    std::vector<std::string> paths;
    for (const usize row : table_->selected_rows()) {
        if (row < entries_.size()) {
            paths.push_back(child_path(folder_, entries_[row].name));
        }
    }
    if (paths.empty()) {
        paths.push_back(folder_);
    }
    start_extract(std::move(paths));
}

/// Extracts the root folder: all files.
void ExploreFilesPage::start_extract_all() {
    if (recovering_) {
        std::vector<usize> indexes(recovered_.size());
        for (usize i = 0; i < indexes.size(); ++i) {
            indexes[i] = i;
        }
        start_extract_recovered(std::move(indexes));
        return;
    }
    start_extract({"/"});
}

/// Runs the extract of each path on the worker thread, with the progress in the page and in the Jobs rail.
void ExploreFilesPage::start_extract(std::vector<std::string> paths) {
    if (state_ != State::ready || !browser_ || destination_field_->text().empty()) {
        return;
    }
    const auto to = destination();
    report_.reset();
    set_state(State::extracting);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Extracting");
    const std::string job = "Extract · " + source_name();
    shell_.show_job(job, "Starting", 0.0f);
    auto* browser = browser_.get();
    run_worker([this, browser, paths = std::move(paths), to, job] {
        ExtractReport total;
        Result<ExtractReport> result = total;
        for (const auto& path : paths) {
            auto progress = [this, job](u64 done, u64 all, const std::string&) {
                const f64 fraction = all == 0 ? 1.0 : static_cast<f64>(done) / static_cast<f64>(all);
                post_([this, job, fraction] {
                    if (state_ != State::extracting) {
                        return;
                    }
                    progress_->set_progress(static_cast<f32>(fraction));
                    progress_text_->set_text("Extracting " + std::to_string(static_cast<int>(fraction * 100.0)) + "%");
                    shell_.show_job(job, "Extracting", static_cast<f32>(fraction));
                    root_.context().invalidate();
                });
            };
            auto one = browser->extract(path, to, progress, &cancel_);
            if (!one.ok()) {
                result = one.error();
                break;
            }
            total.files += one.value().files;
            total.folders += one.value().folders;
            total.links += one.value().links;
            total.bytes += one.value().bytes;
            total.failed.insert(total.failed.end(), one.value().failed.begin(), one.value().failed.end());
            result = total;
        }
        post_([this, result = std::move(result)]() mutable { apply_report(std::move(result)); });
    });
}

/// Shows what the extract wrote, the files that it could not read, or the error.
void ExploreFilesPage::apply_report(Result<ExtractReport> report) {
    clear_job();
    set_state(State::ready);
    if (!report.ok()) {
        progress_text_->set_text("");
        const bool cancelled = report.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The extract was stopped" : "The extract failed", report.error().message);
        return;
    }
    report_ = std::move(report).value();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    std::string detail = std::to_string(report_->files) + (report_->files == 1 ? " file, " : " files, ") +
                         format_size(report_->bytes) + " in " + path_to_utf8(destination());
    if (report_->links != 0) {
        detail += ". Symbolic links: " + std::to_string(report_->links) + ", as text files";
    }
    if (!report_->failed.empty()) {
        std::string failed;
        for (usize i = 0; i < report_->failed.size() && i < 5; ++i) {
            failed += (i == 0 ? "" : "; ") + report_->failed[i];
        }
        if (report_->failed.size() > 5) {
            failed += "; and " + std::to_string(report_->failed.size() - 5) + " more";
        }
        show_notice(ui::NoticeKind::warning, std::to_string(report_->failed.size()) + " entries could not be read",
                    detail + ". " + failed);
        return;
    }
    show_notice(ui::NoticeKind::success, "Extracted", detail);
}

/// Runs the scans on the worker thread with the progress line in the Jobs rail.
void ExploreFilesPage::start_recover_scan(bool lost) {
    if (state_ != State::ready || !browser_) {
        return;
    }
    set_state(State::scanning);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Searching");
    const std::string job = "Find deleted files · " + source_name();
    shell_.show_job(job, "Searching", 0.0f);
    auto* browser = browser_.get();
    run_worker([this, browser, lost] {
        RecoverScan scan;
        scan.lost = lost;
        auto result = browser->find_recoverable(scan, &cancel_);
        post_([this, result = std::move(result)]() mutable { apply_recover(std::move(result)); });
    });
}

/// Shows the recovered files in the table, or the error.
void ExploreFilesPage::apply_recover(Result<RecoverReport> report) {
    clear_job();
    set_state(State::ready);
    progress_->set_progress(report.ok() ? 1.0f : 0.0f);
    progress_text_->set_text("");
    if (!report.ok()) {
        const bool cancelled = report.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The search was stopped" : "The search failed", report.error().message);
        return;
    }
    recovered_ = std::move(report.value().entries);
    recovering_ = true;
    files_button_->set_visible(true);
    path_label_->set_text("Deleted and hidden files");
    update_rows();
    set_state(State::ready);
    std::string detail;
    for (const auto& why : report.value().skipped) {
        detail += (detail.empty() ? "" : ". ") + why;
    }
    if (recovered_.empty()) {
        show_notice(ui::NoticeKind::info, "No deleted files were found", detail);
        return;
    }
    const std::string count = std::to_string(recovered_.size()) + (recovered_.size() == 1 ? " file" : " files");
    show_notice(ui::NoticeKind::success, count + " can be recovered",
                "Select files, then Extract selected. A low confidence means that other data can be in the file" +
                    (detail.empty() ? std::string() : ". " + detail));
}

/// Shows the folder that was on the screen before the scan.
void ExploreFilesPage::show_files() {
    if (!recovering_) {
        return;
    }
    show_notice(ui::NoticeKind::info, "", "");
    open_folder(folder_);
}

/// Runs extract_recovered() on the worker thread, with the progress in the page and in the Jobs rail.
void ExploreFilesPage::start_extract_recovered(std::vector<usize> indexes) {
    if (state_ != State::ready || !browser_ || destination_field_->text().empty()) {
        return;
    }
    const auto to = destination();
    report_.reset();
    set_state(State::extracting);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Extracting");
    const std::string job = "Recover · " + source_name();
    shell_.show_job(job, "Starting", 0.0f);
    auto* browser = browser_.get();
    run_worker([this, browser, indexes = std::move(indexes), to, job] {
        auto progress = [this, job](u64 done, u64 all, const std::string&) {
            const f64 fraction = all == 0 ? 1.0 : static_cast<f64>(done) / static_cast<f64>(all);
            post_([this, job, fraction] {
                if (state_ != State::extracting) {
                    return;
                }
                progress_->set_progress(static_cast<f32>(fraction));
                progress_text_->set_text("Extracting " + std::to_string(static_cast<int>(fraction * 100.0)) + "%");
                shell_.show_job(job, "Extracting", static_cast<f32>(fraction));
                root_.context().invalidate();
            });
        };
        auto result = browser->extract_recovered(indexes, to, progress, &cancel_);
        post_([this, result = std::move(result)]() mutable { apply_report(std::move(result)); });
    });
}

/// Previews the first selected row.
void ExploreFilesPage::preview_selected() {
    const auto rows = table_->selected_rows();
    if (!rows.empty()) {
        start_preview(rows.front());
    }
}

/// Reads the file on the worker thread, then decodes its picture or opens its audio there too.
void ExploreFilesPage::start_preview(usize row) {
    if (state_ != State::ready || !browser_) {
        return;
    }
    std::string name;
    u64 size = 0;
    PreviewReader read;
    auto* browser = browser_.get();
    if (recovering_) {
        if (row >= recovered_.size() || recovered_[row].folder) {
            return;
        }
        name = recovered_[row].path;
        size = recovered_[row].size;
        /// Reads the recovered file.
        read = [browser, row](u64 offset, std::span<u8> out) { return browser->read_recovered(row, offset, out); };
    } else {
        if (row >= entries_.size() || entries_[row].folder) {
            return;
        }
        name = child_path(folder_, entries_[row].name);
        size = entries_[row].size;
        /// Reads the file of the folder.
        read = [browser, name](u64 offset, std::span<u8> out) { return browser->read(name, offset, out); };
    }
    const std::string path = recovering_ ? std::string() : name;
    stop_preview();
    set_state(State::previewing);
    progress_text_->set_text("Reading");
    run_worker([this, name, path, size, read = std::move(read)] {
        auto result = std::make_shared<PreviewResult>();
        result->name = name;
        result->path = path;
        result->data = read_preview(name, size, read);
        if (result->data.ok()) {
            auto& data = result->data.value();
            if (data.kind == PreviewKind::picture) {
                auto image = ui::decode_image(std::as_bytes(std::span<const u8>(data.bytes)));
                if (image.ok()) {
                    result->image = std::move(image).value();
                } else {
                    result->problem = "The picture cannot be shown: " + image.error().message;
                }
            } else if (data.kind == PreviewKind::presets) {
                auto presets = preview_presets(data.bytes);
                if (presets.ok()) {
                    result->presets = std::move(presets).value();
                    // The play button plays the first sample of a sample dump.
                    if (!result->presets->first_sample_wav.empty()) {
                        auto wav =
                            std::make_shared<const std::vector<u8>>(std::move(result->presets->first_sample_wav));
                        auto reader = audio::open_memory_reader(wav, "sample.wav", kPreviewRate, 2);
                        if (reader.ok()) {
                            result->reader = std::move(reader).value();
                        }
                    }
                } else {
                    result->problem = "The presets cannot be listed: " + presets.error().message;
                }
            } else if (data.kind == PreviewKind::bank) {
                auto bank = preview_bank(data.bytes);
                if (bank.ok()) {
                    result->bank = std::move(bank).value();
                    // The play button plays the first sample of the bank.
                    if (!result->bank->first_sample_wav.empty()) {
                        auto wav = std::make_shared<const std::vector<u8>>(std::move(result->bank->first_sample_wav));
                        auto reader = audio::open_memory_reader(wav, "sample.wav", kPreviewRate, 2);
                        if (reader.ok()) {
                            result->reader = std::move(reader).value();
                        }
                    }
                } else {
                    result->problem = "The bank cannot be listed: " + bank.error().message;
                }
            } else if (data.kind == PreviewKind::audio) {
                auto bytes = std::make_shared<const std::vector<u8>>(data.bytes);
                auto reader = audio::open_memory_reader(bytes, name, kPreviewRate, 2);
                if (reader.ok()) {
                    result->reader = std::move(reader).value();
                } else {
                    result->problem = "The audio cannot be played: " + reader.error().message;
                }
            }
        }
        post_([this, result] { apply_preview(result); });
    });
}

/// Shows the picture, the play buttons, the text or the bytes.
void ExploreFilesPage::apply_preview(std::shared_ptr<PreviewResult> result) {
    set_state(State::ready);
    progress_text_->set_text("");
    if (!result->data.ok()) {
        show_notice(ui::NoticeKind::error, "The file could not be read", result->data.error().message);
        return;
    }
    preview_ = std::move(result->data).value();
    preview_path_ = result->path;
    const auto slash = result->name.rfind('/');
    preview_title_->set_text(slash == std::string::npos ? result->name : result->name.substr(slash + 1));
    PreviewKind shown = preview_->kind;
    if (!result->problem.empty()) {
        shown = PreviewKind::bytes;
        show_notice(ui::NoticeKind::warning, "The preview shows the bytes", result->problem);
    }
    std::string facts = std::string(to_string(shown)) + " · " + format_size(preview_->size);
    preview_image_->clear_image();
    preview_image_->set_visible(shown == PreviewKind::picture);
    play_row_->set_visible(shown == PreviewKind::audio ||
                           ((shown == PreviewKind::bank || shown == PreviewKind::presets) && result->reader));
    save_samples_button_->set_visible(shown == PreviewKind::bank && !preview_path_.empty());
    preview_text_->set_visible(shown == PreviewKind::text || shown == PreviewKind::bytes ||
                               shown == PreviewKind::presets || shown == PreviewKind::bank);
    if (shown == PreviewKind::picture && result->image) {
        facts += " · " + std::to_string(result->image->width) + " × " + std::to_string(result->image->height);
        preview_image_->set_image(std::move(*result->image));
    } else if ((shown == PreviewKind::audio || shown == PreviewKind::bank || shown == PreviewKind::presets) &&
               result->reader) {
        if (shown == PreviewKind::bank && result->bank) {
            facts += " · " + std::to_string(result->bank->presets) + " presets · " +
                     std::to_string(result->bank->samples) + " samples · plays " + result->bank->first_sample_name;
            preview_text_->set_text(result->bank->text);
        }
        if (shown == PreviewKind::presets && result->presets) {
            facts += " · " + result->presets->product + " · " + std::to_string(result->presets->count) + " " +
                     result->presets->unit + " · plays " + result->presets->first_sample_name;
            preview_text_->set_text(result->presets->text);
        }
        if (!player_) {
            audio::PlayerConfig config;
            config.sample_rate = kPreviewRate;
            config.channels = 2;
            player_ = std::make_unique<audio::Player>(config);
        }
        if (const auto frames = result->reader->length(); frames) {
            facts += " · " + format_duration(static_cast<s64>(*frames) * 1000 / kPreviewRate);
        }
        if (auto loaded = player_->load(std::move(result->reader)); !loaded.ok()) {
            show_notice(ui::NoticeKind::error, "The audio cannot be played", loaded.error().message);
        }
    } else if (shown == PreviewKind::text) {
        preview_text_->set_text(preview_text(preview_->bytes));
    } else if (shown == PreviewKind::presets && result->presets) {
        facts += " · " + result->presets->product + " · " + std::to_string(result->presets->count) + " " +
                 result->presets->unit;
        if (result->presets->bad_checksums > 0) {
            facts += " · " + std::to_string(result->presets->bad_checksums) + " bad";
        }
        preview_text_->set_text(result->presets->text);
    } else if (shown == PreviewKind::bank && result->bank) {
        facts += " · " + std::to_string(result->bank->presets) + " presets · " + std::to_string(result->bank->samples) +
                 " samples";
        preview_text_->set_text(result->bank->text);
    } else {
        std::string dump;
        for (const auto& line : hex_dump(preview_->bytes)) {
            dump += line + "\n";
        }
        preview_text_->set_text(std::move(dump));
    }
    if (preview_->truncated) {
        facts += shown == PreviewKind::text || shown == PreviewKind::bytes ? " · the start of the file" : "";
    }
    preview_facts_->set_text(facts);
    preview_pane_->set_visible(true);
    relayout();
}

/// Opens the audio device when it is not open, then plays the preview from its start.
void ExploreFilesPage::play_preview() {
    if (!player_ || !preview_ || !play_row_->visible()) {
        return;
    }
    if (!output_) {
        audio::OutputConfig config;
        config.backend = audio_backend_;
        config.sample_rate = kPreviewRate;
        config.channels = 2;
        config.latency = audio::Latency::safe;
        auto opened = audio::AudioOutput::open(config, *player_);
        if (!opened.ok()) {
            show_notice(ui::NoticeKind::error, "No audio device", opened.error().message);
            return;
        }
        output_ = std::move(opened).value();
        if (auto started = output_->start(); !started.ok()) {
            output_.reset();
            show_notice(ui::NoticeKind::error, "The audio device does not start", started.error().message);
            return;
        }
    }
    player_->seek(0);
    player_->play();
}

/// Pauses the player.
void ExploreFilesPage::stop_preview() {
    if (player_) {
        player_->pause();
    }
}

/// Hides the pane, stops the audio and forgets the file.
void ExploreFilesPage::close_preview() {
    stop_preview();
    if (player_) {
        player_->unload();
    }
    preview_.reset();
    preview_path_.clear();
    preview_image_->clear_image();
    preview_text_->set_text("");
    preview_pane_->set_visible(false);
    relayout();
}

/// Collects and writes the list on the worker thread, then shows the count or the error.
void ExploreFilesPage::start_save_list(const std::filesystem::path& file) {
    if (state_ != State::ready || !browser_ || recovering_) {
        return;
    }
    set_state(State::extracting);
    progress_text_->set_text("Listing the files");
    show_notice(ui::NoticeKind::info, "Writing the list of " + folder_, path_to_utf8(file));
    auto* browser = browser_.get();
    run_worker([this, browser, file, folder = folder_, title = source_name()] {
        auto saved = save_file_list(*browser, folder, title, file, true, &cancel_);
        auto result = std::make_shared<Result<std::vector<FileListEntry>>>(std::move(saved));
        post_([this, result, file] {
            set_state(State::ready);
            progress_text_->set_text("");
            if (!result->ok()) {
                show_notice(ui::NoticeKind::error, "The list could not be written", result->error().message);
                return;
            }
            list_count_ = result->value().size();
            show_notice(ui::NoticeKind::success, "Wrote the list of " + std::to_string(*list_count_) + " entries",
                        path_to_utf8(file));
        });
    });
}

/// Shows the save dialog for a text, HTML or XML file, then writes the list.
void ExploreFilesPage::choose_list_file() {
    if (state_ != State::ready || !browser_) {
        return;
    }
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Save the list of files";
    options.filters = {{"Text", {"*.txt"}}, {"HTML", {"*.htm", "*.html"}}, {"XML", {"*.xml"}}};
    options.folder = destination_field_->text().empty() ? settings_.output_dir : destination();
    options.file_name = safe_file_name(source_name()) + ".txt";
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        auto file = result.paths.front();
        if (!file_list_format(file)) {
            file += ".txt";
        }
        start_save_list(file);
    });
}

/// Tells if the pane shows a bank of a file of the folders.
bool ExploreFilesPage::can_save_samples() const noexcept {
    return preview_ && preview_->kind == PreviewKind::bank && !preview_path_.empty() && save_samples_button_->visible();
}

/// Copies the bank out on the worker thread and writes its samples to a folder of the destination.
void ExploreFilesPage::start_save_samples() {
    if (state_ != State::ready || !browser_ || !can_save_samples()) {
        return;
    }
    if (destination_field_->text().empty()) {
        show_notice(ui::NoticeKind::error, "Choose a destination folder", "The WAV files go into a folder there");
        return;
    }
    const std::string path = preview_path_;
    const std::string name = path.substr(path.find_last_of('/') + 1);
    const auto folder = destination() / path_from_utf8(safe_file_name(path_to_utf8(path_from_utf8(name).stem())));
    std::random_device random;
    const auto work = std::filesystem::temp_directory_path() / ("dub-samples-" + std::to_string(random()));
    stop_preview();
    set_state(State::extracting);
    progress_text_->set_text("Saving samples");
    show_notice(ui::NoticeKind::info, "Saving the samples of " + name,
                "Dub copies the file out, then writes WAV files");
    auto* browser = browser_.get();
    run_worker([this, browser, path, work, folder] {
        auto report = copy_and_save_samples(*browser, path, work, folder, &cancel_);
        std::error_code ignored;
        std::filesystem::remove_all(work, ignored);
        auto result = std::make_shared<Result<EmuSampleReport>>(std::move(report));
        post_([this, result, folder] { apply_samples(std::move(*result), folder); });
    });
}

/// Shows how many samples were written, and the sample files that were missing.
void ExploreFilesPage::apply_samples(Result<EmuSampleReport> report, const std::filesystem::path& folder) {
    set_state(State::ready);
    progress_text_->set_text("");
    if (!report.ok()) {
        show_notice(ui::NoticeKind::error, "The samples could not be saved", report.error().message);
        return;
    }
    samples_ = std::move(report).value();
    const std::string written = std::to_string(samples_->written.size()) + " WAV files in " + path_to_utf8(folder);
    if (!samples_->missing.empty()) {
        show_notice(ui::NoticeKind::warning,
                    std::to_string(samples_->missing.size()) + " sample files are not in the SamplePool folder",
                    "Saved " + written);
        return;
    }
    show_notice(ui::NoticeKind::success, "Saved the samples", written);
}

/// Gives the text of the text area of the pane.
std::string ExploreFilesPage::preview_view_text() const {
    return preview_text_->visible() ? preview_text_->text() : std::string();
}

/// Tells if the image view of the pane is on the screen and has a picture.
bool ExploreFilesPage::preview_shows_picture() const noexcept {
    return preview_pane_->visible() && preview_image_->visible() && preview_image_->image() != nullptr;
}

/// Needs forensic mode off, and a volume that the browser can erase, opened from the drive or the image file itself
/// (not from a file of another image).
bool ExploreFilesPage::can_secure_erase() const {
    return !source_.forensic_mode() && browser_ != nullptr && parents_.empty() && browser_->can_erase() &&
           (!image_.empty() || removable_device(drive_));
}

/// The same volumes as the secure erase, while the table shows a folder (not the files of a scan).
bool ExploreFilesPage::can_change_files() const {
    return !recovering_ && can_secure_erase() && browser_->can_write();
}

/// Gives a submenu of the secure modes for the selection (deleted files after a scan) and one for the free space.
std::vector<ui::MenuItem> ExploreFilesPage::secure_erase_menu_items() {
    const bool ready = state_ == State::ready && can_secure_erase();
    const bool selected = ready && !table_->selected_rows().empty();
    std::vector<ui::MenuItem> items;
    ui::MenuItem files(
        recovering_ ? "Selected deleted files" : "Selected files and folders",
        erase_mode_items(false, selected, [this](EraseMode m) { confirm_secure_erase(EraseTarget::selected, m); }));
    files.enabled = selected;
    items.push_back(std::move(files));
    ui::MenuItem space("All free space", erase_mode_items(false, ready, [this](EraseMode m) {
                           confirm_secure_erase(EraseTarget::free_space, m);
                       }));
    space.enabled = ready;
    items.push_back(std::move(space));
    return items;
}

/// Says what is written over, what happens to the entries, and the limit of flash memory.
void ExploreFilesPage::confirm_secure_erase(EraseTarget target, EraseMode mode) {
    if (state_ != State::ready || !can_secure_erase()) {
        return;
    }
    const usize count = table_->selected_rows().size();
    const bool ntfs = browser_->info().file_system == BrowseFileSystem::ntfs;
    std::string text;
    if (target == EraseTarget::free_space) {
        text = "Dub writes over all free clusters of " + source_name() + " (" + to_string(mode) +
               "): the data of deleted files there cannot be recovered after this. The files stay. This can take a "
               "long time.";
    } else if (recovering_) {
        text = "Dub writes over the data of " + std::to_string(count) + " deleted " + (count == 1 ? "file" : "files") +
               " (" + to_string(mode) + "). Clusters that other files use now are not touched.";
    } else {
        text = "Dub writes over the data of " + std::to_string(count) +
               (count == 1 ? " file or folder" : " files and folders") + " (" + to_string(mode) +
               "), with all files in the folders" +
               (ntfs ? ". On NTFS the files stay in their folders with the new data; delete them in the system after."
                     : ", then deletes them and their names.") +
               " This cannot be undone.";
    }
    text +=
        " On flash memory (USB drives, memory cards and SSDs), the controller can keep old copies of sectors that no "
        "write reaches.";
    auto dialog = std::make_unique<ui::Dialog>(
        target == EraseTarget::free_space ? "Write over the free space?" : "Securely erase the selection?", 540.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(text, ui::TextRole::body));
    label.set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button(
        "Erase", [this, target, mode] { post_([this, target, mode] { start_secure_erase(target, mode); }); },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Takes the paths or the indexes of the selection, gives the browser to the worker (which closes it before the
/// writes), and opens the drive (DiscSource::open_usb()) or the image file (fs::FileDrive) for writes.
void ExploreFilesPage::start_secure_erase(EraseTarget target, EraseMode mode) {
    if (state_ != State::ready || !can_secure_erase()) {
        return;
    }
    std::vector<std::string> paths;
    std::vector<usize> indexes;
    if (target == EraseTarget::selected) {
        for (const usize row : table_->selected_rows()) {
            if (recovering_ && row < recovered_.size()) {
                indexes.push_back(row);
            } else if (!recovering_ && row < entries_.size()) {
                paths.push_back(child_path(folder_, entries_[row].name));
            }
        }
        if (paths.empty() && indexes.empty()) {
            show_notice(ui::NoticeKind::info, "Nothing is selected", "Select files or folders first");
            return;
        }
    }
    const bool usb = image_.empty();
    const std::string what = target == EraseTarget::free_space ? "Free space written over"
                             : recovering_                     ? "Deleted files written over"
                                                               : "Securely erased";
    erase_.reset();
    restore_folder_ = recovering_ ? std::string("/") : folder_;
    const int partition = browser_->info().partition;
    const std::filesystem::path image = image_;
    const std::string drive = drive_;
    std::shared_ptr<ImageBrowser> browser(std::move(browser_));
    set_state(State::erasing);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Erasing");
    const std::string job = "Secure erase · " + (usb ? drive : path_to_utf8(image.filename()));
    shell_.show_job(job, "Planning", 0.0f);
    auto progress = worker_progress(State::erasing, job, "Erasing");
    run_worker([this, browser, target, mode, paths = std::move(paths), indexes = std::move(indexes), usb, image, drive,
                partition, what, progress]() mutable {
        auto plan = target == EraseTarget::free_space ? browser->plan_free_space_erase()
                    : indexes.empty()                 ? browser->plan_erase(paths)
                                                      : browser->plan_recovered_erase(indexes);
        browser.reset();  // The read handle closes before the drive opens for writes.
        Result<FileEraseReport> result = FileEraseReport{};
        if (!plan.ok()) {
            result = plan.error();
        } else {
            auto opened = open_for_write(usb, image, drive);
            if (!opened.ok()) {
                result = opened.error();
            } else {
                result = write_erase_plan(*opened.value(), plan.value(), mode, progress, &cancel_);
            }
        }
        post_([this, result = std::move(result), usb, image, drive, partition, what]() mutable {
            apply_erase(std::move(result), what);
            reopen_after_write(usb, image, drive, partition);
        });
    });
}

/// Keeps the report, and puts its result or its error in the notice that the next open shows.
void ExploreFilesPage::apply_erase(Result<FileEraseReport> report, const std::string& what) {
    clear_job();
    progress_text_->set_text("");
    if (!report.ok()) {
        const bool cancelled = report.error().code == ErrorCode::conflict;
        notice_after_open_ = NoticeText{
            cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
            cancelled ? "The erase was stopped" : "The erase failed",
            report.error().message +
                (cancelled ? ". The part that was written over cannot be recovered; the files are still there." : "")};
        return;
    }
    erase_ = std::move(report).value();
    progress_->set_progress(1.0f);
    std::string detail = format_size(erase_->overwritten) + " written over";
    if (erase_->files != 0 || erase_->folders != 0) {
        detail += ": " + std::to_string(erase_->files) + (erase_->files == 1 ? " file" : " files");
        if (erase_->folders != 0) {
            detail += ", " + std::to_string(erase_->folders) + (erase_->folders == 1 ? " folder" : " folders");
        }
        detail += erase_->removed ? ", now deleted" : "";
    }
    for (const auto& k : erase_->kept) {
        detail += ". Not erased: " + k;
    }
    notice_after_open_ = NoticeText{ui::NoticeKind::success, what, detail};
}

/// Keeps the report, and puts its result or its error in the notice that the next open shows.
void ExploreFilesPage::apply_change(Result<VolumeChangeReport> report, const std::string& what) {
    clear_job();
    progress_text_->set_text("");
    if (!report.ok()) {
        const bool cancelled = report.error().code == ErrorCode::conflict && cancel_;
        notice_after_open_ =
            NoticeText{cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                       cancelled ? "The copy was stopped" : "The change failed",
                       report.error().message + (cancelled ? ". The files that were copied before stay." : "")};
        return;
    }
    change_ = std::move(report).value();
    progress_->set_progress(1.0f);
    std::string detail;
    if (change_->files != 0 || change_->folders != 0) {
        detail = std::to_string(change_->files) + (change_->files == 1 ? " file" : " files");
        if (change_->folders != 0) {
            detail += ", " + std::to_string(change_->folders) + (change_->folders == 1 ? " folder" : " folders");
        }
        if (change_->bytes != 0) {
            detail += " (" + format_size(change_->bytes) + ")";
        }
        detail += ". ";
    }
    detail += format_size(change_->free_bytes) + " free on the " + change_->file_system + " volume";
    notice_after_open_ = NoticeText{ui::NoticeKind::success, what, detail};
}

/// The states of the worker jobs.
bool ExploreFilesPage::busy() const noexcept {
    return state_ != State::empty && state_ != State::ready;
}

/// A USB drive opens through the source (the demo drives too); an image file opens as a file drive. Forensic mode
/// refuses both.
Result<std::unique_ptr<fs::RawDrive>> ExploreFilesPage::open_for_write(bool usb, const std::filesystem::path& image,
                                                                       const std::string& drive) {
    if (usb) {
        return source_.open_usb(drive, fs::DriveAccess::read_write);
    }
    if (source_.forensic_mode()) {
        return fail(ErrorCode::unsupported, std::string(kForensicRefusal));  // Image files are evidence too.
    }
    auto file = fs::FileDrive::open(image, fs::DriveAccess::read_write);
    if (!file.ok()) {
        return file.error();
    }
    return std::unique_ptr<fs::RawDrive>(std::move(file).value());
}

/// Posts each fraction to the main thread, where it shows only while the job still runs.
std::function<void(f64)> ExploreFilesPage::worker_progress(State state, std::string job, std::string verb) {
    return [this, state, job = std::move(job), verb = std::move(verb)](f64 fraction) {
        /// Shows the fraction on the main thread.
        post_([this, state, job, verb, fraction] {
            if (state_ != state) {
                return;
            }
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text(verb + " " + std::to_string(static_cast<int>(fraction * 100.0)) + "%");
            shell_.show_job(job, verb, static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
}

/// Opens the drive or the image file again, which shows the notice of the write and the folder of restore_folder_.
void ExploreFilesPage::reopen_after_write(bool usb, const std::filesystem::path& image, const std::string& drive,
                                          int partition) {
    set_state(State::ready);
    BrowsePart part;
    if (partition != 0) {
        part.partition = partition;
    }
    if (usb) {
        open_disc_path(drive, part);
    } else {
        open_path(image, password_, part);
    }
}

/// Gives each action, enabled when it fits the selection.
std::vector<ui::MenuItem> ExploreFilesPage::change_menu_items() {
    const bool ready = state_ == State::ready && can_change_files();
    const usize selected = ready ? table_->selected_rows().size() : 0;
    std::vector<ui::MenuItem> items;
    /// Adds one item of the menu.
    const auto add = [&items](std::string label, bool enabled, std::function<void()> action) {
        ui::MenuItem item(std::move(label), std::move(action));
        item.enabled = enabled;
        items.push_back(std::move(item));
    };
    add("Add files...", ready, [this] { choose_files_to_add(false); });
    add("Add a folder...", ready, [this] { choose_files_to_add(true); });
    add("New folder...", ready, [this] { ask_new_folder(); });
    add("Rename...", selected == 1, [this] { ask_rename(); });
    add("Delete", selected != 0, [this] { confirm_delete(); });
    return items;
}

/// The open dialog takes many files; the folder dialog takes one folder.
void ExploreFilesPage::choose_files_to_add(bool folder) {
    if (state_ != State::ready || !can_change_files()) {
        return;
    }
    ui::FileDialogOptions options;
    options.mode = folder ? ui::FileDialogMode::folder : ui::FileDialogMode::open;
    options.multiple = !folder;
    options.title = folder ? "Add a folder to " + folder_ : "Add files to " + folder_;
    options.accept_label = "Add";
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        start_volume_change(volume_add(std::move(result.paths), folder_), "Added");
    });
}

/// Shows a dialog with a name field.
void ExploreFilesPage::ask_new_folder() {
    if (state_ != State::ready || !can_change_files()) {
        return;
    }
    auto dialog = std::make_unique<ui::Dialog>("New folder in " + folder_, 460.0F);
    auto& field = dialog->set_body(std::make_unique<ui::TextField>("New folder", "Name"));
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button(
        "Make",
        [this, &field] {
            VolumeChange change;
            change.kind = VolumeChangeKind::make_folder;
            change.paths = {child_path(folder_, field.text())};
            post_([this, change = std::move(change)]() mutable {
                start_volume_change(std::move(change), "Folder made");
            });
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Shows a dialog with the name of the selected entry.
void ExploreFilesPage::ask_rename() {
    const auto paths = selected_paths();
    if (state_ != State::ready || !can_change_files() || paths.size() != 1) {
        return;
    }
    const std::string path = paths.front();
    const std::string old_name = path.substr(path.rfind('/') + 1);
    auto dialog = std::make_unique<ui::Dialog>("Rename " + old_name, 460.0F);
    auto& field = dialog->set_body(std::make_unique<ui::TextField>(old_name, "New name"));
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button(
        "Rename",
        [this, &field, path] {
            VolumeChange change;
            change.kind = VolumeChangeKind::rename;
            change.paths = {path};
            change.new_name = field.text();
            post_([this, change = std::move(change)]() mutable { start_volume_change(std::move(change), "Renamed"); });
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Says how many entries go, that folders go with their contents, and that a normal delete leaves the data.
void ExploreFilesPage::confirm_delete() {
    auto paths = selected_paths();
    if (state_ != State::ready || !can_change_files() || paths.empty()) {
        return;
    }
    const usize count = paths.size();
    const std::string text =
        "Dub deletes " + std::to_string(count) + (count == 1 ? " file or folder" : " files and folders") + " from " +
        source_name() +
        ", with all files in the folders. This cannot be undone. The data stays in the free space until other files "
        "use it: use Secure erase to write over it.";
    auto dialog = std::make_unique<ui::Dialog>("Delete the selection?", 520.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(text, ui::TextRole::body));
    label.set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button(
        "Delete",
        [this, paths = std::move(paths)] {
            VolumeChange change;
            change.kind = VolumeChangeKind::remove;
            change.paths = paths;
            post_([this, change = std::move(change)]() mutable { start_volume_change(std::move(change), "Deleted"); });
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// The paths of the selected rows, in the order of the rows.
std::vector<std::string> ExploreFilesPage::selected_paths() const {
    std::vector<std::string> paths;
    if (recovering_) {
        return paths;
    }
    for (const usize row : table_->selected_rows()) {
        if (row < entries_.size()) {
            paths.push_back(child_path(folder_, entries_[row].name));
        }
    }
    return paths;
}

/// Takes the offset and the size of the volume from the browser, gives the browser to the worker (which closes it
/// before the writes), and opens the volume again in the same folder after the change. With check_first, chkdsk runs
/// on the volume before the change. A change that a volume not closed cleanly refuses asks to run chkdsk first.
void ExploreFilesPage::start_volume_change(VolumeChange change, const std::string& what, bool check_first) {
    if (state_ != State::ready || !can_change_files()) {
        return;
    }
    const bool usb = image_.empty();
    change_.reset();
    check_output_.clear();
    restore_folder_ = folder_;
    const int partition = browser_->info().partition;
    const u64 offset = browser_->volume_offset();
    const u64 bytes = browser_->volume_bytes();
    const std::filesystem::path image = image_;
    const std::string drive = drive_;
    std::shared_ptr<ImageBrowser> browser(std::move(browser_));
    const bool can_check = usb && source_.can_check_usb_volumes();
    VolumeChange retry = change;  // Without the progress of this page, for a retry after chkdsk.
    set_state(State::changing);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    const std::string verb = check_first ? "Checking" : "Writing";
    progress_text_->set_text(verb);
    const std::string job = what + " · " + (usb ? drive : path_to_utf8(image.filename()));
    shell_.show_job(job, verb, 0.0f);
    change.progress = worker_progress(State::changing, job, "Writing");
    change.cancel = &cancel_;
    run_worker([this, browser, change = std::move(change), retry = std::move(retry), usb, image, drive, partition,
                offset, bytes, what, check_first, can_check]() mutable {
        browser.reset();  // The read handle closes before chkdsk runs or the drive opens for writes.
        Result<VolumeChangeReport> result = VolumeChangeReport{};
        std::string output;
        if (check_first) {
            auto checked = source_.check_usb_volume(drive, offset);
            if (!checked.ok()) {
                result = checked.error();
            } else {
                output = checked.value().output;
                if (!checked.value().repaired()) {
                    result = fail(ErrorCode::io, "chkdsk could not repair " + checked.value().volume + " (exit code " +
                                                     std::to_string(checked.value().exit_code) +
                                                     "). Run Dub as an administrator, or check the drive in Windows");
                }
            }
        }
        bool needs_check = false;
        if (result.ok()) {
            auto opened = open_for_write(usb, image, drive);
            if (!opened.ok()) {
                result = opened.error();
            } else {
                result = apply_volume_change(*opened.value(), offset, bytes, change);
                if (!result.ok() && result.error().code == ErrorCode::unsupported && can_check && !check_first) {
                    auto needs = fs::volume_needs_check(*opened.value(), offset, bytes);
                    needs_check = needs.ok() && needs.value();
                }
            }
        }  // The drive closes before the volume opens again.
        post_([this, result = std::move(result), retry = std::move(retry), output = std::move(output), usb, image,
               drive, partition, what, needs_check]() mutable {
            const bool failed = !result.ok();
            check_output_ = std::move(output);
            apply_change(std::move(result), what);
            reopen_after_write(usb, image, drive, partition);
            if (needs_check) {
                ask_check(std::move(retry), what);
            } else if (failed && !check_output_.empty()) {
                show_check_output();
            }
        });
    });
}

/// Says why the volume needs a check and what chkdsk does, then checks and does the change again after the user
/// agrees.
void ExploreFilesPage::ask_check(VolumeChange change, const std::string& what) {
    check_offered_ = true;
    auto dialog = std::make_unique<ui::Dialog>("Check the drive with chkdsk?", 540.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(
        "Windows did not close this NTFS volume cleanly: the drive was removed without \"Safely remove\", or the "
        "computer was hibernated or shut down with Fast Startup. Dub writes only to a clean volume. chkdsk, the disk "
        "check of Windows, can repair the volume now (it needs administrator rights). Then Dub does the change again.",
        ui::TextRole::body));
    label.set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button(
        "Check with chkdsk",
        [this, change = std::move(change), what] {
            post_([this, change, what]() mutable { start_volume_change(std::move(change), what, true); });
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Shows the lines of the last chkdsk in a dialog with a text area that cannot be changed.
void ExploreFilesPage::show_check_output() {
    auto dialog = std::make_unique<ui::Dialog>("chkdsk", 760.0F);
    auto& area = dialog->set_body(std::make_unique<ui::TextArea>(check_output_));
    area.set_read_only(true);
    area.set_rows(16);
    dialog->add_button("Close", {}, ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Asks the worker to stop.
void ExploreFilesPage::cancel() {
    cancel_ = true;
}

/// Makes one row for each entry: the name, the size, the date and the type. A recovered file gives its path, and
/// its kind and confidence as the type.
void ExploreFilesPage::update_rows() {
    std::vector<std::vector<std::string>> rows;
    if (recovering_) {
        rows.reserve(recovered_.size());
        for (const auto& e : recovered_) {
            std::vector<std::string> row(kColumnCount);
            row[kName] = e.path + (e.name_guessed ? " (name guessed)" : "");
            row[kSize] = e.folder ? std::string() : format_size(e.size);
            row[kModified] = date_text(e.modified);
            std::string kind = e.kind == fs::RecoveredKind::lost      ? "Lost file"
                               : e.kind == fs::RecoveredKind::deleted ? (e.folder ? "Deleted folder" : "Deleted file")
                               : e.replaced ? "Session " + std::to_string(e.session) + ", replaced later"
                                            : "Session " + std::to_string(e.session) + ", deleted later";
            row[kKind] = kind + " · " + fs::to_string(e.confidence);
            rows.push_back(std::move(row));
        }
        model_->set_rows(std::move(rows));
        table_->rows_changed(root_.context());
        relayout();
        return;
    }
    rows.reserve(entries_.size());
    for (const auto& e : entries_) {
        std::vector<std::string> row(kColumnCount);
        row[kName] = e.name;
        row[kSize] = e.folder || !e.link.empty() ? std::string() : format_size(e.size);
        row[kModified] = date_text(e.modified);
        row[kKind] = e.folder ? std::string("Folder") : e.link.empty() ? std::string("File") : "Link to " + e.link;
        if (e.hidden) {
            row[kKind] += " (hidden)";
        }
        rows.push_back(std::move(row));
    }
    model_->set_rows(std::move(rows));
    table_->rows_changed(root_.context());
    relayout();
}

/// Enables the controls of the state.
void ExploreFilesPage::set_state(State state) {
    state_ = state;
    const bool working = busy();
    const bool ready = state == State::ready && browser_ != nullptr;
    image_field_->set_enabled(!working);
    browse_button_->set_enabled(!working);
    open_button_->set_enabled(!working);
    password_field_->set_enabled(!working);
    unlock_button_->set_enabled(!working);
    keys_button_->set_enabled(!working);
    drive_list_->set_enabled(!working && !drives_.empty());
    refresh_button_->set_enabled(!working);
    open_disc_button_->set_enabled(!working && !drives_.empty());
    up_button_->set_enabled(ready && !recovering_ && folder_ != "/");
    preview_button_->set_enabled(ready);
    recover_button_->set_enabled(ready);
    lost_box_->set_enabled(ready);
    files_button_->set_enabled(ready);
    list_button_->set_enabled(ready && !recovering_);
    erase_button_->set_enabled(ready && can_secure_erase());
    change_button_->set_enabled(ready && can_change_files());
    back_button_->set_enabled(!working && !parents_.empty());
    table_->set_enabled(ready);
    destination_field_->set_enabled(!working);
    destination_button_->set_enabled(!working);
    const bool can_extract = ready && !destination_field_->text().empty();
    extract_selected_button_->set_enabled(can_extract);
    extract_all_button_->set_enabled(can_extract);
    cancel_button_->set_enabled(state == State::extracting || state == State::scanning || state == State::erasing ||
                                state == State::changing);
    relayout();
}

/// Shows the file dialog for disc images, then opens the chosen file.
void ExploreFilesPage::choose_image() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Open a disc image or an archive";
    options.filters = {
        {"Disc images", disc_image_patterns()},
        {"Archives", archive_patterns()},
        {"Forensic images", {"*.E01", "*.e01", "*.Ex01", "*.ex01", "*.L01", "*.l01", "*.Lx01", "*.lx01"}},
        {"All files", {"*"}}};
    if (!image_.empty()) {
        options.folder = image_.parent_path();
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        open_image(result.paths.front());
    });
}

/// Shows the file dialog, then opens the image again with the keys of the chosen file.
void ExploreFilesPage::choose_keys() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Open a key file";
    options.filters = {{"Key files", {"*.key", "*.bin", "*.txt", "*.dkey"}}, {"All files", {"*"}}};
    if (!image_.empty()) {
        options.folder = image_.parent_path();
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        use_key_file(result.paths.front());
    });
}

/// Shows the folder dialog, then puts the chosen folder in the field.
void ExploreFilesPage::choose_destination() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Extract to";
    // The dialog starts above the destination, or in the output folder of the settings.
    options.folder = destination_field_->text().empty() ? settings_.output_dir : destination().parent_path();
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The folder dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        set_destination(result.paths.front());
    });
}

}  // namespace dc::dub::app
