// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "sacd_master_page.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/sacd/project_file.hpp>

#include <algorithm>
#include <cstdio>
#include <utility>

namespace dc::dub::app {
namespace {

/// The file filter of SACD projects.
const std::vector<ui::FileFilter>& project_filter() {
    static const std::vector<ui::FileFilter> f{{"SACD projects", {"*.dubsacd"}}};
    return f;
}

/// Gives the columns of the track table.
std::vector<ui::Column> track_columns() {
    return {table_column("#", 40, 0, true), table_column("Start", 90, 0, true), table_column("Length", 90, 0, true),
            table_column("Title", 200, 2),  table_column("Performer", 140, 1),  table_column("ISRC", 120, 0),
            table_column("Edits", 150, 1),  table_column("File", 200, 2)};
}

/// Gives the columns of the issue table.
std::vector<ui::Column> issue_columns() {
    return {table_column("Level", 80, 0), table_column("Problem", 500, 1)};
}

/// Gives the gain and the fades of a clip in a few words, or an empty text when it has none.
std::string edits_text(const sacd::Clip& clip) {
    std::string out;
    if (clip.gain_db != 0.0F) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%+.1f dB", static_cast<double>(clip.gain_db));
        out = buf;
    }
    if (clip.fade_in > 0) {
        out += (out.empty() ? "" : ", ") + std::string("in ") + sacd::format_timecode(clip.fade_in);
    }
    if (clip.fade_out > 0) {
        out += (out.empty() ? "" : ", ") + std::string("out ") + sacd::format_timecode(clip.fade_out);
    }
    return out;
}

/// Reads a gain in dB from text: -60 to 20, or no value.
std::optional<f32> parse_gain(const std::string& text) {
    if (text.empty()) {
        return 0.0F;
    }
    try {
        usize used = 0;
        const f32 v = std::stof(text, &used);
        if (used != text.size() || v < -60.0F || v > 20.0F) {
            return std::nullopt;
        }
        return v;
    } catch (...) {
        return std::nullopt;
    }
}

}  // namespace

/// Keeps the settings, builds the widgets and starts with a new project.
SacdMasterPage::SacdMasterPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : PageBase(root, shell, std::move(post)),
      settings_(settings),
      tracks_(std::make_shared<ui::StringTableModel>()),
      issues_(std::make_shared<ui::StringTableModel>()) {
    build();
    new_project("SACD");
}

/// Stops the worker before the members go.
SacdMasterPage::~SacdMasterPage() {
    stop_worker();
}

/// Lays out the page: the header, the notices, the album and area rows, the tracks, the track editor, the issues and
/// the progress.
void SacdMasterPage::build() {
    auto& page = shell_.page(Page::create_sacd);
    page.set_gap(10.0f);
    build_header(page);
    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }
    build_album(page);
    track_table_ = &page.emplace<ui::Table>(track_columns(), tracks_, ui::SelectionMode::single);
    track_table_->set_flex(2);
    track_table_->set_grid_lines(ui::GridLines::both);
    track_table_->on_selection_change([this] {
        if (syncing_) {
            return;
        }
        const auto rows = track_table_->selected_rows();
        if (!rows.empty()) {
            select_track(rows.front());
        }
    });
    build_track_editor(page);
    issue_table_ = &page.emplace<ui::Table>(issue_columns(), issues_, ui::SelectionMode::single);
    issue_table_->set_flex(1);

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
    cancel_button_ = &progress_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
}

/// Makes the file buttons, Add files, Check and Make master.
void SacdMasterPage::build_header(ui::Stack& page) {
    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("SACD master", ui::TextRole::heading);
    header.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    auto& new_button = header.emplace<ui::Button>("New");
    new_button.on_click([this] { new_project("SACD"); });
    auto& open_button = header.emplace<ui::Button>("Open...");
    open_button.on_click([this] {
        choose_files(false, false, "Open an SACD project", project_filter(),
                     [this](std::vector<std::filesystem::path> files) { (void)open(files.front()); });
    });
    auto& save_button = header.emplace<ui::Button>("Save");
    save_button.on_click([this] {
        if (!file_.empty()) {
            (void)save(file_);
            return;
        }
        choose_files(true, false, "Save the SACD project", project_filter(),
                     [this](std::vector<std::filesystem::path> files) { (void)save(files.front()); });
    });
    auto& save_as_button = header.emplace<ui::Button>("Save as...");
    save_as_button.on_click([this] {
        choose_files(true, false, "Save the SACD project", project_filter(),
                     [this](std::vector<std::filesystem::path> files) { (void)save(files.front()); });
    });
    auto& add_button = header.emplace<ui::Button>("Add files...");
    add_button.on_click([this] {
        choose_files(false, true, "Add DSD or PCM files",
                     {{"Audio files", {"*.dsf", "*.dff", "*.dsdiff", "*.wav", "*.flac", "*.aif", "*.aiff", "*.w64"}},
                      {"All files", {"*"}}},
                     [this](std::vector<std::filesystem::path> files) { add_files(std::move(files)); });
    });
    auto& check_button = header.emplace<ui::Button>("Check");
    check_button.on_click([this] { run_check(); });
    master_button_ = &header.emplace<ui::Button>("Make master...", ui::ButtonKind::primary);
    /// Asks for the output and starts the job.
    master_button_->on_click([this] {
        const std::string name =
            (disc().image_name.empty() ? std::string("master") : disc().image_name) + (multichannel_ ? "_MC" : "_ST");
        choose_files(
            true, false, "Save the DSDIFF Edited Master", {{"DSDIFF files", {"*.dff"}}},
            [this](std::vector<std::filesystem::path> files) { make_master(files.front()); }, name + ".dff");
    });
    image_button_ = &header.emplace<ui::Button>("Make SACD image...");
    /// Asks for the output and starts the job.
    image_button_->on_click([this] {
        choose_files(
            true, false, "Save the SACD disc image", {{"Disc images", {"*.iso"}}},
            [this](std::vector<std::filesystem::path> files) { make_image(files.front()); },
            (disc().image_name.empty() ? std::string("SACD") : disc().image_name) + ".iso");
    });
    cd_button_ = &header.emplace<ui::Button>("Make CD layer...");
    /// Asks for the output and starts the job.
    cd_button_->on_click([this] {
        ui::FileDialogOptions options;
        options.mode = ui::FileDialogMode::folder;
        options.title = "Choose the folder of the CD layer";
        options.folder = file_.empty() ? settings_.output_dir : file_.parent_path();
        /// Makes the CD layer in the chosen folder, with the DDP fileset in its DDP folder.
        ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
            if (result.status == ui::FileDialogStatus::failed) {
                show_notice(ui::NoticeKind::error, "The folder dialog failed", result.message);
            }
            if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
                CdLayerSettings layer;
                layer.output_dir = result.paths.front();
                layer.ddp_dir = result.paths.front() / "DDP";
                make_cd_layer(std::move(layer));
            }
        });
    });
    dvd_button_ = &header.emplace<ui::Button>("Make audio DVD...");
    /// Asks for the image file and starts the job.
    dvd_button_->on_click([this] {
        choose_files(
            true, false, "Save the SA-CD audio DVD image", {{"Disc images", {"*.iso"}}},
            [this](std::vector<std::filesystem::path> files) {
                /// Writes the DSF files next to the image, in a folder with the name of the image.
                AudioDvdSettings dvd;
                dvd.iso = files.front();
                dvd.output_dir = files.front().parent_path() / files.front().stem();
                make_audio_dvd(std::move(dvd));
            },
            (disc().image_name.empty() ? std::string("SACD") : disc().image_name) + "_DVD.iso");
    });
    edit_controls_.insert(edit_controls_.end(),
                          {&new_button, &open_button, &save_button, &save_as_button, &add_button, &check_button});
}

/// Makes the album fields and the area choice.
void SacdMasterPage::build_album(ui::Stack& page) {
    auto& album = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    album.set_align(ui::Align::center);
    title_field_ = &album.emplace<ui::TextField>("", "Album title");
    title_field_->set_flex(2);
    artist_field_ = &album.emplace<ui::TextField>("", "Album artist");
    artist_field_->set_flex(2);
    image_field_ = &album.emplace<ui::TextField>("", "Disc image name (A-Z, 0-9 and _)");
    image_field_->set_flex(1);
    const auto album_changed = [this](const std::string&) {
        /// Puts the three fields into the project.
        if (!syncing_) {
            set_album(title_field_->text(), artist_field_->text(), image_field_->text());
        }
    };
    title_field_->on_change(album_changed);
    artist_field_->on_change(album_changed);
    image_field_->on_change(album_changed);

    auto& areas = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    areas.set_align(ui::Align::center);
    area_choice_ = &areas.emplace<ui::SegmentedControl>(std::vector<std::string>{"Stereo", "Multi-channel"}, 0);
    area_choice_->set_fixed_size({240, 0});
    area_choice_->on_change([this](int i) {
        if (!syncing_) {
            choose_area(i == 1);
        }
    });
    multichannel_list_ = &areas.emplace<ui::Dropdown>(
        std::vector<std::string>{"No multi-channel area", "5 channels", "6 channels (with LFE)"});
    multichannel_list_->set_fixed_size({220, 0});
    multichannel_list_->on_change([this](usize i) {
        if (!syncing_) {
            set_multichannel_channels(i == 0 ? 0U : (i == 1 ? 5U : 6U));
        }
    });
    area_label_ = &areas.emplace<ui::Label>("", ui::TextRole::caption);
    area_label_->set_flex(1);
    edit_controls_.insert(edit_controls_.end(),
                          {title_field_, artist_field_, image_field_, area_choice_, multichannel_list_});
}

/// Makes the fields of the selected track and the buttons that move and remove it.
void SacdMasterPage::build_track_editor(ui::Stack& page) {
    auto& row = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    row.set_align(ui::Align::center);
    track_title_ = &row.emplace<ui::TextField>("", "Track title");
    track_title_->set_flex(2);
    track_performer_ = &row.emplace<ui::TextField>("", "Performer");
    track_performer_->set_flex(1);
    track_isrc_ = &row.emplace<ui::TextField>("", "ISRC");
    track_isrc_->set_fixed_size({130, 0});
    const auto text_changed = [this](const std::string&) {
        /// Puts the text fields into the selected track.
        if (!syncing_) {
            set_track_text(track_title_->text(), track_performer_->text(), track_isrc_->text());
        }
    };
    track_title_->on_change(text_changed);
    track_performer_->on_change(text_changed);
    track_isrc_->on_change(text_changed);
    gain_field_ = &row.emplace<ui::TextField>("", "Gain dB");
    gain_field_->set_fixed_size({80, 0});
    fade_in_field_ = &row.emplace<ui::TextField>("", "Fade in");
    fade_in_field_->set_fixed_size({100, 0});
    fade_out_field_ = &row.emplace<ui::TextField>("", "Fade out");
    fade_out_field_->set_fixed_size({100, 0});
    const auto edits_changed = [this](const std::string&) {
        /// Puts the gain and the fades into the clip when all three fields are good.
        if (syncing_) {
            return;
        }
        const auto gain = parse_gain(gain_field_->text());
        const auto in =
            fade_in_field_->text().empty() ? std::optional<u64>(0) : sacd::parse_timecode(fade_in_field_->text());
        const auto out =
            fade_out_field_->text().empty() ? std::optional<u64>(0) : sacd::parse_timecode(fade_out_field_->text());
        if (gain && in && out) {
            set_clip_edits(*gain, *in, *out);
        }
    };
    gain_field_->on_change(edits_changed);
    fade_in_field_->on_change(edits_changed);
    fade_out_field_->on_change(edits_changed);
    up_button_ = &row.emplace<ui::Button>("Up");
    up_button_->on_click([this] { move_track(-1); });
    down_button_ = &row.emplace<ui::Button>("Down");
    down_button_->on_click([this] { move_track(1); });
    remove_button_ = &row.emplace<ui::Button>("Remove");
    remove_button_->on_click([this] { remove_track(); });
}

/// Gives the first disc.
sacd::Disc& SacdMasterPage::disc() noexcept {
    return project_.discs.front();
}

/// Gives the shown area of the first disc.
sacd::Area* SacdMasterPage::area() noexcept {
    return dsd_area(disc(), multichannel_);
}

/// Gives the shown area of the first disc.
const sacd::Area* SacdMasterPage::area() const noexcept {
    const auto& d = project_.discs.front();
    const auto& a = multichannel_ ? d.multichannel : d.stereo;
    return a ? &*a : nullptr;
}

/// Makes a new project and shows its stereo area.
void SacdMasterPage::new_project(const std::string& title) {
    if (state_ != State::ready) {
        return;
    }
    project_ = sacd::new_project(title);
    file_.clear();
    multichannel_ = false;
    selected_.reset();
    issue_list_.clear();
    report_.reset();
    show_notice(ui::NoticeKind::info, "", "");
    refresh();
}

/// Reads the project file and shows its first disc.
Result<void> SacdMasterPage::open(const std::filesystem::path& file) {
    auto read = sacd::read_project(file);
    if (read.ok() && read.value().discs.empty()) {
        read = fail(ErrorCode::parse, "The project has no disc.");
    }
    if (!read.ok()) {
        show_notice(ui::NoticeKind::error, "The SACD project could not be opened", read.error().message);
        return read.error();
    }
    project_ = std::move(read.value());
    file_ = file;
    multichannel_ = !project_.discs.front().stereo && project_.discs.front().multichannel;
    selected_.reset();
    issue_list_.clear();
    report_.reset();
    show_notice(ui::NoticeKind::info, "", "");
    refresh();
    return {};
}

/// Writes the project file.
Result<void> SacdMasterPage::save(const std::filesystem::path& file) {
    if (auto r = sacd::write_project(file, project_); !r.ok()) {
        show_notice(ui::NoticeKind::error, "The SACD project could not be saved", r.error().message);
        return r.error();
    }
    file_ = file;
    show_notice(ui::NoticeKind::success, "Saved", path_to_utf8(file));
    return {};
}

/// Probes the files on the worker thread with a copy of the project, then takes the copy.
void SacdMasterPage::add_files(std::vector<std::filesystem::path> files) {
    if (state_ != State::ready || files.empty()) {
        return;
    }
    if (area() == nullptr) {
        choose_area(multichannel_);
    }
    state_ = State::adding;
    progress_text_->set_text("Reading the files");
    update_controls();
    run_worker([this, files = std::move(files), copy = project_, mc = multichannel_]() mutable {
        auto* a = dsd_area(copy.discs.front(), mc);
        auto r = add_dsd_files(copy, *a, files);
        Result<sacd::Project> result = r.ok() ? Result<sacd::Project>(std::move(copy)) : r.error();
        post_([this, result = std::move(result), n = files.size()]() mutable { finish_add(std::move(result), n); });
    });
}

/// Takes the project with the new tracks, or shows the error.
void SacdMasterPage::finish_add(Result<sacd::Project> result, usize added) {
    state_ = State::ready;
    progress_text_->set_text("");
    if (!result.ok()) {
        show_notice(ui::NoticeKind::error, "The files could not be added", result.error().message);
        update_controls();
        return;
    }
    project_ = std::move(result.value());
    show_notice(ui::NoticeKind::success, "Added " + std::to_string(added) + " file(s)", "");
    refresh();
}

/// Shows the area, and makes it when the disc does not have it.
void SacdMasterPage::choose_area(bool multichannel) {
    if (state_ != State::ready) {
        return;
    }
    multichannel_ = multichannel;
    auto& d = disc();
    if (multichannel && !d.multichannel) {
        sacd::Area a;
        a.kind = sacd::AreaKind::six;
        d.multichannel = a;
    } else if (!multichannel && !d.stereo) {
        d.stereo = sacd::Area{};
    }
    selected_.reset();
    refresh();
}

/// Removes the multi-channel area or sets its kind and the channel groups of its tracks.
void SacdMasterPage::set_multichannel_channels(u32 channels) {
    if (state_ != State::ready) {
        return;
    }
    auto& d = disc();
    if (channels == 0) {
        d.multichannel.reset();
        if (!d.stereo) {
            d.stereo = sacd::Area{};
        }
        multichannel_ = false;
    } else {
        if (!d.multichannel) {
            d.multichannel = sacd::Area{};
        }
        d.multichannel->kind = channels == 5 ? sacd::AreaKind::five : sacd::AreaKind::six;
        for (auto& t : d.multichannel->tracks) {
            t.groups = sacd::area_groups(d.multichannel->kind);
        }
    }
    selected_.reset();
    refresh();
}

/// Sets the album title and artist in channel 1 and the image name of the disc.
void SacdMasterPage::set_album(const std::string& title, const std::string& artist, const std::string& image_name) {
    sacd::set_text(project_.texts, 0, sacd::TextType::title, title);
    sacd::set_text(project_.texts, 0, sacd::TextType::performer, artist);
    disc().image_name = image_name;
}

/// Keeps the selection and shows the track in the editor.
void SacdMasterPage::select_track(usize index) {
    const auto* a = area();
    if (a == nullptr || index >= a->tracks.size()) {
        return;
    }
    selected_ = index;
    syncing_ = true;
    track_table_->select(root_.context(), index);
    syncing_ = false;
    refresh_editor();
    update_controls();
}

/// Sets the text items of channel 1 and the ISRC, then shows the row again.
void SacdMasterPage::set_track_text(const std::string& title, const std::string& performer, const std::string& isrc) {
    auto* a = area();
    if (a == nullptr || !selected_ || *selected_ >= a->tracks.size()) {
        return;
    }
    auto& t = a->tracks[*selected_];
    sacd::set_text(t.texts, 0, sacd::TextType::title, title);
    sacd::set_text(t.texts, 0, sacd::TextType::performer, performer);
    t.isrc = isrc;
    refresh();
}

/// Sets the gain and the fades of the clip with the number of the selected track.
void SacdMasterPage::set_clip_edits(f32 gain_db, u64 fade_in, u64 fade_out) {
    auto* a = area();
    if (a == nullptr || !selected_ || *selected_ >= a->clips.size()) {
        return;
    }
    auto& c = a->clips[*selected_];
    c.gain_db = gain_db;
    c.fade_in = fade_in;
    c.fade_out = fade_out;
    refresh();
}

/// Swaps the track and its clip with the next or the previous one, then puts the tracks on the clips again.
void SacdMasterPage::move_track(int step) {
    auto* a = area();
    if (state_ != State::ready || a == nullptr || !selected_ || a->tracks.size() != a->clips.size()) {
        return;
    }
    const auto from = *selected_;
    const auto to = static_cast<usize>(static_cast<std::ptrdiff_t>(from) + step);
    if (to >= a->tracks.size()) {
        return;
    }
    std::swap(a->clips[from], a->clips[to]);
    std::swap(a->tracks[from], a->tracks[to]);
    sacd::tracks_from_clips(project_, *a);
    selected_ = to;
    refresh();
}

/// Removes the track and the clip with the same number, then puts the tracks on the clips again.
void SacdMasterPage::remove_track() {
    auto* a = area();
    if (state_ != State::ready || a == nullptr || !selected_ || a->tracks.size() != a->clips.size()) {
        return;
    }
    const auto at = static_cast<std::ptrdiff_t>(*selected_);
    a->clips.erase(a->clips.begin() + at);
    a->tracks.erase(a->tracks.begin() + at);
    sacd::tracks_from_clips(project_, *a);
    selected_.reset();
    if (!a->tracks.empty()) {
        selected_ = std::min(static_cast<usize>(at), a->tracks.size() - 1);
    }
    refresh();
}

/// Checks the project with the probe of Dub and fills the issue table.
void SacdMasterPage::run_check() {
    issue_list_ = check_dsd_project(project_);
    std::vector<std::vector<std::string>> rows;
    for (const auto& i : issue_list_) {
        rows.push_back({i.severity == sacd::Severity::error ? "Error" : "Warning", i.message});
    }
    issues_->set_rows(std::move(rows));
    if (issue_list_.empty()) {
        show_notice(ui::NoticeKind::success, "No problems", "The project passes the rules check.");
    } else if (sacd::has_errors(issue_list_)) {
        show_notice(ui::NoticeKind::error, "The project has errors", "See the list under the tracks.");
    } else {
        show_notice(ui::NoticeKind::warning, "The project has warnings", "See the list under the tracks.");
    }
    relayout();
}

/// Starts the job: sets the state and the progress row, runs the job on the worker thread and shows its result.
template <class Value, class Job, class Done>
void SacdMasterPage::start_output(const std::string& what, const std::string& target, Job job, Done done) {
    state_ = State::mastering;
    progress_->set_progress(0.0f);
    progress_text_->set_text("Rendering");
    show_notice(ui::NoticeKind::info, "Making the " + what, target);
    update_controls();
    run_worker([this, what, copy = project_, job = std::move(job), done = std::move(done)]() mutable {
        /// Sends the part done to the UI thread.
        auto progress = [this](u64 part_done, u64 total) {
            const f32 part = total == 0 ? 1.0f : static_cast<f32>(part_done) / static_cast<f32>(total);
            post_([this, part] { progress_->set_progress(part); });
        };
        Result<Value> result = job(copy, progress, &cancel_);
        /// Shows the result on the UI thread.
        post_([this, what, result = std::move(result), done = std::move(done)]() mutable {
            state_ = State::ready;
            if (!result.ok()) {
                const bool cancelled = result.error().code == ErrorCode::conflict && cancel_.load();
                progress_->set_progress(0.0f);
                progress_text_->set_text("");
                show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                            cancelled ? "The " + what + " was cancelled" : "The " + what + " could not be made",
                            result.error().message);
            } else {
                progress_->set_progress(1.0f);
                progress_text_->set_text("Done");
                const auto [title, detail] = done(std::move(result.value()));
                show_notice(ui::NoticeKind::success, title, detail);
            }
            update_controls();
        });
    });
}

/// Renders the shown area into the file on the worker thread, with a copy of the project.
void SacdMasterPage::make_master(const std::filesystem::path& file) {
    if (!can_master()) {
        return;
    }
    report_.reset();
    start_output<DsdMasterReport>(
        "master", path_to_utf8(file),
        /// Writes the master of the shown area of the copy.
        [file, mc = multichannel_](const sacd::Project& copy, const sacd::RenderProgressFn& progress,
                                   const std::atomic<bool>* cancel) {
            const auto& d = copy.discs.front();
            return write_dsd_master(copy, d, mc ? *d.multichannel : *d.stereo, file, progress, cancel);
        },
        /// Keeps the report and gives the notice.
        [this, file](DsdMasterReport report) {
            report_ = std::move(report);
            const auto& r = report_->render;
            char detail[160];
            std::snprintf(detail, sizeof detail, "%s, %llu track(s), %.1f MB, %llu clip(s) with no gain or fades.",
                          sacd::format_timecode(r.frames).c_str(),
                          static_cast<unsigned long long>(area()->tracks.size()),
                          static_cast<double>(report_->bytes) / 1e6, static_cast<unsigned long long>(r.kept_clips));
            return std::pair<std::string, std::string>{"Made " + path_to_utf8(file.filename()), detail};
        });
}

/// Writes the disc image on the worker thread, with a copy of the project.
void SacdMasterPage::make_image(const std::filesystem::path& file, SacdImageSettings options) {
    if (!can_make_image()) {
        return;
    }
    image_report_.reset();
    start_output<SacdImageResult>(
        "disc image", path_to_utf8(file),
        /// Writes the image of the disc of the copy.
        [file, options](const sacd::Project& copy, const sacd::RenderProgressFn& progress,
                        const std::atomic<bool>* cancel) {
            return write_sacd_disc_image(copy, copy.discs.front(), file, options, progress, cancel);
        },
        /// Keeps the report and gives the notice.
        [this, file](SacdImageResult report) {
            image_report_ = std::move(report);
            const auto& r = *image_report_;
            char detail[200];
            std::snprintf(detail, sizeof detail, "%llu sectors, %.1f MB; DST: %llu frame(s) coded, %llu stored plain.",
                          static_cast<unsigned long long>(r.image.sectors), static_cast<double>(r.bytes) / 1e6,
                          static_cast<unsigned long long>(r.coded_frames),
                          static_cast<unsigned long long>(r.plain_frames));
            return std::pair<std::string, std::string>{"Made " + path_to_utf8(file.filename()), detail};
        });
}

/// Writes the CD layer on the worker thread, with a copy of the project.
void SacdMasterPage::make_cd_layer(CdLayerSettings options) {
    if (!can_make_cd_layer()) {
        return;
    }
    cd_report_.reset();
    const std::string target = path_to_utf8(options.output_dir);
    start_output<CdLayerReport>(
        "CD layer", target,
        /// Writes the CD layer of the disc of the copy.
        [options = std::move(options)](const sacd::Project& copy, const sacd::RenderProgressFn& progress,
                                       const std::atomic<bool>* cancel) {
            return write_sacd_cd_layer(copy, copy.discs.front(), options, progress, cancel);
        },
        /// Keeps the report and gives the notice.
        [this](CdLayerReport report) {
            cd_report_ = std::move(report);
            const auto& r = *cd_report_;
            char detail[200];
            std::snprintf(detail, sizeof detail, "%zu track(s), %s%s%s.", r.tracks.size(),
                          sacd::format_timecode(r.sectors).c_str(), r.ddp ? ", with a DDP fileset" : "",
                          r.clipped > 0 ? ", some samples were clipped" : "");
            return std::pair<std::string, std::string>{"Made the CD layer", detail};
        });
}

/// Writes the audio DVD on the worker thread, with a copy of the project.
void SacdMasterPage::make_audio_dvd(AudioDvdSettings options) {
    if (!can_make_image()) {
        return;
    }
    dvd_report_.reset();
    const std::string target = path_to_utf8(options.iso ? *options.iso : options.output_dir);
    start_output<AudioDvdReport>(
        "audio DVD", target,
        /// Writes the audio DVD of the disc of the copy.
        [options = std::move(options)](const sacd::Project& copy, const sacd::RenderProgressFn& progress,
                                       const std::atomic<bool>* cancel) {
            return write_sacd_audio_dvd(copy, copy.discs.front(), options, progress, cancel);
        },
        /// Keeps the report and gives the notice.
        [this](AudioDvdReport report) {
            dvd_report_ = std::move(report);
            const auto& r = *dvd_report_;
            char detail[200];
            std::snprintf(
                detail, sizeof detail, "%zu stereo and %zu multi-channel DSF file(s), %.1f MB%s.", r.stereo.size(),
                r.multichannel.size(), static_cast<double>(r.bytes) / 1e6,
                r.iso ? (r.dual_layer ? "; the image needs a dual-layer DVD" : "; the image fits a DVD") : "");
            return std::pair<std::string, std::string>{"Made the audio DVD", detail};
        });
}

/// Asks the worker to stop.
void SacdMasterPage::cancel() {
    cancel_job();
}

/// Tells if no job runs and the shown area has clips.
bool SacdMasterPage::can_master() const noexcept {
    const auto* a = area();
    return state_ == State::ready && a != nullptr && !a->clips.empty();
}

/// Tells if no job runs and an area of the disc has clips.
bool SacdMasterPage::can_make_image() const noexcept {
    const auto& d = project_.discs.front();
    return state_ == State::ready &&
           ((d.stereo && !d.stereo->clips.empty()) || (d.multichannel && !d.multichannel->clips.empty()));
}

/// Tells if no job runs and the stereo area has clips.
bool SacdMasterPage::can_make_cd_layer() const noexcept {
    const auto& d = project_.discs.front();
    return state_ == State::ready && d.stereo && !d.stereo->clips.empty();
}

/// Puts the album, the area choice and the tracks into the widgets.
void SacdMasterPage::refresh() {
    syncing_ = true;
    const auto& d = disc();
    const auto set = [](ui::TextField* field, const std::string& text) {
        /// Sets a field only when its text differs, so that the cursor stays.
        if (field->text() != text) {
            field->set_text(text);
        }
    };
    set(title_field_, sacd::text_of(project_.texts, 0, sacd::TextType::title));
    set(artist_field_, sacd::text_of(project_.texts, 0, sacd::TextType::performer));
    set(image_field_, d.image_name);
    area_choice_->set_selected(multichannel_ ? 1 : 0);
    multichannel_list_->set_selected(!d.multichannel ? 0U : (d.multichannel->kind == sacd::AreaKind::five ? 1U : 2U));
    std::vector<std::vector<std::string>> rows;
    const auto* a = area();
    if (a != nullptr) {
        for (usize i = 0; i < a->tracks.size(); ++i) {
            const auto& t = a->tracks[i];
            const sacd::Clip* clip = i < a->clips.size() ? &a->clips[i] : nullptr;
            rows.push_back({std::to_string(i + 1), sacd::format_timecode(t.start), sacd::format_timecode(t.length),
                            sacd::text_of(t.texts, 0, sacd::TextType::title),
                            sacd::text_of(t.texts, 0, sacd::TextType::performer), t.isrc,
                            clip != nullptr ? edits_text(*clip) : std::string(),
                            clip != nullptr ? path_to_utf8(path_from_utf8(clip->file).filename()) : std::string()});
        }
        area_label_->set_text(std::to_string(sacd::area_channels(a->kind)) + " channels, " +
                              std::to_string(a->tracks.size()) + " track(s), " +
                              sacd::format_timecode(sacd::area_length(*a)));
        if (selected_ && *selected_ >= a->tracks.size()) {
            selected_.reset();
        }
    } else {
        area_label_->set_text("");
        selected_.reset();
    }
    tracks_->set_rows(std::move(rows));
    if (selected_) {
        track_table_->select(root_.context(), *selected_);
    }
    syncing_ = false;
    refresh_editor();
    update_controls();
}

/// Puts the selected track and its clip into the editor fields, or clears them.
void SacdMasterPage::refresh_editor() {
    syncing_ = true;
    const auto* a = area();
    const sacd::Track* t =
        a != nullptr && selected_ && *selected_ < a->tracks.size() ? &a->tracks[*selected_] : nullptr;
    const sacd::Clip* c = a != nullptr && selected_ && *selected_ < a->clips.size() ? &a->clips[*selected_] : nullptr;
    const auto set = [](ui::TextField* field, const std::string& text) {
        /// Sets a field only when its text differs, so that the cursor stays.
        if (field->text() != text) {
            field->set_text(text);
        }
    };
    set(track_title_, t != nullptr ? sacd::text_of(t->texts, 0, sacd::TextType::title) : "");
    set(track_performer_, t != nullptr ? sacd::text_of(t->texts, 0, sacd::TextType::performer) : "");
    set(track_isrc_, t != nullptr ? t->isrc : "");
    if (c != nullptr && !gain_field_->focused() && !fade_in_field_->focused() && !fade_out_field_->focused()) {
        char gain[16];
        std::snprintf(gain, sizeof gain, "%.1f", static_cast<double>(c->gain_db));
        set(gain_field_, c->gain_db == 0.0F ? "" : gain);
        set(fade_in_field_, c->fade_in == 0 ? "" : sacd::format_timecode(c->fade_in));
        set(fade_out_field_, c->fade_out == 0 ? "" : sacd::format_timecode(c->fade_out));
    } else if (c == nullptr) {
        set(gain_field_, "");
        set(fade_in_field_, "");
        set(fade_out_field_, "");
    }
    syncing_ = false;
}

/// Enables the controls for the state, the area and the selection.
void SacdMasterPage::update_controls() {
    const bool ready = state_ == State::ready;
    for (auto* w : edit_controls_) {
        w->set_enabled(ready);
    }
    const auto* a = area();
    const bool chosen = ready && a != nullptr && selected_.has_value();
    const bool paired = chosen && a->tracks.size() == a->clips.size();
    for (auto* w : {track_title_, track_performer_, track_isrc_}) {
        w->set_enabled(chosen);
    }
    for (auto* w : {gain_field_, fade_in_field_, fade_out_field_}) {
        w->set_enabled(chosen && *selected_ < a->clips.size());
    }
    up_button_->set_enabled(paired && *selected_ > 0);
    down_button_->set_enabled(paired && *selected_ + 1 < a->tracks.size());
    remove_button_->set_enabled(paired);
    master_button_->set_enabled(can_master());
    image_button_->set_enabled(can_make_image());
    cd_button_->set_enabled(can_make_cd_layer());
    dvd_button_->set_enabled(can_make_image());
    cancel_button_->set_enabled(state_ == State::mastering);
    relayout();
}

/// Shows the file dialog in open or save mode and gives the chosen files to the function.
void SacdMasterPage::choose_files(bool save, bool many, const std::string& title, std::vector<ui::FileFilter> filters,
                                  std::function<void(std::vector<std::filesystem::path>)> then, std::string file_name) {
    ui::FileDialogOptions options;
    options.mode = save ? ui::FileDialogMode::save : ui::FileDialogMode::open;
    options.title = title;
    options.multiple = many;
    options.filters = std::move(filters);
    options.folder = file_.empty() ? settings_.output_dir : file_.parent_path();
    if (save) {
        options.file_name = file_name.empty()
                                ? (file_.empty() ? std::string("Album") : path_to_utf8(file_.stem())) + ".dubsacd"
                                : file_name;
    }
    ui::show_file_dialog(root_.context(), std::move(options),
                         [this, then = std::move(then)](ui::FileDialogResult result) {
                             if (result.status == ui::FileDialogStatus::failed) {
                                 show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
                             }
                             if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
                                 then(std::move(result.paths));
                             }
                         });
}

}  // namespace dc::dub::app
