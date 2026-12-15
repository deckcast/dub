// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "data_disc_page.hpp"

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <cstdio>
#include <set>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the item table.
enum Col : usize { kNumber, kName, kKind, kSize, kLocation, kColumnCount };

/// Gives the table columns.
std::vector<ui::Column> item_columns() {
    auto col = [](std::string title, f32 width, f32 flex, bool numeric) {
        ui::Column c;
        c.title = std::move(title);
        c.width = width;
        c.flex = flex;
        c.numeric = numeric;
        c.sortable = false;
        return c;
    };
    return {col("#", 44, 0, true), col("Name", 200, 1, false), col("Kind", 140, 0, false), col("Size", 110, 0, true),
            col("Location", 200, 1, false)};
}

/// The file systems of the list, in FileSystems order.
constexpr std::array<FileSystems, 5> kSystems{FileSystems::iso9660, FileSystems::iso9660_joliet,
                                              FileSystems::iso9660_joliet_udf, FileSystems::iso9660_udf,
                                              FileSystems::udf};

/// The texts of the file system list.
const std::vector<std::string>& system_names() {
    static const std::vector<std::string> names{"ISO 9660", "ISO 9660 + Joliet", "ISO 9660 + Joliet + UDF",
                                                "ISO 9660 + UDF", "UDF"};
    return names;
}

/// The UDF revisions of the list.
constexpr std::array<fs::UdfRevision, 6> kUdf{fs::UdfRevision::r1_02, fs::UdfRevision::r1_50, fs::UdfRevision::r2_00,
                                              fs::UdfRevision::r2_01, fs::UdfRevision::r2_50, fs::UdfRevision::r2_60};

/// Gives an index of a list, or the fallback when it is out of range.
usize clamp_index(int value, usize count, usize fallback) {
    return value >= 0 && static_cast<usize>(value) < count ? static_cast<usize>(value) : fallback;
}

/// Tells if the file systems have UDF.
bool has_udf(FileSystems systems) {
    return systems == FileSystems::iso9660_joliet_udf || systems == FileSystems::iso9660_udf ||
           systems == FileSystems::udf;
}

}  // namespace

/// Walks a folder with a recursive iterator that skips links and entries it cannot read.
DataItem measure_data_item(const std::filesystem::path& path) {
    DataItem item;
    item.path = path;
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec || !std::filesystem::exists(status)) {
        item.error = "Does not exist";
        return item;
    }
    if (std::filesystem::is_regular_file(status)) {
        item.files = 1;
        item.bytes = std::filesystem::file_size(path, ec);
        if (ec) {
            item.error = "Cannot read the size";
        }
        return item;
    }
    if (!std::filesystem::is_directory(status)) {
        item.error = "Not a file or a folder";
        return item;
    }
    item.folder = true;
    std::filesystem::recursive_directory_iterator it(path, std::filesystem::directory_options::none, ec);
    if (ec) {
        item.error = "Cannot read the folder";
        return item;
    }
    for (const std::filesystem::recursive_directory_iterator end; it != end; it.increment(ec)) {
        if (ec) {
            item.error = "Cannot read the folder";
            return item;
        }
        const auto entry_status = it->symlink_status(ec);
        if (!ec && std::filesystem::is_regular_file(entry_status)) {
            const u64 size = it->file_size(ec);
            if (!ec) {
                ++item.files;
                item.bytes += size;
            }
        }
    }
    return item;
}

/// Picks the unit from the size and writes one decimal from MB.
std::string data_size_text(u64 bytes) {
    char text[32];
    if (bytes < 1000) {
        std::snprintf(text, sizeof text, "%llu B", static_cast<unsigned long long>(bytes));
    } else if (bytes < 1'000'000) {
        std::snprintf(text, sizeof text, "%llu KB", static_cast<unsigned long long>((bytes + 500) / 1000));
    } else if (bytes < 1'000'000'000) {
        std::snprintf(text, sizeof text, "%.1f MB", static_cast<f64>(bytes) / 1e6);
    } else {
        std::snprintf(text, sizeof text, "%.2f GB", static_cast<f64>(bytes) / 1e9);
    }
    return text;
}

/// Keeps the references, makes the widgets and shows the empty list.
DataDiscPage::DataDiscPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : root_(root),
      shell_(shell),
      post_(std::move(post)),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    build();
    update_rows();
    update_space();
    set_state(State::idle);
}

/// Stops a build and waits for the worker.
DataDiscPage::~DataDiscPage() {
    cancel_ = true;
    wait_for_worker();
}

/// Lays out the page from the top: header, notices, summary, table, space, options, output, progress.
void DataDiscPage::build() {
    auto& page = shell_.page(Page::create_data);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    auto& title = header.emplace<ui::Label>("Build a data disc", ui::TextRole::heading);
    title.set_flex(1);
    add_button_ = &header.emplace<ui::Button>("Add files...");
    add_button_->on_click([this] { choose_files(); });
    folder_button_ = &header.emplace<ui::Button>("Add folder...");
    folder_button_->on_click([this] { choose_folder(); });
    remove_button_ = &header.emplace<ui::Button>("Remove");
    remove_button_->on_click([this] { remove_selected(); });
    clear_button_ = &header.emplace<ui::Button>("Clear");
    clear_button_->on_click([this] { clear(); });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    summary_label_ = &page.emplace<ui::Label>("", ui::TextRole::body);

    table_ = &page.emplace<ui::Table>(item_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);

    auto& space_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    space_row.set_align(ui::Align::center);
    std::vector<std::string> media;
    for (const auto& m : kDataMedia) {
        media.emplace_back(m.name);
    }
    medium_ = &space_row.emplace<ui::Dropdown>(media, clamp_index(settings_.data_media, kDataMedia.size(), 1));
    medium_->set_fixed_size({220, 0});
    medium_->on_change([this](usize i) { set_medium(i); });
    space_bar_ = &space_row.emplace<ui::ProgressBar>(0.0f);
    space_bar_->set_flex(1);
    space_label_ = &space_row.emplace<ui::Label>("", ui::TextRole::value);
    space_label_->set_fixed_size({300, 0});

    auto& options_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    options_row.set_align(ui::Align::center);
    label_field_ = &options_row.emplace<ui::TextField>("", "Volume label (automatic)");
    label_field_->set_fixed_size({220, 0});
    mp3_box_ = &options_row.emplace<ui::CheckBox>("MP3 disc", settings_.data_mp3);
    mp3_box_->on_change([this](bool on) { set_mp3(on); });
    systems_ =
        &options_row.emplace<ui::Dropdown>(system_names(), clamp_index(settings_.data_systems, kSystems.size(), 3));
    systems_->set_fixed_size({220, 0});
    systems_->on_change([this](usize i) { set_file_systems(i); });
    const std::vector<std::string> revisions{"UDF 1.02", "UDF 1.50", "UDF 2.00", "UDF 2.01", "UDF 2.50", "UDF 2.60"};
    udf_ = &options_row.emplace<ui::Dropdown>(revisions, clamp_index(settings_.data_udf, kUdf.size(), 0));
    udf_->set_fixed_size({120, 0});
    udf_->on_change([this](usize i) {
        settings_.data_udf = static_cast<int>(std::min<usize>(i, kUdf.size() - 1));
        start_plan();
    });
    header_button_ = &options_row.emplace<ui::Button>("Volume header...");
    header_button_->on_click([this] { edit_header(); });
    boot_button_ = &options_row.emplace<ui::Button>("Boot...");
    boot_button_->on_click([this] { edit_boot(); });
    overwrite_box_ = &options_row.emplace<ui::CheckBox>("Replace the image file", false);

    auto& output_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    output_row.set_align(ui::Align::center);
    output_field_ =
        &output_row.emplace<ui::TextField>(path_to_utf8(settings_.output_dir), "Image file (.iso), or a folder");
    output_field_->set_flex(1);
    output_button_ = &output_row.emplace<ui::Button>("Browse...");
    output_button_->on_click([this] { choose_output(); });
    cancel_button_ = &output_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    session_button_ = &output_row.emplace<ui::Button>("Add session...");
    session_button_->on_click([this] { start_session(); });
    burn_button_ = &output_row.emplace<ui::Button>("Build and burn");
    burn_button_->on_click([this] { start_build(true); });
    build_button_ = &output_row.emplace<ui::Button>("Build image", ui::ButtonKind::primary);
    build_button_->on_click([this] { start_build(false); });

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
}

/// Starts a job on a new worker thread, after the previous one ended.
void DataDiscPage::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Joins the worker thread.
void DataDiscPage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Puts the items, the label, the file systems, the UDF revision and the output into the settings.
DataBuildSettings DataDiscPage::make_settings() const {
    DataBuildSettings s;
    for (const auto& item : items_) {
        s.sources.push_back(item.path);
    }
    s.label = label_field_->text();
    s.systems = kSystems[clamp_index(settings_.data_systems, kSystems.size(), 3)];
    s.udf = kUdf[clamp_index(settings_.data_udf, kUdf.size(), 0)];
    s.output = path_from_utf8(output_field_->text());
    s.overwrite = overwrite_box_->checked();
    s.header = header_;
    if (!boot_.bios.empty()) {
        BootImage bios;
        bios.file = boot_.bios;
        bios.emulation = boot_.emulation;
        bios.info_table = boot_.info_table;
        s.boot.push_back(bios);
    }
    if (!boot_.efi.empty()) {
        BootImage efi;
        efi.file = boot_.efi;
        efi.platform = fs::BootPlatform::efi;
        s.boot.push_back(efi);
    }
    s.hybrid = boot_.hybrid;
    s.hybrid_code = boot_.hybrid_code;
    if (settings_.data_mp3) {
        apply_mp3_disc_preset(s);
    }
    return s;
}

/// A new session has ISO 9660 (and Joliet) only: the UDF of the list is left out.
void DataDiscPage::start_session() {
    if (!can_build() || !session_) {
        return;
    }
    DataBuildSettings s = make_settings();
    switch (s.systems) {
        case FileSystems::udf:
            show_notice(ui::NoticeKind::warning, "A new session needs ISO 9660",
                        "Select a list of file systems with ISO 9660. A new session cannot have UDF.");
            return;
        case FileSystems::iso9660_udf: s.systems = FileSystems::iso9660; break;
        case FileSystems::iso9660_joliet_udf: s.systems = FileSystems::iso9660_joliet; break;
        default: break;
    }
    s.hybrid = false;
    s.hybrid_code.clear();
    std::error_code ec;
    s.output = std::filesystem::temp_directory_path(ec) / "deckcast-dub-session.iso";
    s.overwrite = true;
    session_(std::move(s));
}

/// Measures each new item, then plans the image with the new list, on the worker thread.
void DataDiscPage::add_items(const std::vector<std::filesystem::path>& paths) {
    if (state_ != State::idle || paths.empty()) {
        return;
    }
    std::set<std::filesystem::path> known;
    for (const auto& item : items_) {
        known.insert(item.path);
    }
    DataBuildSettings settings = make_settings();
    set_state(State::reading);
    show_notice(ui::NoticeKind::info, "Reading the files", "Dub measures each file and folder.");
    run_worker([this, paths, known = std::move(known), settings = std::move(settings)]() mutable {
        std::vector<DataItem> items;
        for (const auto& p : paths) {
            if (known.insert(p).second) {
                items.push_back(measure_data_item(p));
                if (items.back().error.empty()) {
                    settings.sources.push_back(p);
                }
            }
        }
        Result<DataBuildReport> plan = Error{ErrorCode::invalid_argument, ""};
        if (!settings.sources.empty()) {
            plan = plan_data_image(settings);
        }
        post_([this, items = std::move(items), plan = std::move(plan)]() mutable {
            apply_items(std::move(items), std::move(plan));
        });
    });
}

/// Appends the items, keeps the plan, and tells about items that did not read.
void DataDiscPage::apply_items(std::vector<DataItem> items, Result<DataBuildReport> plan) {
    const usize first = items_.size();
    usize bad = 0;
    for (auto& item : items) {
        bad += item.error.empty() ? usize{0} : usize{1};
        items_.push_back(std::move(item));
    }
    report_.reset();
    update_rows();
    set_state(State::idle);
    if (bad > 0) {
        show_notice(ui::NoticeKind::warning,
                    std::to_string(bad) + (bad == 1 ? " item" : " items") + " could not be read",
                    "Remove them before you build the image. The Kind column gives the reason.");
    } else if (items_.size() == first) {
        show_notice(ui::NoticeKind::warning, "No new files", "These files and folders are in the list already.");
    } else {
        show_notice(ui::NoticeKind::info, "", "");
    }
    if (bad > 0) {
        after_ = AfterOpen::nothing;
        plan_.reset();
        plan_error_.clear();
        update_space();
    } else {
        apply_plan(std::move(plan));
    }
    if (first < items_.size()) {
        table_->preselect(first);
    }
}

/// Plans the image on the worker thread. An empty list, or an item that did not read, has no plan.
void DataDiscPage::start_plan() {
    if (state_ != State::idle) {
        return;
    }
    const bool bad =
        std::any_of(items_.begin(), items_.end(), [](const DataItem& item) { return !item.error.empty(); });
    if (items_.empty() || bad) {
        plan_.reset();
        plan_error_.clear();
        update_space();
        return;
    }
    DataBuildSettings settings = make_settings();
    set_state(State::planning);
    run_worker([this, settings = std::move(settings)] {
        auto plan = plan_data_image(settings);
        post_([this, plan = std::move(plan)]() mutable {
            set_state(State::idle);
            apply_plan(std::move(plan));
        });
    });
}

/// Clears the list, sets the options, and adds the folder. The after step runs in apply_plan().
void DataDiscPage::open_folder(const DataBuildSettings& settings, AfterOpen after) {
    if (state_ != State::idle) {
        return;
    }
    clear();
    set_label(settings.label);
    const auto system = std::find(kSystems.begin(), kSystems.end(), settings.systems);
    set_file_systems(static_cast<usize>(system - kSystems.begin()));
    set_udf(settings.udf);
    if (output_field_->text().empty()) {
        set_output(settings.output.empty() ? settings_.output_dir : settings.output);
    }
    after_ = after;
    add_items(settings.sources);
}

/// Selects the revision in the list and keeps it in the settings.
void DataDiscPage::set_udf(fs::UdfRevision revision) {
    const auto found = std::find(kUdf.begin(), kUdf.end(), revision);
    const usize i = found == kUdf.end() ? 0 : static_cast<usize>(found - kUdf.begin());
    settings_.data_udf = static_cast<int>(i);
    udf_->set_selected(i);
    start_plan();
}

/// Keeps the plan or its error, and shows the space. After open_folder(), it runs the after step.
void DataDiscPage::apply_plan(Result<DataBuildReport> plan) {
    const AfterOpen after = std::exchange(after_, AfterOpen::nothing);
    if (plan.ok()) {
        plan_ = std::move(plan).value();
        plan_error_.clear();
        show_mp3_issues();
    } else {
        plan_.reset();
        plan_error_ = items_.empty() ? std::string() : plan.error().message;
        if (!plan_error_.empty()) {
            show_notice(ui::NoticeKind::error, "The image cannot be built", plan_error_);
        }
    }
    update_space();
    set_state(state_);
    if (!plan_ || after == AfterOpen::nothing) {
        return;
    }
    if (after == AfterOpen::burn) {
        for (usize i = 0; i < kDataMedia.size(); ++i) {
            if (plan_->sectors <= kDataMedia[i].sectors) {
                set_medium(i);
                break;
            }
        }
        if (!fits()) {
            show_notice(ui::NoticeKind::error, "The image does not fit on a disc",
                        "The folder is larger than the largest disc of the list.");
            return;
        }
    }
    to_usb_ = after == AfterOpen::usb;
    start_build(after == AfterOpen::burn);
}

/// Selects the row in the table.
void DataDiscPage::select(usize index) {
    if (index < items_.size()) {
        table_->preselect(index);
    }
}

/// Removes the selected row and plans again.
void DataDiscPage::remove_selected() {
    if (state_ != State::idle) {
        return;
    }
    const auto rows = table_->selected_rows();
    if (rows.empty() || rows.front() >= items_.size()) {
        return;
    }
    const usize index = rows.front();
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(index));
    report_.reset();
    update_rows();
    if (!items_.empty()) {
        table_->preselect(std::min(index, items_.size() - 1));
    }
    show_notice(ui::NoticeKind::info, "", "");
    set_state(State::idle);
    start_plan();
}

/// Empties the list and the plan.
void DataDiscPage::clear() {
    if (state_ != State::idle) {
        return;
    }
    items_.clear();
    report_.reset();
    show_notice(ui::NoticeKind::info, "", "");
    update_rows();
    set_state(State::idle);
    start_plan();
}

/// Puts the label in the field.
void DataDiscPage::set_label(const std::string& label) {
    label_field_->set_text(label);
    relayout();
}

/// Keeps the file systems in the settings, enables the UDF list, and plans again.
void DataDiscPage::set_file_systems(usize index) {
    const usize i = std::min(index, kSystems.size() - 1);
    settings_.data_systems = static_cast<int>(i);
    systems_->set_selected(i);
    set_state(state_);
    start_plan();
}

/// Keeps the disc in the settings and shows the space again.
void DataDiscPage::set_medium(usize index) {
    const usize i = std::min(index, kDataMedia.size() - 1);
    settings_.data_media = static_cast<int>(i);
    medium_->set_selected(i);
    update_space();
    set_state(state_);
}

/// Keeps the choice in the settings, shows the file systems of the preset, and plans again.
void DataDiscPage::set_mp3(bool on) {
    settings_.data_mp3 = on;
    mp3_box_->set_checked(on);
    if (!on && mp3_notice_) {
        show_notice(ui::NoticeKind::info, "", "");
    }
    set_state(state_);
    start_plan();
}

/// Shows the MP3 issues of the plan as one warning: a line for each issue. A plan without issues removes the
/// warning of an earlier plan.
void DataDiscPage::show_mp3_issues() {
    if (plan_ && plan_->mp3 && !plan_->mp3->ok()) {
        std::string detail;
        for (const auto& issue : plan_->mp3->issues) {
            detail += (detail.empty() ? "" : "\n") + describe_mp3_issue(issue);
        }
        show_notice(ui::NoticeKind::warning, "Some MP3 players can have problems with this disc", detail);
        mp3_notice_ = true;
    } else if (mp3_notice_) {
        show_notice(ui::NoticeKind::info, "", "");
    }
}

/// Keeps the fields and plans again.
void DataDiscPage::set_header(const HeaderFields& header) {
    header_ = header;
    start_plan();
}

/// Keeps the boot settings and plans again, because the boot images take space.
void DataDiscPage::set_boot(const DataBootSettings& boot) {
    boot_ = boot;
    set_state(state_);
    start_plan();
}

/// Shows one row for each field of the header. OK checks the dates, then keeps the fields.
void DataDiscPage::edit_header() {
    if (state_ != State::idle) {
        return;
    }
    auto dialog = std::make_unique<ui::Dialog>("Volume header", 620.0F);
    auto& body = dialog->set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0f));
    struct TextRow {
        const char* name;
        std::string HeaderFields::*field;
    };
    static constexpr TextRow kTextRows[] = {
        {"System", &HeaderFields::system},
        {"Volume set", &HeaderFields::volume_set},
        {"Publisher", &HeaderFields::publisher},
        {"Data preparer", &HeaderFields::preparer},
        {"Application", &HeaderFields::application},
        {"Copyright file", &HeaderFields::copyright_file},
        {"Abstract file", &HeaderFields::abstract_file},
        {"Bibliographic file", &HeaderFields::bibliographic_file},
    };
    struct DateRow {
        const char* name;
        fs::DateTime HeaderFields::*field;
    };
    static constexpr DateRow kDateRows[] = {
        {"Created", &HeaderFields::created},
        {"Modified", &HeaderFields::modified},
        {"Expires", &HeaderFields::expires},
        {"Effective", &HeaderFields::effective},
    };
    const auto row = [&](const char* name, const std::string& text, const char* hint) -> ui::TextField& {
        auto& r = body.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
        r.set_align(ui::Align::center);
        r.emplace<ui::Label>(name, ui::TextRole::body).set_fixed_size({150, 0});
        auto& field = r.emplace<ui::TextField>(text, hint);
        field.set_flex(1);
        return field;
    };
    std::vector<ui::TextField*> texts;
    for (const auto& r : kTextRows) {
        texts.push_back(&row(r.name, header_.*r.field, "Default"));
    }
    std::vector<ui::TextField*> dates;
    for (const auto& r : kDateRows) {
        dates.push_back(
            &row(r.name, header_date_text(header_.*r.field),
                 r.field == &HeaderFields::expires ? "Never (YYYY-MM-DD HH:MM:SS)" : "Now (YYYY-MM-DD HH:MM:SS)"));
    }
    auto& error = body.emplace<ui::Label>("", ui::TextRole::caption);
    error.set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_checked_button(
        "OK",
        [this, texts, dates, &error] {
            HeaderFields h;
            for (usize i = 0; i < texts.size(); ++i) {
                h.*kTextRows[i].field = texts[i]->text();
            }
            for (usize i = 0; i < dates.size(); ++i) {
                auto date = parse_header_date(dates[i]->text());
                if (!date.ok()) {
                    error.set_text(std::string(kDateRows[i].name) + ": " + date.error().message);
                    relayout();
                    return false;
                }
                h.*kDateRows[i].field = date.value();
            }
            set_header(h);
            return true;
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Shows the BIOS image, its emulation and table, the UEFI image, and the hybrid table. OK keeps them.
void DataDiscPage::edit_boot() {
    if (state_ != State::idle) {
        return;
    }
    auto dialog = std::make_unique<ui::Dialog>("Boot images (El Torito)", 640.0F);
    auto& body = dialog->set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0f));
    const auto file_row = [&](const char* name, const std::filesystem::path& file, const char* hint) -> ui::TextField& {
        auto& r = body.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
        r.set_align(ui::Align::center);
        r.emplace<ui::Label>(name, ui::TextRole::body).set_fixed_size({150, 0});
        auto& field = r.emplace<ui::TextField>(path_to_utf8(file), hint);
        field.set_flex(1);
        return field;
    };
    auto& bios = file_row("BIOS image", boot_.bios, "None, for example isolinux.bin");
    auto& emulation_row = body.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    emulation_row.set_align(ui::Align::center);
    emulation_row.emplace<ui::Label>("BIOS emulation", ui::TextRole::body).set_fixed_size({150, 0});
    constexpr std::array<fs::BootEmulation, 5> kEmulations{
        fs::BootEmulation::none, fs::BootEmulation::floppy_1_2, fs::BootEmulation::floppy_1_44,
        fs::BootEmulation::floppy_2_88, fs::BootEmulation::hard_disk};
    usize current = 0;
    for (usize i = 0; i < kEmulations.size(); ++i) {
        current = kEmulations[i] == boot_.emulation ? i : current;
    }
    auto& emulation = emulation_row.emplace<ui::Dropdown>(
        std::vector<std::string>{"None", "1.2 MB floppy", "1.44 MB floppy", "2.88 MB floppy", "Hard disk"}, current);
    emulation.set_fixed_size({200, 0});
    auto& table = body.emplace<ui::CheckBox>("Write the boot information table (ISOLINUX)", boot_.info_table);
    auto& efi = file_row("UEFI image", boot_.efi, "None, for example efiboot.img");
    auto& hybrid = body.emplace<ui::CheckBox>("Also boot from a USB drive (hybrid partition table)", boot_.hybrid);
    auto& code = file_row("Hybrid BIOS code", boot_.hybrid_code, "None, for example isohdpfx.bin");
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_checked_button(
        "OK",
        [this, &bios, &emulation, &table, &efi, &hybrid, &code, kEmulations] {
            DataBootSettings b;
            b.bios = path_from_utf8(bios.text());
            b.emulation = kEmulations[std::min(emulation.selected(), kEmulations.size() - 1)];
            b.info_table = table.checked();
            b.efi = path_from_utf8(efi.text());
            b.hybrid_code = path_from_utf8(code.text());
            b.hybrid = hybrid.checked() || !b.hybrid_code.empty();
            set_boot(b);
            return true;
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Puts the image file or the folder in the field.
void DataDiscPage::set_output(const std::filesystem::path& output) {
    output_field_->set_text(path_to_utf8(output));
    relayout();
}

/// Tells if the planned sectors fit on the chosen disc.
bool DataDiscPage::fits() const noexcept {
    return plan_.has_value() &&
           plan_->sectors <= kDataMedia[clamp_index(settings_.data_media, kDataMedia.size(), 1)].sectors;
}

/// Tells if a build can start: the list has items, the plan worked, and the image fits on the disc for a burn.
bool DataDiscPage::can_build() const noexcept {
    return state_ == State::idle && !items_.empty() && plan_.has_value();
}

/// Checks the settings and builds the image on the worker thread.
void DataDiscPage::start_build(bool burn) {
    if (!can_build() || (burn && !fits())) {
        return;
    }
    DataBuildSettings settings = make_settings();
    if (settings.output.empty()) {
        show_notice(ui::NoticeKind::warning, "Choose the image file",
                    "Give an .iso file, or a folder for a file with the name of the label.");
        return;
    }
    report_.reset();
    set_state(State::building);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Building");
    auto progress = [this](f64 fraction) {
        post_([this, fraction] {
            if (state_ != State::building) {
                return;
            }
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text("Building: " + std::to_string(static_cast<int>(fraction * 100.0)) + " %");
            shell_.set_job("Data disc", "Building the image", static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
    shell_.set_job("Data disc", "Starting", 0.0f);
    run_worker([this, settings = std::move(settings), progress, burn] {
        auto report = build_data_image(settings, progress, &cancel_);
        post_([this, report = std::move(report), burn]() mutable { apply_report(std::move(report), burn); });
    });
}

/// Asks the worker to stop at the next read.
void DataDiscPage::cancel() {
    if (state_ == State::building) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Shows the image and its size, or the error. With burn, gives the image to the burn page.
void DataDiscPage::apply_report(Result<DataBuildReport> report, bool burn) {
    shell_.set_job("", "", 0.0f);
    set_state(State::idle);
    if (!report.ok()) {
        to_usb_ = false;
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        const bool cancelled = cancel_ && report.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The build was cancelled" : "The image could not be built", report.error().message);
        return;
    }
    report_ = std::move(report).value();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    show_notice(ui::NoticeKind::success,
                "Image \"" + report_->label + "\" built: " + std::to_string(report_->files) + " files, " +
                    data_size_text(report_->sectors * 2048),
                path_to_utf8(report_->image));
    if (burn && burn_) {
        burn_(report_->image);
    } else if (std::exchange(to_usb_, false) && usb_) {
        usb_(report_->image);
    }
}

/// Makes one row for each item, and the summary line.
void DataDiscPage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    u64 files = 0;
    u64 bytes = 0;
    for (usize i = 0; i < items_.size(); ++i) {
        const auto& item = items_[i];
        std::vector<std::string> row(kColumnCount);
        row[kNumber] = std::to_string(i + 1);
        row[kName] = path_to_utf8(item.path.filename());
        if (!item.error.empty()) {
            row[kKind] = item.error;
        } else if (item.folder) {
            row[kKind] = "Folder, " + std::to_string(item.files) + (item.files == 1 ? " file" : " files");
        } else {
            row[kKind] = "File";
        }
        row[kSize] = item.error.empty() ? data_size_text(item.bytes) : "";
        row[kLocation] = path_to_utf8(item.path.parent_path());
        files += item.files;
        bytes += item.bytes;
        rows.push_back(std::move(row));
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    if (items_.empty()) {
        summary_label_->set_text(
            "Add files and folders. One folder alone gives its contents to the disc, and its "
            "name becomes the label.");
    } else {
        summary_label_->set_text(std::to_string(items_.size()) + (items_.size() == 1 ? " item, " : " items, ") +
                                 std::to_string(files) + (files == 1 ? " file, " : " files, ") + data_size_text(bytes));
    }
    root_.context().invalidate();
}

/// Gives the size of the plan against the disc, or why there is no plan.
std::string DataDiscPage::space_text() const {
    const DataMedium& m = kDataMedia[clamp_index(settings_.data_media, kDataMedia.size(), 1)];
    if (state_ == State::planning || state_ == State::reading) {
        return "Measuring...";
    }
    if (!plan_) {
        return items_.empty() ? "Empty" : "Unknown";
    }
    const u64 used = plan_->sectors * 2048;
    const u64 free = m.sectors * 2048;
    if (plan_->sectors > m.sectors) {
        return data_size_text(used) + ": " + data_size_text(used - free) + " too large";
    }
    return data_size_text(used) + " of " + data_size_text(free) + ", " + data_size_text(free - used) + " free";
}

/// Fills the space bar with the part of the disc that the plan uses.
void DataDiscPage::update_space() {
    const DataMedium& m = kDataMedia[clamp_index(settings_.data_media, kDataMedia.size(), 1)];
    const f64 used = plan_ ? static_cast<f64>(plan_->sectors) / static_cast<f64>(m.sectors) : 0.0;
    space_bar_->set_progress(static_cast<f32>(std::min(used, 1.0)));
    space_label_->set_text(space_text());
    if (plan_ && !fits()) {
        show_notice(ui::NoticeKind::warning, "The files do not fit on a " + std::string(m.name),
                    "Choose a larger disc, or remove files. Dub can still build the image file.");
    } else if (notice_text().rfind("The files do not fit", 0) == 0) {
        show_notice(ui::NoticeKind::info, "", "");
    }
    relayout();
}

/// Keeps the state and enables the controls that fit it.
void DataDiscPage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::idle;
    add_button_->set_enabled(idle);
    folder_button_->set_enabled(idle);
    remove_button_->set_enabled(idle && !items_.empty());
    clear_button_->set_enabled(idle && !items_.empty());
    label_field_->set_enabled(idle);
    const bool mp3 = settings_.data_mp3;
    mp3_box_->set_enabled(idle);
    systems_->set_enabled(idle && !mp3);
    const auto joliet = std::find(kSystems.begin(), kSystems.end(), FileSystems::iso9660_joliet);
    systems_->set_selected(mp3 ? static_cast<usize>(joliet - kSystems.begin())
                               : clamp_index(settings_.data_systems, kSystems.size(), 3));
    udf_->set_enabled(idle && !mp3 && has_udf(kSystems[clamp_index(settings_.data_systems, kSystems.size(), 3)]));
    medium_->set_enabled(idle);
    header_button_->set_enabled(idle);
    boot_button_->set_enabled(idle && !mp3);
    boot_button_->set_text(boot_.bootable() ? "Boot: on..." : "Boot...");
    overwrite_box_->set_enabled(idle);
    output_field_->set_enabled(idle);
    output_button_->set_enabled(idle);
    cancel_button_->set_enabled(state == State::building);
    build_button_->set_enabled(can_build());
    burn_button_->set_enabled(can_build() && fits());
    session_button_->set_enabled(can_build() && !mp3);  // MP3 players read one closed session.
    space_label_->set_text(space_text());
    relayout();
}

/// Shows the notice of the kind with the text, and hides the others.
void DataDiscPage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
    mp3_notice_ = false;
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
std::string DataDiscPage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Shows the file dialog for files (more than one), then adds them.
void DataDiscPage::choose_files() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.multiple = true;
    options.title = "Add files";
    options.filters = {{"All files", {"*"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen) {
            add_items(result.paths);
        }
    });
}

/// Shows the folder dialog, then adds the folder.
void DataDiscPage::choose_folder() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Add a folder";
    options.accept_label = "Add this folder";
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The folder dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen) {
            add_items(result.paths);
        }
    });
}

/// Shows the save dialog for the image file, then puts it in the field.
void DataDiscPage::choose_output() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Save the data image";
    const bool udf_alone = kSystems[clamp_index(settings_.data_systems, kSystems.size(), 3)] == FileSystems::udf;
    options.filters = {{"Data images", {udf_alone ? "*.udf" : "*.iso"}}};
    const auto current = path_from_utf8(output_field_->text());
    std::error_code ec;
    if (std::filesystem::is_directory(current, ec)) {
        options.folder = current;
    } else {
        options.folder = current.parent_path();
        options.file_name = path_to_utf8(current.filename());
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        set_output(result.paths.front());
    });
}

/// Asks for a layout and a repaint.
void DataDiscPage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
