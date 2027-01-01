// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "main_window.hpp"

#include "page.hpp"

#include <deckcast/analog/rf_source.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/process.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/cd_project.hpp>
#include <deckcast/dub/dsd_project.hpp>
#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dub/file_manager_menus.hpp>
#include <deckcast/dub/image_formats.hpp>
#include <deckcast/dub/time_format.hpp>
#include <deckcast/dub/vcd_project.hpp>
#include <deckcast/dub/version.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <optional>
#include <string_view>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the track table.
enum Col : usize { kNumber, kTitle, kArtist, kStart, kLength, kGap, kIsrc, kCrc, kStatus, kColumnCount };

/// Gives the table columns.
std::vector<ui::Column> track_columns() {
    return {table_column("#", 44, 0, true),        table_column("Title", 150, 2, false),
            table_column("Artist", 110, 1, false), table_column("Start", 76, 0, true),
            table_column("Length", 76, 0, true),   table_column("Gap", 76, 0, true),
            table_column("ISRC", 136, 0, false),   table_column("Copy CRC", 92, 0, true),
            table_column("Status", 220, 0, false)};
}

/// Gives the first line of a release in the release list: the artist and the title.
std::string release_heading(const net::ReleaseInfo& r) {
    return r.artist + " \u2013 " + r.title;
}

/// Gives the second line of a release in the release list: the date, the country, the label, the catalogue number,
/// the barcode and the media, so that the user can tell editions apart.
std::string release_details(const net::ReleaseInfo& r) {
    std::vector<std::string> parts;
    for (const auto* text : {&r.date, &r.country}) {
        if (!text->empty()) {
            parts.push_back(*text);
        }
    }
    std::string label = r.label;
    if (!r.catalog_number.empty()) {
        label += (label.empty() ? "" : " ") + r.catalog_number;
    }
    if (!label.empty()) {
        parts.push_back(label);
    }
    if (!r.barcode.empty()) {
        parts.push_back("Barcode " + r.barcode);
    }
    std::string media;
    for (const auto& m : r.media) {
        const int tracks = m.tracks.empty() ? m.track_count : static_cast<int>(m.tracks.size());
        media += (media.empty() ? "" : " + ") + (m.format.empty() ? std::string("Medium") : m.format) + ", " +
                 std::to_string(tracks) + " tracks";
    }
    if (!media.empty()) {
        parts.push_back(media);
    }
    std::string out;
    for (const auto& part : parts) {
        out += (out.empty() ? "" : "  \u00b7  ") + part;
    }
    return out;
}

/// Gives the codec of an output format.
std::optional<media::Codec> codec_of(OutputFormat format) {
    switch (format) {
        case OutputFormat::flac: return media::Codec::flac;
        case OutputFormat::wav: return std::nullopt;
        case OutputFormat::mp3: return media::Codec::mp3;
        case OutputFormat::opus: return media::Codec::opus;
    }
    return media::Codec::flac;
}

/// Gives the status text of a ripped track.
std::string final_status(const TrackResult& t) {
    std::string s;
    // The checks that ran: AccurateRip and CTDB, each with its confidence or "no".
    std::string checks;
    bool all_match = true;
    if (t.accurate) {
        all_match = all_match && t.accurate->accurate();
        checks += t.accurate->accurate()
                      ? "AR " + std::to_string(std::max(t.accurate->confidence_v1, t.accurate->confidence_v2))
                      : std::string("AR no");
    }
    if (t.ctdb && t.ctdb->checked) {
        all_match = all_match && t.ctdb->accurate();
        checks += (checks.empty() ? "" : ", ") +
                  (t.ctdb->accurate() ? "CTDB " + std::to_string(t.ctdb->confidence) : std::string("CTDB no"));
    }
    if (!t.secure()) {
        s = std::to_string(t.rip.suspicious.size()) + " suspicious";
    } else if (checks.empty()) {
        s = "Secure";
    } else {
        s = (all_match ? "Accurate (" : "Not accurate (") + checks + ")";
    }
    if (t.test) {
        // A difference comes first, because a narrow column cuts the end of the text.
        s = t.test->matches() ? s + ", test OK" : "Test differs, " + s;
    }
    if (t.hdcd) {
        s += ", HDCD";
    }
    if (!t.encode_error.empty()) {
        s += ", encode failed";
    }
    if (!t.hdcd_error.empty()) {
        s += ", HDCD decode failed";
    }
    return s;
}

/// Gives a CRC as 8 hexadecimal digits.
std::string hex32(u32 value) {
    std::array<char, 12> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%08X", static_cast<unsigned>(value));
    return buffer.data();
}

/// Reads the percentage at the end of a status text, such as "Encoding 64%", as a value from 0 to 1.
std::optional<f32> status_progress(std::string_view text) {
    if (text.empty() || text.back() != '%') {
        return std::nullopt;
    }
    const auto space = text.rfind(' ');
    const auto digits = text.substr(space == std::string_view::npos ? 0 : space + 1);
    int percent = 0;
    const auto* end = digits.data() + digits.size() - 1;
    const auto [ptr, ec] = std::from_chars(digits.data(), end, percent);
    if (ec != std::errc{} || ptr != end) {
        return std::nullopt;
    }
    return static_cast<f32>(std::clamp(percent, 0, 100)) / 100.0f;
}

}  // namespace

/// The rows of the track table, as text.
class MainWindow::TrackModel final : public ui::TableModel {
public:
    /// Gives the number of rows.
    [[nodiscard]] usize row_count() const override { return rows.size(); }

    /// Gives the text of a cell.
    [[nodiscard]] std::string_view cell(usize row, usize column) const override {
        return row < rows.size() && column < rows[row].size() ? std::string_view(rows[row][column])
                                                              : std::string_view{};
    }

    /// Gives the progress of a status cell that ends with a percentage, such as "Ripping 38%", or none.
    [[nodiscard]] std::optional<f32> cell_progress(usize row, usize column) const override {
        if (column != kStatus) {
            return std::nullopt;
        }
        return status_progress(cell(row, column));
    }

    std::vector<std::vector<std::string>> rows;  ///< The cells of each row.
    std::vector<int> numbers;                    ///< The track number of each row.
};

/// Builds the widgets, lists the drives and reads the first disc.
MainWindow::MainWindow(ui::Root& root, Post post, std::unique_ptr<DiscSource> source, AppSettings settings,
                       std::filesystem::path settings_path, CatalogOpener shared_catalog, bool ask_database)
    : Shell(root, make_actions(*this), settings.show_start_page, std::move(post)),
      source_(std::move(source)),
      settings_(std::move(settings)),
      settings_path_(std::move(settings_path)),
      shared_catalog_(std::move(shared_catalog)),
      model_(std::make_shared<TrackModel>()) {
    build_pages();
    build();
    drives_ = source_->drives();
    drive_list_->set_options(drives_.empty() ? std::vector<std::string>{"No CD drive"} : drives_);
    std::vector<DeviceRow> devices;
    for (const auto& drive : drives_) {
        devices.push_back({drive, "CD drive", PageId::copy_disc});
    }
    set_devices(devices);
    set_state(State::idle);
    if (drives_.empty()) {
        show_notice(ui::NoticeKind::warning, "No CD drive found",
                    "Connect a drive. On Linux, your user needs read access to /dev/sr*, usually through the cdrom or "
                    "optical group.");
    } else {
        read_disc();
    }
    update_status_right();
    if (ask_database) {
        show_database_dialog();
    }
    if (settings_.forensic_mode || !settings_.mount_block_restore.empty()) {
        set_forensic_mode(settings_.forensic_mode);
    }
}

/// Stops the rip, waits for the worker and the database thread, and saves the settings.
MainWindow::~MainWindow() {
    stop_worker();
    wait_for_database();
    wait_for_cover();
    wait_for_forensic();
    // Stop the mount block now, so that the next start has no restore data. The setting stays on.
    if (source_->forensic_mode() && source_->set_forensic_mode(false).ok()) {
        settings_.mount_block_restore.clear();
    }
    if (!settings_path_.empty()) {
        save_settings(settings_, settings_path_);
    }
}

/// Gives a function to each command of the shell. New, Open, Save, Save as and Import CUE sheet work on the CD project
/// of Create › Audio CD, the one document of Dub. They show that page first.
ShellActions MainWindow::make_actions(MainWindow& window) {
    MainWindow* const w = &window;
    const auto on_project = [w](void (CdAudioPage::*action)()) {
        return [w, action] {
            w->show(PageId::create_audio_cd);
            (w->cd_audio_page_.get()->*action)();
        };
    };
    ShellActions actions;
    actions.new_file = on_project(&CdAudioPage::new_project);
    actions.open = on_project(&CdAudioPage::ask_open);
    actions.save = on_project(&CdAudioPage::save);
    actions.save_as = on_project(&CdAudioPage::ask_save_as);
    actions.import_cue = on_project(&CdAudioPage::ask_import_cue);
    actions.database = [w] {
        if (w->state_ != State::ripping && !w->connecting_) {
            w->show_database_dialog();
        }
    };
    actions.menus = [w] { w->show_menus_dialog(); };
    actions.forensic_mode = [w] { w->set_forensic_mode(!w->source_->forensic_mode()); };
    actions.ask_admin = [w] {
        w->settings_.ask_admin_at_start = !w->settings_.ask_admin_at_start;
        w->set_ask_admin(w->settings_.ask_admin_at_start);
        if (!w->settings_path_.empty()) {
            save_settings(w->settings_, w->settings_path_);
        }
    };
    actions.start_setting = [w](bool on) { w->settings_.show_start_page = on; };
    actions.page_changed = [w](PageId p) {
        if (p != PageId::start) {
            w->settings_.last_page = std::string(info_of(p).key);
        }
    };
    return actions;
}

/// Shows the first page, makes the pages, and gives the pages the functions that open another page.
void MainWindow::build_pages() {
    set_ask_admin(settings_.ask_admin_at_start);
    if (!settings_.show_start_page) {
        const auto last = page_from_key(settings_.last_page);
        show(last && *last != PageId::start ? *last : PageId::copy_disc);
    }

    sacd_page_ = std::make_unique<SacdPage>(root_, *this, post_, settings_);
    convert_image_page_ = std::make_unique<ConvertImagePage>(root_, *this, post_, settings_);
    convert_audio_page_ = std::make_unique<ConvertAudioPage>(root_, *this, post_, settings_);
    checksum_page_ = std::make_unique<ChecksumPage>(root_, *this, post_, settings_);
    explore_files_page_ = std::make_unique<ExploreFilesPage>(root_, *this, post_, *source_, settings_);
    forensic_page_ = std::make_unique<ForensicPage>(root_, *this, post_);
    partition_page_ = std::make_unique<PartitionPage>(root_, *this, post_, *source_);
    floppy_page_ = std::make_unique<FloppyPage>(root_, *this, post_, settings_);
    capture_page_ = std::make_unique<CapturePage>(root_, *this, post_, settings_);
    photo_cd_page_ = std::make_unique<PhotoCdPage>(root_, *this, post_, settings_);
    photo_cd_make_page_ = std::make_unique<PhotoCdMakePage>(root_, *this, post_, settings_);
    data_disc_page_ = std::make_unique<DataDiscPage>(root_, *this, post_, settings_);
    burn_page_ = std::make_unique<BurnPage>(root_, *this, post_, *source_, settings_);
    usb_page_ = std::make_unique<UsbPage>(root_, *this, post_, *source_, settings_);
    cd_audio_page_ = std::make_unique<CdAudioPage>(root_, *this, post_, settings_);
    /// Opens the Burn page with a CUE sheet.
    const auto burn_cue = [this](const std::filesystem::path& cue) {
        show(PageId::burn_disc);
        burn_page_->open_cue(cue);
    };
    cd_audio_page_->set_burn_action(burn_cue);
    vcd_page_ = std::make_unique<VcdPage>(root_, *this, post_, settings_);
    vcd_page_->set_burn_action(burn_cue);
    dvd_page_ = std::make_unique<DvdPage>(root_, *this, post_, settings_);
    sacd_master_page_ = std::make_unique<SacdMasterPage>(root_, *this, post_, settings_);
    dvd_audio_page_ = std::make_unique<DvdAudioPage>(root_, *this, post_, settings_);
    folder_page_ = std::make_unique<FolderPage>(root_, *this, post_, settings_);
    folder_page_->set_action([this](const FolderScan& scan, FolderOffer offer) {
        if (offer == FolderOffer::open_cue) {
            if (!scan.cue_sheets.empty()) {
                show(PageId::burn_disc);
                burn_page_->open_cue(scan.cue_sheets.front());
            }
            return;
        }
        using After = DataDiscPage::AfterOpen;
        const After after = offer == FolderOffer::burn    ? After::burn
                            : offer == FolderOffer::image ? After::image
                            : offer == FolderOffer::usb   ? After::usb
                                                          : After::nothing;
        show(PageId::create_data);
        data_disc_page_->open_folder(folder_build_settings(scan), after);
    });
    data_disc_page_->set_usb_action([this](const std::filesystem::path& image) {
        show(PageId::burn_usb);
        usb_page_->set_image(image);
    });
    data_disc_page_->set_burn_action([this](const std::filesystem::path& image) {
        show(PageId::burn_disc);
        if (data_disc_page_->mp3()) {
            burn_page_->set_keep_open(false);  // MP3 players read one closed session.
        }
        burn_page_->open_cue(image);
    });
    data_disc_page_->set_session_action([this](DataBuildSettings build) {
        show(PageId::burn_disc);
        burn_page_->set_keep_open(true);
        burn_page_->open_session(std::move(build));
    });
    burn_page_->set_close_action([this] { quit(); });
}

/// Lays out the page Copy › CD or DVD from the top: notices, album fields, table, track fields, rip row, progress,
/// status.
void MainWindow::build() {
    auto& column = page(PageId::copy_disc);
    column.set_gap(12.0f);

    auto& header = column.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Copy a CD", ui::TextRole::heading).set_flex(1);
    drive_list_ = &header.emplace<ui::Dropdown>(std::vector<std::string>{"No CD drive"});
    drive_list_->set_fixed_size({260, 0});
    read_button_ = &header.emplace<ui::Button>("Read disc");
    read_button_->on_click([this] { read_disc(); });
    copy_button_ = &header.emplace<ui::Button>("Copy to a disc...");
    copy_button_->on_click([this] {
        burn_page_->set_copy_mode(true);
        burn_page_->set_copy_source(drive_list_->selected());
        show(PageId::burn_disc);
    });
    eject_button_ = &header.emplace<ui::Button>("Eject");
    eject_button_->on_click([this] {
        if (auto ok = source_->eject(selected_drive()); !ok.ok()) {
            show_notice(ui::NoticeKind::error, "The drive did not open", ok.error().message);
        }
    });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = column.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    auto& album_row = column.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    album_row.set_align(ui::Align::center);
    artist_ = &album_row.emplace<ui::TextField>("", "Album artist");
    artist_->set_flex(2);
    artist_->on_change([this](const std::string& t) {
        album_.artist = t;
        update_rows();
    });
    title_ = &album_row.emplace<ui::TextField>("", "Album title");
    title_->set_flex(3);
    title_->on_change([this](const std::string& t) { album_.title = t; });
    date_ = &album_row.emplace<ui::TextField>("", "Year");
    date_->set_fixed_size({90, 0});
    date_->on_change([this](const std::string& t) { album_.date = t; });
    genre_ = &album_row.emplace<ui::TextField>("", "Genre");
    genre_->set_fixed_size({140, 0});
    genre_->on_change([this](const std::string& t) { album_.genre = t; });
    lookup_button_ = &album_row.emplace<ui::Button>("Look up online");
    lookup_button_->on_click([this] { look_up_online(); });
    search_button_ = &album_row.emplace<ui::Button>("Search...");
    search_button_->on_click([this] { show_search_dialog(); });
    cd_text_button_ = &album_row.emplace<ui::Button>("Use CD-TEXT");
    cd_text_button_->on_click([this] { use_cd_text(); });

    // The track table, with the cover of the album on its right.
    auto& table_row = column.emplace<ui::Stack>(ui::Axis::horizontal, 16.0f);
    table_row.set_flex(1);
    table_row.set_align(ui::Align::start);
    table_ = &table_row.emplace<ui::Table>(track_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    cover_view_ = &table_row.emplace<ui::ImageView>(150.0f);
    cover_view_->set_fit(ui::ImageFit::cover);
    cover_view_->set_accessible_name("Album cover");
    table_->set_grid_lines(ui::GridLines::both);
    table_->on_selection_change([this] { show_selected_track(); });

    auto& track_row = column.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    track_row.set_align(ui::Align::center);
    track_row.emplace<ui::Label>("Track", ui::TextRole::caption);
    track_title_ = &track_row.emplace<ui::TextField>("", "Track title");
    track_title_->set_flex(3);
    track_title_->on_change([this](const std::string& t) {
        const auto rows = table_->selected_rows();
        if (!rows.empty() && rows.front() < model_->numbers.size()) {
            for (auto& track : album_.tracks) {
                if (track.number == model_->numbers[rows.front()]) {
                    track.title = t;
                }
            }
            update_rows();
        }
    });
    track_artist_ = &track_row.emplace<ui::TextField>("", "Track artist (empty: the album artist)");
    track_artist_->set_flex(2);
    track_artist_->on_change([this](const std::string& t) {
        const auto rows = table_->selected_rows();
        if (!rows.empty() && rows.front() < model_->numbers.size()) {
            for (auto& track : album_.tracks) {
                if (track.number == model_->numbers[rows.front()]) {
                    track.artist = t;
                }
            }
            update_rows();
        }
    });
    track_composer_ = &track_row.emplace<ui::TextField>("", "Songwriter");
    track_composer_->set_flex(1);
    track_composer_->on_change([this](const std::string& t) {
        const auto rows = table_->selected_rows();
        if (!rows.empty() && rows.front() < model_->numbers.size()) {
            for (auto& track : album_.tracks) {
                if (track.number == model_->numbers[rows.front()]) {
                    track.composer = t;
                }
            }
        }
    });

    image_box_ = &track_row.emplace<ui::CheckBox>("Disc image", settings_.disc_image);
    image_box_->on_change([this](bool on) {
        settings_.disc_image = on;
        update_rip_controls();
    });
    std::vector<std::string> image_formats;
    for (const auto output : kImageOutputs) {
        image_formats.emplace_back(image_output_name(output));
    }
    image_format_ = &track_row.emplace<ui::Dropdown>(std::move(image_formats), settings_.image_format);
    image_format_->set_fixed_size({220, 0});
    image_format_->on_change([this](u64 i) { settings_.image_format = static_cast<int>(i); });
    dpm_box_ = &track_row.emplace<ui::CheckBox>("Measure angles (DPM)", settings_.measure_dpm);
    dpm_box_->set_tooltip(
        "After the rip, time reads of the disc to find the angle of each sector, for the disc surface of the sector "
        "map. It takes some minutes.");
    dpm_box_->on_change([this](bool on) { settings_.measure_dpm = on; });

    // How the rip checks the audio, and what it adds to the files.
    auto& option_row = column.emplace<ui::Stack>(ui::Axis::horizontal, 18.0f);
    option_row.set_align(ui::Align::center);
    test_box_ = &option_row.emplace<ui::CheckBox>("Test and copy", settings_.test_and_copy);
    test_box_->set_tooltip("Read each track two times and compare the CRCs. The rip takes twice as long.");
    test_box_->on_change([this](bool on) { settings_.test_and_copy = on; });
    repair_box_ = &option_row.emplace<ui::CheckBox>("Repair with CTDB", settings_.ctdb_repair);
    repair_box_->set_tooltip(
        "When the CUETools database (CTDB) knows the disc and the rip has errors, repair the files with its data.");
    repair_box_->on_change([this](bool on) { settings_.ctdb_repair = on; });
    submit_box_ = &option_row.emplace<ui::CheckBox>("Send to CTDB", settings_.ctdb_submit);
    submit_box_->set_tooltip(
        "Send each good rip to the CUETools database: the checksums, the repair data, the drive name, the catalogue "
        "number, the artist and the title. No audio and no personal data.");
    submit_box_->on_change([this](bool on) { settings_.ctdb_submit = on; });
    hdcd_box_ = &option_row.emplace<ui::CheckBox>("Decode HDCD", settings_.hdcd_decode);
    hdcd_box_->on_change([this](bool on) { settings_.hdcd_decode = on; });
    library_box_ = &option_row.emplace<ui::CheckBox>("Add to library", settings_.add_to_library);
    library_box_->on_change([this](bool on) { settings_.add_to_library = on; });
    option_row.emplace<ui::Label>("Read offset", ui::TextRole::caption);
    offset_ = &option_row.emplace<ui::TextField>(std::to_string(settings_.read_offset), "0");
    offset_->set_fixed_size({70, 0});
    offset_->on_change([this](const std::string&) { settings_.read_offset_set = true; });
    offset_button_ = &option_row.emplace<ui::Button>("Find offset...");
    offset_button_->set_tooltip("Find the read offset of the drive with the disc in it and the AccurateRip drive list");
    offset_button_->on_click([this] { find_read_offset(); });

    auto& rip_row = column.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    rip_row.set_align(ui::Align::center);
    format_ = &rip_row.emplace<ui::SegmentedControl>(std::vector<std::string>{"FLAC", "WAV", "MP3", "Opus"},
                                                     static_cast<int>(settings_.format));
    format_->set_fixed_size({250, 0});
    format_->on_change([this](int i) { settings_.format = static_cast<OutputFormat>(i); });
    gaps_ = &rip_row.emplace<ui::Dropdown>(
        std::vector<std::string>{"Gaps: append to previous", "Gaps: leave out", "Gaps: append to next"},
        static_cast<usize>(settings_.gap_mode));
    gaps_->set_fixed_size({210, 0});
    gaps_->on_change([this](usize i) { settings_.gap_mode = static_cast<GapMode>(i); });
    output_dir_ = &rip_row.emplace<ui::TextField>(path_to_utf8(settings_.output_dir), "Output folder");
    output_dir_->set_flex(1);
    browse_button_ = &rip_row.emplace<ui::Button>("Browse...");
    browse_button_->on_click([this] { choose_output_folder(); });
    cancel_button_ = &rip_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    rip_button_ = &rip_row.emplace<ui::Button>("Start ripping", ui::ButtonKind::primary);
    rip_button_->on_click([this] { start_rip(); });

    auto& progress_row = column.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});

    status_ = &column.emplace<ui::StatusBar>("", "");
}

/// Gives the drive in the drive list.
std::string MainWindow::selected_drive() const {
    const auto i = drive_list_->selected();
    return i < drives_.size() ? drives_[i] : std::string{};
}

/// Runs the restore of a crashed run (when the settings have restore data), then the change, on the forensic
/// thread. A second call while the thread runs does nothing.
void MainWindow::set_forensic_mode(bool on) {
    if (forensic_busy_) {
        return;
    }
    wait_for_forensic();
    forensic_busy_ = true;
    const std::string old_restore = settings_.mount_block_restore;
    forensic_thread_ = std::thread([this, on, old_restore] {
        Result<void> result;
        if (!old_restore.empty()) {
            result = source_->restore_mount_block(old_restore);
        }
        if (result.ok() || on) {
            auto changed = source_->set_forensic_mode(on);
            if (result.ok()) {
                result = std::move(changed);
            }
        }
        std::string restore = source_->mount_block_restore_data();
        if (!result.ok() && restore.empty()) {
            restore = old_restore;  // Keep the old data when its restore failed.
        }
        post_([this, on, result, restore] { apply_forensic_result(on, result, restore); });
    });
}

/// Shows a warning with what needs the rights, and how to stop the question.
void MainWindow::show_no_admin(const std::string& error) {
    show_notice(ui::NoticeKind::warning, "Dub runs without administrator rights",
                (error.empty() ? std::string() : error + ". ") +
                    "USB drives, memory cards, partitions and forensic mode need them. Close Dub and start it "
                    "again, then click Yes. To stop the question, clear Tools › Ask for administrator rights at "
                    "start.");
}

/// Joins the forensic thread.
void MainWindow::wait_for_forensic() {
    if (forensic_thread_.joinable()) {
        forensic_thread_.join();
    }
}

/// Saves the setting and the restore data, updates the shell and the pages, and tells what changed.
void MainWindow::apply_forensic_result(bool on, const Result<void>& result, const std::string& restore_data) {
    forensic_busy_ = false;
    settings_.forensic_mode = source_->forensic_mode();
    settings_.mount_block_restore = restore_data;
    if (!settings_path_.empty()) {
        save_settings(settings_, settings_path_);
    }
    show_forensic_mode(settings_.forensic_mode);
    explore_files_page_->refresh_write_actions();
    partition_page_->refresh_write_actions();
    if (!on) {
        if (result.ok()) {
            show_notice(ui::NoticeKind::info, "Forensic mode is off",
                        "Dub can write to drives again, and the system mounts new drives again. On Windows, a disk "
                        "that was connected during forensic mode can stay offline: put it online in Disk Management.");
        } else {
            show_notice(ui::NoticeKind::warning, "The mount settings of the system did not come back",
                        result.error().message + ". Dub tries again at the next start.");
        }
        return;
    }
    if (result.ok()) {
        show_notice(ui::NoticeKind::success, "Forensic mode is on",
                    "Dub does not write to drives, and the system does not mount drives that you connect now. "
                    "Drives that are mounted now stay mounted: remove them and connect them again.");
    } else {
        show_notice(ui::NoticeKind::warning, "Forensic mode is on, but the system can still mount drives",
                    "Dub does not write to drives. The mount block did not start: " + result.error().message +
                        ". On Windows, start Dub as administrator.");
    }
}

/// Reads the disc on the worker thread.
void MainWindow::read_disc() {
    const auto drive = selected_drive();
    if (drive.empty() || state_ == State::ripping || state_ == State::reading || looking_up_) {
        return;
    }
    set_state(State::reading);
    show_notice(
        ui::NoticeKind::info, "Reading the disc",
        settings_.online ? "The TOC, the CD-TEXT, the gaps and AccurateRip" : "The TOC, the CD-TEXT and the gaps");
    progress_text_->set_text("Reading the disc...");
    run_worker([this, drive] {
        auto loaded = source_->load(drive, settings_.online);
        std::string earlier = loaded.ok() ? describe_earlier_rips(loaded.value().disc) : std::string{};
        post_([this, loaded = std::move(loaded), earlier = std::move(earlier)]() mutable {
            earlier_rips_ = std::move(earlier);
            apply_loaded(std::move(loaded));
        });
    });
}

/// Keeps the disc, fills the release list and the album data, and shows the facts in the status bar.
void MainWindow::apply_loaded(Result<LoadedDisc> loaded) {
    report_.reset();
    track_status_.clear();
    track_crc_.clear();
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    if (!loaded.ok()) {
        loaded_.reset();
        album_ = {};
        update_rows();
        set_state(State::idle);
        const bool no_disc = loaded.error().code == ErrorCode::not_found;
        show_notice(no_disc ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    no_disc ? "No disc in the drive" : "The disc could not be read", loaded.error().message);
        status_->set_left("");
        disc_facts_.clear();
        update_status_right();
        return;
    }
    loaded_ = std::move(loaded).value();
    image_report_.reset();
    candidates_.clear();
    thumbnails_.clear();
    use_cd_text();

    use_listed_offset();

    const auto& d = loaded_->disc;
    if (d.audio_track_count() > 0) {
        status_->set_left(std::string(d.drive.vendor + " " + d.drive.product) + "   " + d.kind() + ", " +
                          std::to_string(d.audio_track_count()) + " tracks, " +
                          format_sector_time(d.toc.audio_leadout()) + "   " + d.accuraterip.file_name());
    } else {
        status_->set_left(std::string(d.drive.vendor + " " + d.drive.product) + "   " + d.kind() + ", " +
                          std::to_string(d.toc.tracks.size()) + " data tracks, " + format_sector_time(d.toc.leadout));
    }
    std::string ar = "AccurateRip: not checked";
    if (loaded_->accuraterip) {
        ar = loaded_->accuraterip->found ? "AccurateRip: the disc is in the database"
                                         : "AccurateRip: the disc is not in the database";
    }
    if (loaded_->ctdb) {
        ar += loaded_->ctdb->found ? "   CTDB: in the database" : "   CTDB: not in the database";
    }
    if (loaded_->listed_offset && !settings_.read_offset_set) {
        ar += "   Read offset: " + signed_offset(settings_.read_offset);
    }
    disc_facts_ = ar + (loaded_->c2 ? "   C2: yes" : "   C2: no");
    update_status_right();
    if (loaded_->notes.empty()) {
        show_notice(ui::NoticeKind::info, earlier_rips_.empty() ? "" : "This disc was ripped before", earlier_rips_);
    } else {
        std::string detail;
        for (const auto& n : loaded_->notes) {
            detail += (detail.empty() ? "" : "  ") + n;
        }
        show_notice(ui::NoticeKind::warning, "The disc is read, with problems", detail);
    }
    if (loaded_->disc.needs_image() && loaded_->notes.empty()) {
        show_notice(ui::NoticeKind::info, "This is a " + loaded_->disc.kind() + " disc",
                    "Dub keeps it as a disc image: a BIN file, a CUE sheet and a SUB file.");
    }
    set_state(State::ready);
}

/// The album data comes from the CD-TEXT, else it is empty titles for the tracks.
void MainWindow::use_cd_text() {
    if (!loaded_) {
        return;
    }
    album_ = choose_album(loaded_->disc, {}, -1);
    show_album();
    load_cover();
}

/// The offset of the list is for the drive of the disc, so each read of a disc sets it again.
void MainWindow::use_listed_offset() {
    if (settings_.read_offset_set || !loaded_->listed_offset) {
        return;
    }
    settings_.read_offset = *loaded_->listed_offset;
    offset_->set_text(std::to_string(settings_.read_offset));
}

/// Keeps the offset for all drives, until the user changes it.
void MainWindow::set_read_offset(int samples) {
    offset_->set_text(std::to_string(samples));
    settings_.read_offset = samples;
    settings_.read_offset_set = true;
    relayout();
}

/// Runs the search on the worker. No rip and no lookup can start while it runs.
void MainWindow::find_read_offset() {
    if (state_ != State::ready || looking_up_ || !loaded_) {
        return;
    }
    looking_up_ = true;
    update_lookup_controls();
    show_notice(ui::NoticeKind::info, "Finding the read offset", "Reading a part of each track of the disc");
    run_worker([this, drive = selected_drive(), disc = loaded_->disc] {
        auto found = source_->find_offset(drive, disc);
        post_([this, found = std::move(found)]() mutable { apply_offset_search(std::move(found)); });
    });
}

/// Shows the lines of the search, with a button to use the offset when there is one.
void MainWindow::apply_offset_search(Result<OffsetSearch> found) {
    looking_up_ = false;
    update_lookup_controls();
    if (!found.ok()) {
        show_notice(ui::NoticeKind::error, "The offset search did not work", found.error().message);
        return;
    }
    show_notice(ui::NoticeKind::info, "", "");
    offset_search_ = std::move(found).value();
    std::string text;
    for (const auto& line : offset_search_lines(*offset_search_)) {
        text += (text.empty() ? "" : "\n") + line;
    }
    auto dialog = std::make_unique<ui::Dialog>("Read offset of the drive", 560.0F);
    dialog->set_body(std::make_unique<ui::Label>(text, ui::TextRole::body)).set_wrap(true);
    dialog->add_button("Close", {}, ui::DialogButton::cancel);
    if (const auto best = offset_search_->best()) {
        dialog->add_button(
            "Use " + signed_offset(*best), [this, samples = *best] { set_read_offset(samples); },
            ui::DialogButton::accept);
    }
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Starts a lookup by the TOC.
void MainWindow::look_up_online() {
    if (!loaded_) {
        return;
    }
    find_releases([this, disc = loaded_->disc] { return source_->lookup_releases(disc); }, false);
}

/// Starts a search.
void MainWindow::search_online(const net::ReleaseQuery& query) {
    find_releases([this, query] { return source_->search_releases(query); }, true);
}

/// Runs find and the cover downloads on the worker, then gives the result to apply_candidates.
void MainWindow::find_releases(std::function<Result<std::vector<net::ReleaseInfo>>()> find, bool search) {
    if (state_ != State::ready || looking_up_) {
        return;
    }
    looking_up_ = true;
    update_lookup_controls();
    show_notice(ui::NoticeKind::info, "Looking up the album",
                search ? "Searching MusicBrainz" : "MusicBrainz, by the TOC of the disc");
    run_worker([this, find = std::move(find), search] {
        auto found = find();
        std::vector<std::shared_ptr<const ui::Image>> thumbs;
        if (found.ok()) {
            for (const auto& r : found.value()) {
                std::shared_ptr<const ui::Image> image;
                if (auto cover = source_->fetch_thumbnail(r.id); cover.ok() && cover.value()) {
                    if (auto decoded = ui::decode_image(cover.value()->data, cover.value()->mime_type); decoded.ok()) {
                        image = std::make_shared<const ui::Image>(std::move(decoded).value());
                    }
                }
                thumbs.push_back(std::move(image));
            }
        }
        post_([this, found = std::move(found), thumbs = std::move(thumbs), search]() mutable {
            apply_candidates(std::move(found), std::move(thumbs), search);
        });
    });
}

/// Keeps the releases. A lookup with one release fills the fields; a search always shows the list.
void MainWindow::apply_candidates(Result<std::vector<net::ReleaseInfo>> found,
                                  std::vector<std::shared_ptr<const ui::Image>> thumbnails, bool search) {
    looking_up_ = false;
    update_lookup_controls();
    if (!found.ok()) {
        const bool unknown = found.error().code == ErrorCode::not_found;
        show_notice(
            unknown ? ui::NoticeKind::warning : ui::NoticeKind::error,
            unknown ? "MusicBrainz does not know this disc" : "The lookup did not work",
            unknown ? "Click Search... to find the release by its artist, title or barcode." : found.error().message);
        return;
    }
    candidates_ = std::move(found).value();
    thumbnails_ = std::move(thumbnails);
    if (candidates_.empty()) {
        show_notice(ui::NoticeKind::warning, "No release found", "Change the search, or type the album data.");
        return;
    }
    show_notice(ui::NoticeKind::info, "", "");
    if (candidates_.size() == 1 && !search) {
        use_release(0);
        return;
    }
    show_release_dialog();
}

/// Shows one row for each release, with its cover, its text and a Use button.
void MainWindow::show_release_dialog() {
    auto dialog = std::make_unique<ui::Dialog>("Choose the release", 680.0F);
    auto scroll = std::make_unique<ui::ScrollView>();
    scroll->set_fixed_size({0, 420});
    auto& list = scroll->set_content(std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F));
    for (usize i = 0; i < candidates_.size(); ++i) {
        const auto& r = candidates_[i];
        auto& row = list.emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
        row.set_align(ui::Align::center);
        auto& cover = row.emplace<ui::ImageView>(72.0F, 72.0F);
        cover.set_fit(ui::ImageFit::cover);
        cover.set_accessible_name("Cover of " + r.title);
        if (i < thumbnails_.size() && thumbnails_[i]) {
            cover.set_image(thumbnails_[i]);
        } else {
            cover.set_placeholder(ui::Icon::disc, "No cover");
        }
        auto& text = row.emplace<ui::Stack>(ui::Axis::vertical, 2.0F);
        text.set_flex(1);
        text.emplace<ui::Label>(release_heading(r));
        auto& details = text.emplace<ui::Label>(release_details(r), ui::TextRole::caption);
        details.set_wrap(true);
        row.emplace<ui::Button>("Use").on_click([this, i] { use_release(i); });
    }
    dialog->set_body(std::move(scroll));
    dialog->add_button("Search...", [this] {
        release_dialog_ = nullptr;
        show_search_dialog();
    });
    dialog->add_button("Cancel", [this] { release_dialog_ = nullptr; }, ui::DialogButton::cancel);
    release_dialog_ = &ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Shows the search fields, filled from the album fields.
void MainWindow::show_search_dialog() {
    if (state_ != State::ready || looking_up_) {
        return;
    }
    auto dialog = std::make_unique<ui::Dialog>("Search for a release", 480.0F);
    auto& body = dialog->set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0F));
    body.emplace<ui::Label>("Give one or more fields. MusicBrainz finds the releases that fit.", ui::TextRole::caption)
        .set_wrap(true);
    auto& artist = body.emplace<ui::TextField>(album_.artist, "Artist");
    auto& title = body.emplace<ui::TextField>(album_.title, "Album title");
    auto& barcode = body.emplace<ui::TextField>(album_.barcode, "Barcode (UPC or EAN)");
    auto& catalog = body.emplace<ui::TextField>("", "Catalogue number");
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_checked_button(
        "Search",
        [this, &artist, &title, &barcode, &catalog] {
            net::ReleaseQuery query;
            query.artist = artist.text();
            query.title = title.text();
            query.barcode = barcode.text();
            query.catalog_number = catalog.text();
            query.limit = 15;
            if (query.artist.empty() && query.title.empty() && query.barcode.empty() && query.catalog_number.empty()) {
                return false;
            }
            search_online(query);
            return true;
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Uses a release with tracks at once, and gets the tracks of a release from a search first.
void MainWindow::use_release(usize index) {
    if (release_dialog_ != nullptr) {
        auto* dialog = release_dialog_;
        release_dialog_ = nullptr;
        dialog->close();
    }
    if (!loaded_ || index >= candidates_.size()) {
        return;
    }
    const auto& release = candidates_[index];
    const bool has_tracks =
        std::any_of(release.media.begin(), release.media.end(), [](const auto& m) { return !m.tracks.empty(); });
    if (has_tracks) {
        apply_release(release);
        return;
    }
    if (state_ != State::ready || looking_up_) {
        return;
    }
    looking_up_ = true;
    update_lookup_controls();
    show_notice(ui::NoticeKind::info, "Getting the tracks", release_heading(release));
    run_worker([this, id = release.id] {
        auto full = source_->fetch_release(id);
        post_([this, full = std::move(full)]() mutable {
            looking_up_ = false;
            update_lookup_controls();
            if (!full.ok()) {
                show_notice(ui::NoticeKind::error, "The release could not be read", full.error().message);
                return;
            }
            show_notice(ui::NoticeKind::info, "", "");
            apply_release(std::move(full).value());
        });
    });
}

/// Replaces the fields with the release on the medium of the disc. The user can then edit them.
void MainWindow::apply_release(net::ReleaseInfo release) {
    if (!loaded_) {
        return;
    }
    release.matched_medium = match_medium(release, loaded_->disc);
    album_ = choose_album(loaded_->disc, {release}, 0);
    show_album();
    load_cover();
}

/// The lookup buttons work when a disc is ready and no lookup runs. "Use CD-TEXT" needs CD-TEXT.
void MainWindow::update_lookup_controls() {
    const bool can = state_ == State::ready && !looking_up_ && loaded_.has_value();
    lookup_button_->set_enabled(can && !loaded_->disc.toc.audio_tracks().empty());
    search_button_->set_enabled(can);
    offset_button_->set_enabled(can && !loaded_->disc.toc.audio_tracks().empty());
    cd_text_button_->set_enabled(can && loaded_->disc.cd_text.has_value());
    rip_button_->set_enabled(state_ == State::ready && !looking_up_);
    read_button_->set_enabled(state_ != State::reading && state_ != State::ripping && !looking_up_ && !drives_.empty());
}

/// Clears the cover, then gets and decodes the new one on the cover thread. While a request runs,
/// a new request only takes its number: the running one starts it again when it ends, so the UI
/// thread never waits for the network.
void MainWindow::load_cover() {
    cover_view_->clear_image();
    album_.cover.reset();
    ++cover_request_;
    if (cover_busy_) {
        return;
    }
    cover_busy_ = true;
    wait_for_cover();
    cover_thread_ = std::thread([this, request = cover_request_, album = album_, online = settings_.online] {
        auto cover = source_->fetch_cover(album, online);
        std::optional<CoverArt> art;
        std::shared_ptr<const ui::Image> image;
        if (cover.ok() && cover.value()) {
            auto decoded = ui::decode_image(cover.value()->data, cover.value()->mime_type);
            if (decoded.ok()) {
                art = std::move(*cover.value());
                image = std::make_shared<const ui::Image>(std::move(decoded).value());
            }
        }
        post_([this, request, art = std::move(art), image = std::move(image)]() mutable {
            cover_busy_ = false;
            if (request != cover_request_) {
                --cover_request_;  // load_cover() counts it again.
                load_cover();
                return;
            }
            album_.cover = std::move(art);
            if (image) {
                cover_view_->set_image(std::move(image));
            }
            root_.context().invalidate();
        });
    });
}

/// Joins the cover thread.
void MainWindow::wait_for_cover() {
    if (cover_thread_.joinable()) {
        cover_thread_.join();
    }
}

/// Copies the album data into the fields and the table.
void MainWindow::show_album() {
    artist_->set_text(album_.artist);
    title_->set_text(album_.title);
    date_->set_text(album_.date);
    genre_->set_text(album_.genre);
    update_rows();
    if (!model_->rows.empty()) {
        table_->select(root_.context(), 0);
    }
    show_selected_track();
}

/// Makes one row for each audio track, with the status of the rip.
void MainWindow::update_rows() {
    const usize old_count = model_->rows.size();
    model_->rows.clear();
    model_->numbers.clear();
    if (loaded_) {
        const auto& d = loaded_->disc;
        const auto audio = d.toc.audio_tracks();
        for (usize k = 0; k < audio.size(); ++k) {
            const auto& t = d.toc.tracks[audio[k]];
            const auto* meta = album_.track(t.number);
            std::vector<std::string> row(kColumnCount);
            row[kNumber] = std::to_string(t.number);
            row[kTitle] = meta != nullptr ? meta->title : "";
            row[kArtist] = meta != nullptr && !meta->artist.empty() ? meta->artist : album_.artist;
            row[kStart] = format_sector_time(t.lba);
            row[kLength] = format_sector_time(d.toc.track_sectors(audio[k]));
            row[kGap] = k < d.pregaps.size() && d.pregaps[k] > 0 ? format_sector_time(d.pregaps[k]) : "";
            row[kIsrc] = meta != nullptr ? meta->isrc : "";
            const auto crc = track_crc_.find(t.number);
            row[kCrc] = crc != track_crc_.end() ? crc->second : "";
            const auto status = track_status_.find(t.number);
            row[kStatus] = status != track_status_.end() ? status->second : "";
            model_->rows.push_back(std::move(row));
            model_->numbers.push_back(t.number);
        }
    }
    if (model_->rows.size() != old_count) {
        table_->rows_changed(root_.context());
    }
    root_.context().invalidate();
}

/// Puts the title and the artist of the selected track into the track fields.
void MainWindow::show_selected_track() {
    const auto rows = table_->selected_rows();
    const TrackMetadata* t = nullptr;
    if (!rows.empty() && rows.front() < model_->numbers.size()) {
        t = album_.track(model_->numbers[rows.front()]);
    }
    track_title_->set_text(t != nullptr ? t->title : "");
    track_artist_->set_text(t != nullptr ? t->artist : "");
    track_composer_->set_text(t != nullptr ? t->composer : "");
    track_title_->set_enabled(t != nullptr);
    track_artist_->set_enabled(t != nullptr);
    track_composer_->set_enabled(t != nullptr);
}

/// Enables the controls of the state.
void MainWindow::set_state(State state) {
    state_ = state;
    const bool busy = state == State::reading || state == State::ripping;
    read_button_->set_enabled(!busy && !drives_.empty());
    eject_button_->set_enabled(!busy && !drives_.empty());
    copy_button_->set_enabled(!busy && !drives_.empty());
    drive_list_->set_enabled(!busy && !drives_.empty());
    rip_button_->set_enabled(state == State::ready);
    cancel_button_->set_enabled(state == State::ripping);
    for (ui::Widget* w : std::initializer_list<ui::Widget*>{artist_, title_, date_, genre_, format_, gaps_, offset_,
                                                            output_dir_, browse_button_}) {
        w->set_enabled(state == State::ready);
    }
    library_box_->set_enabled(state == State::ready && !database_name_.empty() && !connecting_);
    if (state == State::ripping) {
        show_job(job_name(), "Starting", 0.0f);
    } else if (state == State::reading) {
        show_job("Read the disc", "", 0.0f);
    } else {
        show_job("", "", 0.0f);
    }
    update_rip_controls();
    update_lookup_controls();
    relayout();
}

/// The disc needs an image when it has no audio or is CD-i; otherwise the box decides.
bool MainWindow::image_mode() const noexcept {
    return (loaded_ && loaded_->disc.needs_image()) || settings_.disc_image;
}

/// A disc that needs an image shows the box checked and disabled.
void MainWindow::update_rip_controls() {
    const bool forced = loaded_ && loaded_->disc.needs_image();
    image_box_->set_checked(forced || settings_.disc_image);
    image_box_->set_enabled(state_ == State::ready && !forced);
    rip_button_->set_text(image_mode() ? "Rip disc image" : "Start ripping");
    format_->set_enabled(state_ == State::ready && !image_mode());
    gaps_->set_enabled(state_ == State::ready && !image_mode());
    hdcd_box_->set_enabled(state_ == State::ready && !image_mode());
    test_box_->set_enabled(state_ == State::ready && !image_mode());
    repair_box_->set_enabled(state_ == State::ready && !image_mode() && settings_.online);
    submit_box_->set_enabled(state_ == State::ready && !image_mode() && settings_.online);
    // A DVD or a BD always goes to an ISO file.
    image_format_->set_enabled(state_ == State::ready && image_mode() && !(loaded_ && loaded_->disc.dvd_or_bd()));
    dpm_box_->set_enabled(image_format_->enabled());
}

/// Shows the notice of the kind with the texts, and hides the others. An empty title hides all.
void MainWindow::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
    for (auto* n : notices_) {
        const bool show = !title.empty() && n->kind() == kind;
        n->set_visible(show);
        if (show) {
            n->set_text(title, detail);
        }
    }
    relayout();
}

/// Reads the controls into rip settings.
Result<RipSettings> MainWindow::rip_settings() {
    RipSettings s;
    s.program = std::string(program_name());
    const std::string& offset_text = offset_->text();
    int offset = 0;
    const auto* end = offset_text.data() + offset_text.size();
    const auto [ptr, ec] = std::from_chars(offset_text.data(), end, offset);
    if (!offset_text.empty() && (ec != std::errc{} || ptr != end || offset < -5880 || offset > 5880)) {
        return fail(ErrorCode::invalid_argument, "The read offset must be a number from -5880 to 5880");
    }
    if (output_dir_->text().empty()) {
        return fail(ErrorCode::invalid_argument, "Give an output folder");
    }
    settings_.read_offset = offset;
    settings_.output_dir = path_from_utf8(output_dir_->text());
    s.output_dir = settings_.output_dir;
    s.codec = codec_of(settings_.format);
    s.gap_mode = settings_.gap_mode;
    s.hdcd_decode = settings_.hdcd_decode;
    s.test_and_copy = settings_.test_and_copy;
    if (settings_.online && settings_.ctdb_repair) {
        s.ctdb_parity = [this](const cd::CtdbEntry& entry, int npar) { return source_->ctdb_parity(entry, npar); };
    }
    s.ctdb_submit = settings_.online && settings_.ctdb_submit;
    if (s.ctdb_submit) {
        s.ctdb_user_id = source_->ctdb_user();
    }
    s.rip.read_offset = offset;
    return s;
}

/// Posts the status of the track and the progress of the disc for each new percent.
MainWindow::ReadProgress MainWindow::read_progress(std::string verb, f64 before, f64 share) {
    auto last_percent = std::make_shared<std::map<int, int>>();
    return [this, last_percent, verb = std::move(verb), before, share](int track, f64 p) {
        const int percent = static_cast<int>(p * 100.0);
        auto& last = (*last_percent)[track];
        if (percent == last && p > 0.0) {
            return;
        }
        last = percent;
        const f64 done = before + p * share;
        post_([this, verb, track, percent, done] {
            track_status_[track] = verb + " " + std::to_string(percent) + "%";
            const f32 overall = rip_track_count_ > 0 ? (static_cast<f32>(ripped_tracks_) + static_cast<f32>(done)) /
                                                           static_cast<f32>(rip_track_count_)
                                                     : 0.0f;
            progress_->set_progress(overall);
            progress_text_->set_text(verb + " track " + std::to_string(track));
            show_job(job_name(), "Track " + std::to_string(track) + " of " + std::to_string(rip_track_count_), overall);
            update_rows();
        });
    };
}

/// Starts the rip on the worker thread. The events come back to the UI thread through post.
void MainWindow::start_rip() {
    if (state_ != State::ready || !loaded_ || looking_up_) {
        return;
    }
    auto settings = rip_settings();
    if (!settings.ok()) {
        show_notice(ui::NoticeKind::error, "Cannot start the rip", settings.error().message);
        return;
    }
    save_settings(settings_, settings_path_);
    if (image_mode()) {
        start_image_rip(settings.value());
        return;
    }
    report_.reset();
    track_status_.clear();
    track_crc_.clear();
    for (const auto n : model_->numbers) {
        track_status_[n] = "Waiting";
    }
    ripped_tracks_ = 0;
    rip_track_count_ = static_cast<int>(model_->numbers.size());
    update_rows();
    show_notice(ui::NoticeKind::info, "", "");
    set_state(State::ripping);

    auto events = std::make_shared<RipEvents>();
    auto encode_mutex = std::make_shared<std::mutex>();
    // With test and copy, the test read is the first half of the work of a track.
    const f64 test_share = settings_.test_and_copy ? 0.5 : 0.0;
    events->on_test_progress = read_progress("Testing", 0.0, test_share);
    events->on_rip_progress = read_progress("Ripping", test_share, 1.0 - test_share);
    events->on_track_ripped = [this](const TrackResult& t) {
        post_([this, number = t.number, crc = t.file_crc32, secure = t.secure()] {
            ++ripped_tracks_;
            track_crc_[number] = hex32(crc);
            track_status_[number] = secure ? "Encoding" : "Suspicious, encoding";
            update_rows();
        });
    };
    events->on_encode = [this, encode_mutex](int track, f64 p, bool done, const std::string& error) {
        const std::lock_guard lock(*encode_mutex);
        post_([this, track, p, done, error] {
            if (done) {
                track_status_[track] = error.empty() ? "Encoded" : "Encode failed";
            } else if (track_status_[track].rfind("Encoding", 0) == 0) {
                track_status_[track] = "Encoding " + std::to_string(static_cast<int>(p * 100.0)) + "%";
            }
            update_rows();
        });
    };

    events->on_cdg_progress = [this](int track, f64 p) {
        post_([this, track, p] {
            const std::string kind = loaded_ && loaded_->disc.cdg ? loaded_->disc.cdg->kind() : std::string("CD+G");
            progress_text_->set_text(kind + " data, track " + std::to_string(track));
            progress_->set_progress(static_cast<f32>(p));
        });
    };

    const auto drive = selected_drive();
    const bool library = settings_.add_to_library && !database_name_.empty();
    run_worker([this, drive, settings = std::move(settings).value(), events, album = album_, disc = *loaded_, library] {
        auto report = source_->rip(drive, disc, album, settings, *events, &cancel_);
        std::optional<LibraryOutcome> outcome;
        if (library && report.ok()) {
            post_([this] { progress_text_->set_text("Adding to the library..."); });
            outcome = add_to_library(disc.disc, album, settings, report.value());
        }
        std::string sent = report.ok() ? send_submission(settings, report.value()) : std::string{};
        post_([this, report = std::move(report), outcome = std::move(outcome), sent = std::move(sent)]() mutable {
            submission_ = std::move(sent);
            apply_report(std::move(report), std::move(outcome));
        });
    });
}

/// Tells the answer of CTDB, or why there was nothing to send.
std::string MainWindow::send_submission(const RipSettings& settings, const RipReport& report) {
    if (!settings.ctdb_submit) {
        return {};
    }
    if (!report.ctdb_submission) {
        return "CTDB submission: none, " +
               (report.ctdb_submit_note.empty() ? "the CTDB lookup did not work" : report.ctdb_submit_note) + ".";
    }
    post_([this] { progress_text_->set_text("Sending to CTDB..."); });
    auto sent = source_->submit_ctdb(*report.ctdb_submission);
    return "CTDB submission: " +
           (sent.ok() ? ctdb_submit_summary(sent.value().result) : "failed, " + sent.error().message) + ".";
}

/// Names the image after the album, then rips it on the worker thread with the progress in the bar.
void MainWindow::start_image_rip(const RipSettings& settings) {
    if (loaded_->disc.dvd_or_bd()) {
        start_data_read(settings);
        return;
    }
    auto bin = image_path(settings, album_, loaded_->disc);
    if (!bin.ok()) {
        show_notice(ui::NoticeKind::error, "Cannot start the rip", bin.error().message);
        return;
    }
    CdReadSettings image;
    image.format = kImageOutputs[static_cast<usize>(std::clamp(settings_.image_format, 0, 8))];
    image.output = bin.value();
    image.output.replace_extension(image_output_extension(image.format));
    image.rip.min_equal_reads = settings.rip.min_reads;
    image.rip.max_reads = settings.rip.max_reads;
    image.rip.read_offset = settings.rip.read_offset;
    image.rip.measure_dpm = settings_.measure_dpm;
    image_report_.reset();
    report_.reset();
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Ripping the disc image");
    set_state(State::ripping);
    auto last = std::make_shared<int>(-1);
    ImageConvertProgress progress = [this, last](std::string_view part, f64 p) {
        const int percent = static_cast<int>(p * 100.0);
        if (percent == *last) {
            return;
        }
        *last = percent;
        post_([this, p, percent, name = std::string(part)] {
            progress_->set_progress(static_cast<f32>(p));
            progress_text_->set_text(name + " " + std::to_string(percent) + "%");
        });
    };
    run_worker([this, drive = selected_drive(), disc = *loaded_, album = album_, image, progress] {
        auto report = source_->read_image(drive, disc, album, image, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_image_report(std::move(report)); });
    });
}

/// Shows the files of the image, or why it failed.
void MainWindow::apply_image_report(Result<CdReadReport> report) {
    set_state(loaded_ ? State::ready : State::idle);
    if (!report.ok()) {
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        if (report.error().code == ErrorCode::conflict && cancel_) {
            show_notice(ui::NoticeKind::warning, "The rip was cancelled", "The image files were removed.");
        } else {
            show_notice(ui::NoticeKind::error, "The rip stopped", report.error().message);
        }
        return;
    }
    image_report_ = std::move(report).value();
    const auto& r = image_report_->rip;
    progress_->set_progress(1.0f);
    progress_->set_done(true);
    progress_text_->set_text("Done");
    std::string files = "Files: " + path_to_utf8(image_report_->files.front()) + ".";
    if (r.sessions.size() > 1) {
        files += " The image has " + std::to_string(r.sessions.size()) + " sessions.";
    }
    if (r.no_subchannel) {
        files += " The drive does not give the sub-channel, so there is no SUB file.";
    }
    if (!r.cdt.empty()) {
        files += " The CD-TEXT is in the CDT file.";
    }
    if (!r.dpm.empty()) {
        files += r.dpm.extension() == ".mds"
                     ? " The sector angles (DPM) are in the MDS file."
                     : " The sector angles (DPM) are in " + path_to_utf8(r.dpm.filename()) + ".";
    } else if (!r.dpm_problem.empty()) {
        files += " The sector angles were not measured: " + r.dpm_problem;
    }
    for (const auto& loss : image_report_->losses) {
        files += " " + loss;
    }
    if (!image_report_->log.empty()) {
        files += " The log is " + path_to_utf8(image_report_->log.filename()) + ".";
    }
    if (r.secure()) {
        show_notice(ui::NoticeKind::success, "The disc image is secure", files);
    } else {
        show_notice(ui::NoticeKind::warning, "The disc image is complete, with problems",
                    std::to_string(r.suspicious.size()) + " suspicious and " + std::to_string(r.unreadable.size()) +
                        " unreadable sectors. " + files);
    }
}

/// Names the ISO file after the album, then reads the DVD or BD on the worker thread with the progress in the bar.
void MainWindow::start_data_read(const RipSettings& settings) {
    auto path = image_path(settings, album_, loaded_->disc);
    if (!path.ok()) {
        show_notice(ui::NoticeKind::error, "Cannot start the read", path.error().message);
        return;
    }
    DataReadSettings read;
    read.iso = path.value();
    read.iso.replace_extension(".iso");
    read.max_reads = std::max(1, settings.rip.max_reads);
    data_report_.reset();
    image_report_.reset();
    report_.reset();
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Reading the disc to an ISO file");
    set_state(State::ripping);
    auto last = std::make_shared<int>(-1);
    auto progress = [this, last](f64 p) {
        const int percent = static_cast<int>(p * 100.0);
        if (percent == *last) {
            return;
        }
        *last = percent;
        post_([this, p, percent] {
            progress_->set_progress(static_cast<f32>(p));
            progress_text_->set_text("ISO " + std::to_string(percent) + "%");
        });
    };
    run_worker([this, drive = selected_drive(), sectors = loaded_->disc.toc.leadout, read, progress] {
        auto report = source_->read_data_disc(drive, sectors, read, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_data_read(std::move(report)); });
    });
}

/// Shows the ISO file of a DVD or BD read, or why it failed.
void MainWindow::apply_data_read(Result<DataReadReport> report) {
    set_state(loaded_ ? State::ready : State::idle);
    if (!report.ok()) {
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        if (report.error().code == ErrorCode::conflict && cancel_) {
            show_notice(ui::NoticeKind::warning, "The read was cancelled", "The ISO file was removed.");
        } else {
            show_notice(ui::NoticeKind::error, "The read stopped", report.error().message);
        }
        return;
    }
    data_report_ = std::move(report).value();
    const auto& r = *data_report_;
    progress_->set_progress(1.0f);
    progress_->set_done(true);
    progress_text_->set_text("Done");
    std::string files = "File: " + path_to_utf8(r.iso) + ", " + std::to_string(r.sectors) + " sectors.";
    if (!r.log.empty()) {
        files += " The log is " + path_to_utf8(r.log.filename()) + ".";
    }
    if (r.complete()) {
        show_notice(ui::NoticeKind::success, "The ISO file is complete", files);
    } else {
        show_notice(
            ui::NoticeKind::warning, "The ISO file is complete, with unreadable sectors",
            std::to_string(r.unreadable.size()) + " sectors could not be read and are zeros in the file. " + files);
    }
}

/// Asks the worker to stop the rip.
void MainWindow::cancel() {
    if (state_ == State::ripping) {
        cancel_job();
        progress_text_->set_text("Stopping...");
        root_.context().invalidate();
    }
}

/// Opens a SQLite connection with no file, which is a private database in memory.
Result<std::unique_ptr<RipCatalog>> memory_catalog() {
    auto connection = db::Connection::open(db::Config{});
    if (!connection.ok()) {
        return connection.error();
    }
    return RipCatalog::open(std::move(connection).value());
}

/// Opens a SQLite connection to the file. The file must exist: the dialog opens files that exist.
Result<std::unique_ptr<RipCatalog>> file_catalog(const std::filesystem::path& file) {
    db::Config config;
    config.file = file;
    config.create = false;
    auto connection = db::Connection::open(config);
    if (!connection.ok()) {
        return connection.error();
    }
    auto catalog = RipCatalog::open(std::move(connection).value());
    if (catalog.ok()) {
        catalog.value()->set_name(path_to_utf8(file.filename()));
    }
    return catalog;
}

/// Shows the items that are installed, with a button to add them and a button to remove them. The result of a button
/// shows in a second dialog.
void MainWindow::show_menus_dialog() {
    const auto installed = installed_file_manager_menus(default_menu_place());
    std::string text =
        "Add the items \"Checksums\" and \"Convert\" to the right-click menu of the file manager, in the submenu \"" +
        std::string(kMenuName) +
        "\" where the file manager has submenus. They open Explore \u203a Checksums and the Convert pages with the "
        "selected files and folders. The items are for your user only.\n\n";
    if (installed.empty()) {
        text += "The items are not installed.";
    } else {
        text += "Installed now:";
        for (const auto& line : installed) {
            text += "\n" + line;
        }
    }
    auto dialog = std::make_unique<ui::Dialog>("File manager menus", 640.0F);
    auto& label = dialog->set_body(std::make_unique<ui::Label>(text, ui::TextRole::body));
    label.set_wrap(true);
    auto result = [this](const std::string& title, const Result<std::vector<std::string>>& lines) {
        std::string detail;
        if (!lines.ok()) {
            detail = lines.error().message;
        } else if (lines.value().empty()) {
            detail = "No file manager was found.";
        } else {
            for (const auto& line : lines.value()) {
                detail += (detail.empty() ? "" : "\n") + line;
            }
        }
        auto done = std::make_unique<ui::Dialog>(lines.ok() ? title : "The menus did not change", 640.0F);
        done->set_body(std::make_unique<ui::Label>(detail, ui::TextRole::body)).set_wrap(true);
        done->add_button("Close", {}, ui::DialogButton::accept);
        ui::Dialog::show(root_.context(), std::move(done));
    };
    if (!installed.empty()) {
        dialog->add_button("Remove menus", [result] {
            result("The menus are removed", remove_file_manager_menus(default_menu_place()));
        });
    }
    dialog->add_button("Close", {}, ui::DialogButton::cancel);
    dialog->add_button(
        installed.empty() ? "Add menus" : "Add menus again",
        [result] {
            result("The menus are added", install_file_manager_menus(current_program(), default_menu_place()));
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Compares the extension with the projects, then with the image lists.
PageId page_of_file(const std::filesystem::path& file) {
    const std::string extension = lower_extension(file);
    const std::array<std::pair<std::string_view, PageId>, 4> projects{{{kCdProjectExtension, PageId::create_audio_cd},
                                                                       {kDvdProjectExtension, PageId::create_dvd_menus},
                                                                       {kVcdProjectExtension, PageId::create_video_cd},
                                                                       {kDsdProjectExtension, PageId::create_sacd}}};
    for (const auto& [project, page] : projects) {
        if (extension == project) {
            return page;
        }
    }
    if (analog::is_capture_file(file) || analog::is_rf_file(file)) {
        return PageId::copy_capture;
    }
    // Explore opens the types that are in the two lists, such as ".img".
    return is_floppy_image_file(file) && !is_disc_image_file(file) ? PageId::create_floppy : PageId::explore_files;
}

/// Tells if the page of a file has work that an open would lose. The SACD page does not know if its project is saved,
/// so each project with audio counts.
bool MainWindow::has_unsaved_work(PageId page) const {
    switch (page) {
        case PageId::create_audio_cd: return cd_audio_page_->project().timeline().can_undo();
        case PageId::create_dvd_menus: return dvd_page_->dirty();
        case PageId::create_video_cd: return vcd_page_->dirty();
        case PageId::create_sacd: return sacd_master_page_->can_make_image();
        case PageId::create_floppy: return floppy_page_->image() && floppy_page_->image()->changed();
        default: return false;
    }
}

/// Shows the page, then opens the file at once or after the question.
void MainWindow::open_file(const std::filesystem::path& file) {
    const PageId page = page_of_file(file);
    show(page);
    auto open = [this, page, file] {
        // The pages show their errors in a notice.
        switch (page) {
            case PageId::create_audio_cd: cd_audio_page_->open_path(file); break;
            case PageId::create_dvd_menus: (void)dvd_page_->open(file); break;
            case PageId::create_video_cd: (void)vcd_page_->open(file); break;
            case PageId::create_sacd: (void)sacd_master_page_->open(file); break;
            case PageId::copy_capture: capture_page_->open_capture(file); break;
            case PageId::create_floppy: floppy_page_->open_image(file); break;
            default: explore_files_page_->open_image(file); break;
        }
    };
    if (!has_unsaved_work(page)) {
        open();
        return;
    }
    auto dialog = std::make_unique<ui::Dialog>("Open " + path_to_utf8(file.filename()) + "?", 520.0F);
    dialog
        ->set_body(std::make_unique<ui::Label>("This page has open work. Changes that you did not save will be lost.",
                                               ui::TextRole::body))
        .set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button("Open", std::move(open), ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Shows the dialog with the choices. Each button closes the dialog, then calls its action.
void MainWindow::show_database_dialog() {
    auto dialog = std::make_unique<ui::Dialog>("Connect to a database?", 560.0F);
    auto& text = dialog->set_body(std::make_unique<ui::Label>(
        "A database keeps your library and shares it with the other DeckCast programs. Without one, Dub works "
        "with the files only.",
        ui::TextRole::body));
    text.set_wrap(true);
    if (!database_name_.empty()) {
        dialog->add_button("Disconnect", [this] { disconnect_database(); });
    }
    dialog->add_button("No database", {}, ui::DialogButton::cancel);
    dialog->add_button("Choose database file...", [this] { choose_database_file(); });
    auto& shared = dialog->add_button(
        "Shared DeckCast library", [this] { connect_database(shared_catalog_); }, ui::DialogButton::accept);
    shared.set_enabled(static_cast<bool>(shared_catalog_));
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Shows the folder dialog at the present output folder, then puts the chosen folder in the field.
void MainWindow::choose_output_folder() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Choose the output folder";
    options.accept_label = "Use this folder";
    options.folder = path_from_utf8(output_dir_->text());
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The folder dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        set_output_folder(result.paths.front());
    });
}

/// Puts the folder in the field and in the settings.
void MainWindow::set_output_folder(const std::filesystem::path& folder) {
    output_dir_->set_text(path_to_utf8(folder));
    settings_.output_dir = folder;
    relayout();
}

/// Shows the file dialog for SQLite files, then connects to the chosen file.
void MainWindow::choose_database_file() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Choose a database file";
    options.filters = {{"Databases", {"*.sqlite", "*.db"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        connect_database([file = result.paths.front()] { return file_catalog(file); });
    });
}

/// Opens the database on the database thread, puts it in place under the lock, and reads the earlier
/// rips of the loaded disc.
void MainWindow::connect_database(CatalogOpener open) {
    if (!open) {
        return;
    }
    wait_for_database();
    connecting_ = true;
    set_state(state_);
    update_status_right();
    std::optional<DiscInfo> disc;
    if (loaded_) {
        disc = loaded_->disc;
    }
    database_thread_ = std::thread([this, open = std::move(open), disc = std::move(disc)] {
        auto opened = open();
        if (!opened.ok()) {
            post_([this, error = opened.error()] { apply_connected(error, {}); });
            return;
        }
        std::string name = opened.value()->name();
        {
            const std::lock_guard lock(catalog_mutex_);
            catalog_ = std::move(opened).value();
        }
        std::string earlier = disc ? describe_earlier_rips(*disc) : std::string{};
        post_([this, name = std::move(name), earlier = std::move(earlier)]() mutable {
            apply_connected(std::move(name), std::move(earlier));
        });
    });
}

/// Keeps the name, or shows why the database did not open.
void MainWindow::apply_connected(Result<std::string> name, std::string earlier) {
    connecting_ = false;
    if (!name.ok()) {
        show_notice(ui::NoticeKind::error, "The database did not open", name.error().message);
    } else {
        database_name_ = std::move(name).value();
        earlier_rips_ = std::move(earlier);
        if (!earlier_rips_.empty() && state_ == State::ready) {
            show_notice(ui::NoticeKind::info, "This disc was ripped before", earlier_rips_);
        }
    }
    set_state(state_);
    update_status_right();
}

/// Closes the database under the lock. The database button is disabled during a rip, so no rip waits.
void MainWindow::disconnect_database() {
    wait_for_database();
    {
        const std::lock_guard lock(catalog_mutex_);
        catalog_.reset();
    }
    database_name_.clear();
    earlier_rips_.clear();
    set_state(state_);
    update_status_right();
}

/// Joins the database thread.
void MainWindow::wait_for_database() {
    if (database_thread_.joinable()) {
        database_thread_.join();
    }
}

/// Writes "<disc facts>   Database: <name>", or "No database".
void MainWindow::update_status_right() {
    std::string db = connecting_              ? "Database: connecting..."
                     : database_name_.empty() ? "No database"
                                              : "Database: " + database_name_;
    status_->set_right(disc_facts_.empty() ? db : disc_facts_ + "   " + db);
}

/// Records the rip and makes the line of the notice.
LibraryOutcome MainWindow::add_to_library(const DiscInfo& disc, const AlbumMetadata& album, const RipSettings& settings,
                                          const RipReport& report) {
    const std::lock_guard lock(catalog_mutex_);
    RipCatalog* catalog = catalog_.get();
    if (catalog == nullptr) {
        return {false, "Library: no database is connected."};
    }
    auto added = catalog->add_rip(make_rip_record(disc, album, settings, report, 0));
    if (!added.ok()) {
        return {false, "Library: " + added.error().message};
    }
    const auto& a = added.value();
    std::string text = "Library: " + std::to_string(a.added) + " new and " + std::to_string(a.updated) +
                       " updated tracks in " + catalog->name() + ".";
    for (const auto& n : a.notes) {
        text += " " + n + ".";
    }
    return {a.notes.empty(), std::move(text)};
}

/// Gives "Ripped on DATE (N tracks, accurate)." for the newest rip, and the count of the others.
std::string MainWindow::describe_earlier_rips(const DiscInfo& disc) {
    const std::lock_guard lock(catalog_mutex_);
    if (!catalog_) {
        return {};
    }
    auto rips = catalog_->rips_of_disc(disc);
    if (!rips.ok() || rips.value().empty()) {
        return {};
    }
    const auto& newest = rips.value().front();
    std::string text = "Last rip: " + format_date_utc(newest.ripped_at_ms) + ", " +
                       std::to_string(newest.tracks.size()) + " tracks, " +
                       (newest.ok ? "no problems" : "with problems") +
                       (std::any_of(newest.tracks.begin(), newest.tracks.end(),
                                    [](const RipTrackRecord& t) { return !t.hdcd.empty(); })
                            ? ", HDCD"
                            : "") +
                       ".";
    if (rips.value().size() > 1) {
        text += " " + std::to_string(rips.value().size() - 1) + " earlier rips.";
    }
    return text;
}

/// Shows the status of each track and a notice with the result of the rip and of the library step.
void MainWindow::apply_report(Result<RipReport> report, std::optional<LibraryOutcome> library) {
    set_state(loaded_ ? State::ready : State::idle);
    library_ = std::move(library);
    if (!report.ok()) {
        for (auto& [n, s] : track_status_) {
            if (s.rfind("Ripping", 0) == 0 || s.rfind("Testing", 0) == 0 || s == "Waiting") {
                s = report.error().code == ErrorCode::conflict && cancel_ ? "Cancelled" : "Not ripped";
            }
        }
        update_rows();
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        if (report.error().code == ErrorCode::conflict && cancel_) {
            show_notice(ui::NoticeKind::warning, "The rip was cancelled", "The tracks that were ripped are kept.");
        } else {
            show_notice(ui::NoticeKind::error, "The rip stopped", report.error().message);
        }
        return;
    }
    report_ = std::move(report).value();
    for (const auto& t : report_->tracks) {
        track_status_[t.number] = final_status(t);
        track_crc_[t.number] = hex32(t.file_crc32);
    }
    update_rows();
    progress_->set_progress(1.0f);
    progress_->set_done(true);
    progress_text_->set_text("Done");
    const auto folder =
        report_->tracks.empty() ? std::string{} : path_to_utf8(report_->tracks.front().output.parent_path());
    std::string library_text = library_ ? " " + library_->text : std::string{};
    const std::string sub_kind = loaded_ && loaded_->disc.cdg ? loaded_->disc.cdg->kind() : std::string("CD+G");
    if (report_->cdg) {
        std::string files;
        if (report_->cdg->cdg_files() > 0) {
            files = std::to_string(report_->cdg->cdg_files()) + " .cdg files";
        }
        if (report_->cdg->midi_files() > 0) {
            files += (files.empty() ? "" : ", ") + std::to_string(report_->cdg->midi_files()) + " .mid files";
        }
        if (files.empty()) {
            files = "no files";
        }
        library_text += " " + sub_kind + ": " + files +
                        (report_->cdg->dropped() > 0
                             ? ", " + std::to_string(report_->cdg->dropped()) + " sub-channel packs could not be read."
                             : ".");
    } else if (!report_->cdg_error.empty()) {
        library_text += " " + sub_kind + ": " + report_->cdg_error + ".";
    }
    if (report_->ctdb_repair) {
        library_text += " CTDB repair: " + ctdb_repair_summary(*report_->ctdb_repair) + ".";
    }
    if (!submission_.empty()) {
        library_text += " " + submission_;
    }
    const bool library_ok = !library_ || library_->ok;
    if (report_->ok() && library_ok) {
        const bool checked = (loaded_ && loaded_->accuraterip && loaded_->accuraterip->found) || report_->ctdb_found;
        show_notice(ui::NoticeKind::success, checked ? "All tracks are accurate" : "All tracks are secure",
                    (checked ? "" : "The disc is not in the AccurateRip or CTDB database. ") + std::string("Files: ") +
                        folder + "." + library_text);
    } else if (report_->ok()) {
        show_notice(ui::NoticeKind::warning, "The rip is good, but the library step failed",
                    "Files: " + folder + "." + library_text);
    } else {
        show_notice(ui::NoticeKind::warning, "The rip is complete, with problems",
                    "Read the status of each track and the log. Files: " + folder + "." + library_text);
    }
}

/// Fills the table and the progress with values of a rip in progress.
void MainWindow::show_sample_progress() {
    if (!loaded_) {
        return;
    }
    set_state(State::ripping);
    const std::array<const char*, 8> crc{"9F1C2A07", "41B0DD3E", "C2E86A15", "", "", "", "", ""};
    const std::array<const char*, 8> status{"Accurate (AR 24, CTDB 12)",
                                            "Accurate (AR 24, CTDB 12)",
                                            "Encoding 64%",
                                            "Ripping 38%",
                                            "Waiting",
                                            "Waiting",
                                            "Waiting",
                                            "Waiting"};
    for (usize i = 0; i < model_->numbers.size() && i < status.size(); ++i) {
        track_status_[model_->numbers[i]] = status[i];
        if (crc[i][0] != '\0') {
            track_crc_[model_->numbers[i]] = crc[i];
        }
    }
    update_rows();
    progress_->set_progress(0.42f);
    progress_text_->set_text("Ripping track 4");
    show_job(job_name(), "Track 4 of 8", 0.42f);
    disc_facts_ = "AccurateRip: the disc is in the database   CTDB: in the database   C2: yes";
    update_status_right();
}

/// Gives the model of the track table.
const ui::TableModel& MainWindow::track_model() const noexcept {
    return *model_;
}

/// Gives "Copy · " and the album title, or "Copy · Audio CD" when the album has no title.
std::string MainWindow::job_name() const {
    return "Copy · " + (album_.title.empty() ? std::string("Audio CD") : album_.title);
}

}  // namespace dc::dub::app
