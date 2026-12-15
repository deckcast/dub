// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "cd_audio_page.hpp"

#include <deckcast/audio/source.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/mastering/timeline_render.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <utility>

namespace dc::dub::app {

namespace mastering = dc::mastering;

/// Plays a timeline player on the audio thread. The UI thread asks for seeks and rates through atomics, and reads
/// the position.
class CdPreviewSource final : public audio::AudioSource {
public:
    /// Takes the player.
    explicit CdPreviewSource(std::unique_ptr<mastering::TimelinePlayer> player)
        : player_(std::move(player)), rate_(player_->rate()), position_(player_->position()) {}

    /// Asks the audio thread to seek to a sample.
    void seek(f64 sample) noexcept { seek_.store(sample); }
    /// Asks the audio thread to use a rate.
    void set_rate(f64 rate) noexcept { rate_.store(rate); }
    /// Gives the play position of the last block, in samples.
    [[nodiscard]] f64 position() const noexcept { return position_.load(); }

    /// Applies a seek and the rate, and fills the block. A device that is not stereo gets silence.
    void render(std::span<f32> interleaved, usize channels) noexcept override {
        const f64 seek = seek_.exchange(-1.0);
        if (seek >= 0.0) {
            player_->seek(seek);
        }
        player_->set_rate(rate_.load());
        if (channels == 2) {
            player_->process(interleaved);
        } else {
            std::fill(interleaved.begin(), interleaved.end(), 0.0F);
        }
        position_.store(player_->position());
    }

private:
    std::unique_ptr<mastering::TimelinePlayer> player_;
    std::atomic<f64> seek_{-1.0};
    std::atomic<f64> rate_;
    std::atomic<f64> position_;
};

namespace {

/// The names of the fade shapes, in the order of mastering::FadeShape.
std::vector<std::string> fade_names() {
    std::vector<std::string> out;
    for (const auto s : {mastering::FadeShape::linear, mastering::FadeShape::fast, mastering::FadeShape::slow,
                         mastering::FadeShape::smooth, mastering::FadeShape::sharp}) {
        out.emplace_back(mastering::fade_shape_name(s));
    }
    return out;
}

/// The names of the time formats, in the order of kCdTimeFormats.
std::vector<std::string> format_names() {
    std::vector<std::string> out;
    for (const auto f : kCdTimeFormats) {
        out.emplace_back(mastering::time_format_name(f));
    }
    return out;
}

/// The names of the effects, in the order of kCdEffectKinds.
std::vector<std::string> effect_names() {
    std::vector<std::string> out;
    for (const auto k : kCdEffectKinds) {
        out.emplace_back(k == "eq3" ? std::string("EQ (3 bands)") : std::string(k));
    }
    return out;
}

/// Gives the track list columns. They cannot sort, so that the rows keep the order of the disc.
std::vector<ui::Column> track_columns() {
    /// Makes one column.
    auto col = [](std::string title, f32 width, f32 flex, bool numeric) {
        ui::Column c;
        c.title = std::move(title);
        c.width = width;
        c.flex = flex;
        c.numeric = numeric;
        c.sortable = false;
        return c;
    };
    return {col("#", 40, 0, true),      col("Start", 110, 0, true),  col("Length", 110, 0, true),
            col("Pause", 90, 0, true),  col("Title", 200, 1, false), col("Performer", 160, 1, false),
            col("ISRC", 130, 0, false), col("Indexes", 70, 0, true)};
}

/// Makes a file name from a disc title: letters, digits, spaces, '-' and '_' stay. Empty gives "disc".
std::string file_stem(const std::string& title) {
    std::string out;
    for (const char ch : title) {
        const auto u = static_cast<unsigned char>(ch);
        if (std::isalnum(u) != 0 || ch == ' ' || ch == '-' || ch == '_' || u >= 0x80) {
            out += ch;
        }
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out.empty() ? std::string("disc") : out;
}

/// The file dialog filters of audio files.
std::vector<ui::FileFilter> audio_filters() {
    return {{"Audio files",
             {"*.wav", "*.flac", "*.aif", "*.aiff", "*.mp3", "*.ogg", "*.opus", "*.m4a", "*.wv", "*.ape", "*.dsf",
              "*.dff"}},
            {"All files", {"*"}}};
}

/// The file dialog filters of Dub CD projects.
std::vector<ui::FileFilter> project_filters() {
    return {{"Dub CD projects", {"*" + std::string(kCdProjectExtension)}}, {"All files", {"*"}}};
}

}  // namespace

/// Keeps the references, makes the widgets and shows the empty project.
CdAudioPage::CdAudioPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : root_(root),
      shell_(shell),
      post_(std::move(post)),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    build();
    refresh();
}

/// Stops the playback and the worker.
CdAudioPage::~CdAudioPage() {
    close_preview();
    cancel_ = true;
    wait_for_worker();
}

/// Lays out the page from the top: header, notices, edit row, timeline, transport, event, track, disc, export rows,
/// track list and status.
void CdAudioPage::build() {
    auto& page = shell_.page(Page::create_audio_cd);
    page.set_gap(10.0f);
    build_top(page);

    view_ = &page.emplace<CdTimelineView>(project_);
    view_->set_flex(2);
    view_->on_edit([this](const Result<void>& r, const std::string& what) { after_edit(r, what); });
    view_->on_select([this] {
        if (syncing_) {
            return;
        }
        syncing_ = true;
        if (view_->selection() == CdSelection::track) {
            const auto it = std::find(row_tracks_.begin(), row_tracks_.end(), view_->selected_id());
            if (it != row_tracks_.end()) {
                table_->select(root_.context(), static_cast<usize>(it - row_tracks_.begin()));
            }
        }
        syncing_ = false;
        fill_fields();
        update_controls();
    });
    view_->on_cursor([this](s64 sector) {
        if (playing_ && source_) {
            source_->seek(static_cast<f64>(mastering::sector_to_samples(sector)));
        } else {
            resume_at_ = -1.0;
        }
        position_label_->set_text(time_text(mastering::sector_to_samples(sector)));
    });
    view_->on_other_key([this](const ui::KeyEvent& e) { return on_key(e); });
    view_->on_play_position([this] {
        const f64 p = play_position();
        if (p >= 0.0) {
            position_label_->set_text(time_text(static_cast<s64>(p)));
        }
        return playing_ ? p : resume_at_;
    });

    build_bottom(page);

    table_ = &page.emplace<ui::Table>(track_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->on_selection_change([this] {
        if (syncing_) {
            return;
        }
        const auto rows = table_->selected_rows();
        if (!rows.empty()) {
            select_track_row(rows.front());
        }
    });
    table_->on_activate([this](usize row) {
        select_track_row(row);
        if (const auto* m = project_.timeline().find_track(view_->selected_id())) {
            view_->set_cursor(m->position);
        }
    });

    auto& status_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    status_row.set_align(ui::Align::center);
    status_label_ = &status_row.emplace<ui::Label>("", ui::TextRole::body);
    status_label_->set_flex(1);
    progress_text_ = &status_row.emplace<ui::Label>("", ui::TextRole::caption);
    progress_text_->set_fixed_size({180, 0});
    progress_ = &status_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_fixed_size({200, 0});
    cancel_button_ = &status_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
}

/// Makes the header row (the project buttons), the notices and the edit row.
void CdAudioPage::build_top(ui::Stack& page) {
    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Audio CD", ui::TextRole::heading);
    auto& add = header.emplace<ui::Button>("Add audio files...", ui::ButtonKind::primary);
    add.set_tooltip("Insert Audio CD Track: each file goes to the end of the disc with a track marker");
    add.on_click([this] {
        ui::FileDialogOptions o;
        o.mode = ui::FileDialogMode::open;
        o.title = "Add audio files";
        o.multiple = true;
        o.filters = audio_filters();
        choose(std::move(o), [this](const auto& paths) { add_files(paths); });
    });
    auto& cue = header.emplace<ui::Button>("Import CUE...");
    cue.on_click([this] {
        ui::FileDialogOptions o;
        o.mode = ui::FileDialogMode::open;
        o.title = "Import a CUE sheet";
        o.filters = {{"CUE sheets", {"*.cue"}}, {"All files", {"*"}}};
        choose(std::move(o), [this](const auto& paths) { import_cue(paths.front()); });
    });
    header.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    auto& fresh = header.emplace<ui::Button>("New");
    fresh.on_click([this] { new_project(); });
    auto& open = header.emplace<ui::Button>("Open...");
    open.on_click([this] {
        ui::FileDialogOptions o;
        o.mode = ui::FileDialogMode::open;
        o.title = "Open a CD project";
        o.filters = project_filters();
        choose(std::move(o), [this](const auto& paths) { open_project(paths.front()); });
    });
    save_button_ = &header.emplace<ui::Button>("Save");
    /// Asks for a project file name.
    auto save_as = [this] {
        ui::FileDialogOptions o;
        o.mode = ui::FileDialogMode::save;
        o.title = "Save the CD project";
        o.filters = project_filters();
        o.folder = project_.file().empty() ? settings_.output_dir : project_.file().parent_path();
        o.file_name = file_stem(project_.timeline().disc().title) + std::string(kCdProjectExtension);
        choose(std::move(o), [this](const auto& paths) { save_project(paths.front()); });
    };
    save_button_->on_click([this, save_as] {
        if (project_.file().empty()) {
            save_as();
        } else {
            save_project(project_.file());
        }
    });
    auto& save_as_button = header.emplace<ui::Button>("Save as...");
    save_as_button.on_click(save_as);
    project_controls_ = {&add, &cue, &fresh, &open, save_button_, &save_as_button};

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    auto& edit = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    edit.set_align(ui::Align::center);
    undo_button_ = &edit.emplace<ui::Button>("Undo");
    undo_button_->set_tooltip("Ctrl+Z");
    undo_button_->on_click([this] { undo(); });
    redo_button_ = &edit.emplace<ui::Button>("Redo");
    redo_button_->set_tooltip("Ctrl+Y");
    redo_button_->on_click([this] { redo(); });
    auto& split = edit.emplace<ui::Button>("Split");
    split.set_tooltip("Split the event at the cursor (S)");
    split.on_click([this] { split_at_cursor(); });
    auto& remove = edit.emplace<ui::Button>("Delete");
    remove.set_tooltip("Delete the selected event or marker (Delete)");
    remove.on_click([this] { delete_selected(); });
    auto& track = edit.emplace<ui::Button>("Track marker");
    track.set_tooltip("Add a track marker at the cursor (T)");
    track.on_click([this] { add_track_marker(); });
    auto& index = edit.emplace<ui::Button>("Index marker");
    index.set_tooltip("Add an index marker at the cursor (I)");
    index.on_click([this] { add_index_marker(); });
    snap_box_ = &edit.emplace<ui::CheckBox>("Snap", true);
    snap_box_->on_change([this](bool on) { view_->set_snap(on); });
    ripple_box_ = &edit.emplace<ui::CheckBox>("Ripple", false);
    ripple_box_->set_tooltip("A move, a trim of the end or a delete also moves the events after it");
    ripple_box_->on_change([this](bool on) { view_->set_ripple(on); });
    project_controls_.insert(project_controls_.end(), {&split, &remove, &track, &index});
}

/// Makes the transport row, the event row, the track row, the disc row and the export row.
void CdAudioPage::build_bottom(ui::Stack& page) {
    auto& transport = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    transport.set_align(ui::Align::center);
    play_button_ = &transport.emplace<ui::Button>("Play", ui::ButtonKind::primary);
    play_button_->set_tooltip("Play or pause (Space)");
    play_button_->on_click([this] {
        if (playing_) {
            pause();
        } else {
            play();
        }
    });
    auto& stop_button = transport.emplace<ui::Button>("Stop");
    stop_button.on_click([this] { stop(); });
    position_label_ = &transport.emplace<ui::Label>(time_text(0), ui::TextRole::value);
    position_label_->set_fixed_size({130, 0});
    transport.emplace<ui::Label>("Shuttle", ui::TextRole::caption);
    shuttle_ = &transport.emplace<ui::Slider>(0.75f);
    shuttle_->set_default(0.75f);
    shuttle_->set_step(0.0625f);
    shuttle_->set_fixed_size({160, 0});
    shuttle_->set_tooltip("The playback rate, from 2× backward to 2× forward. A double click gives 1×.");
    shuttle_->on_change([this](f32 v) { set_rate((static_cast<f64>(v) - 0.5) * 4.0); });
    rate_label_ = &transport.emplace<ui::Label>("1.00×", ui::TextRole::value);
    rate_label_->set_fixed_size({60, 0});
    transport.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    auto& zoom_out = transport.emplace<ui::Button>("-");
    zoom_out.set_tooltip("Zoom out (Ctrl+wheel)");
    zoom_out.on_click([this] {
        view_->set_zoom(view_->zoom() / 1.5);
        relayout();
    });
    auto& zoom_in = transport.emplace<ui::Button>("+");
    zoom_in.set_tooltip("Zoom in (Ctrl+wheel)");
    zoom_in.on_click([this] {
        view_->set_zoom(view_->zoom() * 1.5);
        relayout();
    });
    auto& fit = transport.emplace<ui::Button>("Fit");
    fit.on_click([this] {
        view_->zoom_to_fit();
        relayout();
    });
    format_list_ = &transport.emplace<ui::Dropdown>(format_names(), 0);
    format_list_->set_fixed_size({160, 0});
    format_list_->set_tooltip("The time format");
    format_list_->on_change([this](usize i) {
        if (i < kCdTimeFormats.size()) {
            set_time_format(kCdTimeFormats[i]);
        }
    });

    // The event row: gain, mute, fades and effects of the selected event.
    auto& event_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    event_row.set_align(ui::Align::center);
    event_row.emplace<ui::Label>("Event", ui::TextRole::caption).set_fixed_size({60, 0});
    gain_field_ = &event_row.emplace<ui::TextField>("0.0", "Gain dB");
    gain_field_->set_fixed_size({70, 0});
    gain_field_->set_tooltip("The gain of the event in dB, up to +6");
    mute_box_ = &event_row.emplace<ui::CheckBox>("Mute", false);
    event_row.emplace<ui::Label>("Fade in", ui::TextRole::caption);
    fade_in_shape_ = &event_row.emplace<ui::Dropdown>(fade_names(), 0);
    fade_in_shape_->set_fixed_size({100, 0});
    fade_in_field_ = &event_row.emplace<ui::TextField>("", "Length");
    fade_in_field_->set_fixed_size({100, 0});
    event_row.emplace<ui::Label>("Fade out", ui::TextRole::caption);
    fade_out_shape_ = &event_row.emplace<ui::Dropdown>(fade_names(), 0);
    fade_out_shape_->set_fixed_size({100, 0});
    fade_out_field_ = &event_row.emplace<ui::TextField>("", "Length");
    fade_out_field_->set_fixed_size({100, 0});
    auto& apply_event_button = event_row.emplace<ui::Button>("Apply");
    apply_event_button.on_click([this] {
        CdEventSettings s;
        try {
            s.gain_db = std::stod(gain_field_->text().empty() ? std::string("0") : gain_field_->text());
        } catch (const std::exception&) {
            show_notice(ui::NoticeKind::error, "The gain is not a number", gain_field_->text());
            return;
        }
        s.mute = mute_box_->checked();
        const auto in = parse_sectors(fade_in_field_->text().empty() ? time_text(0) : fade_in_field_->text());
        const auto out = parse_sectors(fade_out_field_->text().empty() ? time_text(0) : fade_out_field_->text());
        if (!in || !out) {
            show_notice(ui::NoticeKind::error, "A fade length is not a time",
                        "Type the length in the time format of the page, for example " + time_text(588 * 75 * 2) + ".");
            return;
        }
        s.fade_in = {static_cast<mastering::FadeShape>(fade_in_shape_->selected()), *in};
        s.fade_out = {static_cast<mastering::FadeShape>(fade_out_shape_->selected()), *out};
        apply_event(s);
    });

    // The effect row: the effects of the selected event, and the text of the selection.
    auto& effect_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    effect_row.set_align(ui::Align::center);
    effect_row.emplace<ui::Label>("Effects", ui::TextRole::caption).set_fixed_size({60, 0});
    effect_list_ = &effect_row.emplace<ui::Dropdown>(effect_names(), 0);
    effect_list_->set_fixed_size({140, 0});
    eq_field_ = &effect_row.emplace<ui::TextField>("0 0 0", "Low mid high dB");
    eq_field_->set_fixed_size({90, 0});
    eq_field_->set_tooltip("The gains of the EQ: low shelf 200 Hz, peak 1 kHz, high shelf 5 kHz, in dB");
    auto& add_effect_button = effect_row.emplace<ui::Button>("Add effect");
    add_effect_button.on_click([this] {
        std::istringstream in(eq_field_->text());
        f32 low = 0;
        f32 mid = 0;
        f32 high = 0;
        in >> low >> mid >> high;
        add_effect(kCdEffectKinds[std::min(effect_list_->selected(), kCdEffectKinds.size() - 1)], low, mid, high);
    });
    auto& clear_effects_button = effect_row.emplace<ui::Button>("No effects");
    clear_effects_button.on_click([this] { clear_effects(); });
    effect_row.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    selection_label_ = &effect_row.emplace<ui::Label>("", ui::TextRole::caption);
    event_controls_ = {gain_field_,         mute_box_,          fade_in_shape_,       fade_in_field_,
                       fade_out_shape_,     fade_out_field_,    effect_list_,         eq_field_,
                       &apply_event_button, &add_effect_button, &clear_effects_button};

    // The track row: CD-Text, ISRC, pause and flags of the selected track.
    auto& track_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    track_row.set_align(ui::Align::center);
    track_row.emplace<ui::Label>("Track", ui::TextRole::caption).set_fixed_size({60, 0});
    title_field_ = &track_row.emplace<ui::TextField>("", "Title");
    title_field_->set_flex(1);
    performer_field_ = &track_row.emplace<ui::TextField>("", "Performer");
    performer_field_->set_flex(1);
    isrc_field_ = &track_row.emplace<ui::TextField>("", "ISRC");
    isrc_field_->set_fixed_size({140, 0});
    isrc_field_->set_tooltip("12 characters, for example USRC17607839");
    pause_field_ = &track_row.emplace<ui::TextField>("", "Pause");
    pause_field_->set_fixed_size({110, 0});
    pause_field_->set_tooltip("The pause (index 0) before the track");
    emphasis_box_ = &track_row.emplace<ui::CheckBox>("Pre-emphasis", false);
    copy_box_ = &track_row.emplace<ui::CheckBox>("Copy permitted", false);
    auto& apply_track_button = track_row.emplace<ui::Button>("Apply");
    apply_track_button.on_click([this] {
        const auto* m = project_.timeline().find_track(view_->selected_id());
        if (view_->selection() != CdSelection::track || m == nullptr) {
            return;
        }
        auto data = m->data;
        data.title = title_field_->text();
        data.performer = performer_field_->text();
        data.isrc = isrc_field_->text();
        data.pre_emphasis = emphasis_box_->checked();
        data.copy_permitted = copy_box_->checked();
        const auto pause = parse_sectors(pause_field_->text().empty() ? time_text(0) : pause_field_->text());
        if (!pause) {
            show_notice(ui::NoticeKind::error, "The pause is not a time", pause_field_->text());
            return;
        }
        apply_track(data, *pause);
    });
    track_controls_ = {title_field_,  performer_field_, isrc_field_,        pause_field_,
                       emphasis_box_, copy_box_,        &apply_track_button};

    // The disc row: CD-Text, UPC, CD-Text on or off and the disc length.
    auto& disc_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    disc_row.set_align(ui::Align::center);
    disc_row.emplace<ui::Label>("Disc", ui::TextRole::caption).set_fixed_size({60, 0});
    disc_title_field_ = &disc_row.emplace<ui::TextField>("", "Album title");
    disc_title_field_->set_flex(1);
    disc_performer_field_ = &disc_row.emplace<ui::TextField>("", "Album performer");
    disc_performer_field_->set_flex(1);
    upc_field_ = &disc_row.emplace<ui::TextField>("", "UPC/EAN");
    upc_field_->set_fixed_size({140, 0});
    upc_field_->set_tooltip("The catalogue number: 13 digits");
    cd_text_box_ = &disc_row.emplace<ui::CheckBox>("CD-Text", true);
    minutes_list_ = &disc_row.emplace<ui::Dropdown>(std::vector<std::string>{"74 minutes", "80 minutes"}, 0);
    minutes_list_->set_fixed_size({120, 0});
    minutes_list_->set_tooltip("The length of the blank disc, for Project Time Remaining");
    auto& apply_disc_button = disc_row.emplace<ui::Button>("Apply");
    apply_disc_button.on_click([this] {
        auto disc = project_.timeline().disc();
        disc.title = disc_title_field_->text();
        disc.performer = disc_performer_field_->text();
        disc.upc = upc_field_->text();
        disc.cd_text = cd_text_box_->checked();
        disc.cd_minutes = minutes_list_->selected() == 1 ? 80 : 74;
        apply_disc(disc);
    });

    // The export row.
    auto& export_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    export_row.set_align(ui::Align::center);
    auto& clips = export_row.emplace<ui::Button>("Check clips");
    clips.set_tooltip("Render the disc and find runs of full-scale samples");
    clips.on_click([this] { check_clips(); });
    export_row.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    auto& ddp = export_row.emplace<ui::Button>("Export DDP...");
    ddp.set_tooltip("Write a DDP 2.00 fileset with the PQ sheet and MD5 checksums");
    ddp.on_click([this] {
        ui::FileDialogOptions o;
        o.mode = ui::FileDialogMode::folder;
        o.title = "Export a DDP fileset to a folder";
        o.accept_label = "Export here";
        o.folder = settings_.output_dir;
        choose(std::move(o), [this](const auto& paths) { export_ddp(paths.front()); });
    });
    auto& wav = export_row.emplace<ui::Button>("Export WAV + CUE...");
    wav.on_click([this] {
        ui::FileDialogOptions o;
        o.mode = ui::FileDialogMode::folder;
        o.title = "Export WAV and CUE to a folder";
        o.accept_label = "Export here";
        o.folder = settings_.output_dir;
        choose(std::move(o), [this](const auto& paths) {
            export_wav_cue(paths.front(), file_stem(project_.timeline().disc().title));
        });
    });
    auto& burn_button = export_row.emplace<ui::Button>("Burn...", ui::ButtonKind::primary);
    burn_button.set_tooltip("Write WAV and CUE to the output folder, then open Burn › Disc or floppy");
    burn_button.on_click([this] { burn(); });
    project_controls_.insert(project_controls_.end(), {&apply_disc_button, &clips, &ddp, &wav, &burn_button});
}

/// Stops the playback and starts an empty project.
void CdAudioPage::new_project() {
    if (state_ != State::idle) {
        return;
    }
    stop();
    project_ = CdProject{};
    view_->set_project(project_);
    clip_check_.reset();
    export_.reset();
    show_notice(ui::NoticeKind::info, "", "");
    refresh();
}

/// Opens the project file on the worker.
void CdAudioPage::open_project(const std::filesystem::path& file) {
    if (state_ != State::idle) {
        return;
    }
    stop();
    start_job("Opening", [this, file](const std::function<bool(f64)>& progress) {
        auto opened = CdProject::open(file, [&](f64 f) { progress(f); }, &cancel_);
        post_([this, opened = std::move(opened)]() mutable {
            apply_project(std::move(opened), "The project could not be opened", "");
            view_->zoom_to_fit();
        });
    });
}

/// Saves the project and shows the file.
void CdAudioPage::save_project(const std::filesystem::path& file) {
    if (state_ != State::idle) {
        return;
    }
    std::filesystem::path target = file;
    if (target.extension().empty()) {
        target += std::string(kCdProjectExtension);
    }
    const auto saved = project_.save(target);
    if (saved.ok()) {
        show_notice(ui::NoticeKind::success, "Saved", path_to_utf8(target));
    } else {
        show_notice(ui::NoticeKind::error, "The project could not be saved", saved.error().message);
    }
    refresh();
}

/// Imports the CUE sheet into a copy of the project on the worker; the copy replaces the project.
void CdAudioPage::import_cue(const std::filesystem::path& cue) {
    if (state_ != State::idle) {
        return;
    }
    stop();
    start_job("Importing", [this, cue, copy = project_](const std::function<bool(f64)>& progress) mutable {
        auto r = copy.import_cue(cue, [&](f64 f) { progress(f); }, &cancel_);
        Result<CdProject> out = r.ok() ? Result<CdProject>(std::move(copy)) : Result<CdProject>(r.error());
        post_([this, out = std::move(out)]() mutable {
            apply_project(std::move(out), "The CUE sheet could not be imported", "");
            view_->zoom_to_fit();
        });
    });
}

/// Decodes and appends the files in a copy of the project on the worker; the copy replaces the project.
void CdAudioPage::add_files(const std::vector<std::filesystem::path>& files) {
    if (state_ != State::idle || files.empty()) {
        return;
    }
    stop();
    start_job("Decoding", [this, files, copy = project_](const std::function<bool(f64)>& progress) mutable {
        auto r = copy.append_files(files, [&](f64 f) { progress(f); }, &cancel_);
        Result<CdProject> out = r.ok() ? Result<CdProject>(std::move(copy)) : Result<CdProject>(r.error());
        post_([this, out = std::move(out)]() mutable {
            apply_project(std::move(out), "The audio files could not be added", "");
            view_->zoom_to_fit();
        });
    });
}

/// Compares the extension, without case, and calls the action for it.
void CdAudioPage::open_path(const std::filesystem::path& path) {
    std::string ext = path_to_utf8(path.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](char ch) { return static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); });
    if (ext == kCdProjectExtension) {
        open_project(path);
    } else if (ext == ".cue") {
        import_cue(path);
    } else {
        add_files({path});
    }
}

/// Undoes the last edit.
void CdAudioPage::undo() {
    if (state_ == State::idle && project_.timeline().can_undo()) {
        const std::string name = project_.timeline().undo_names().front();
        after_edit(project_.timeline().undo(), "Undo " + name);
    }
}

/// Does the last undone edit again.
void CdAudioPage::redo() {
    if (state_ == State::idle && project_.timeline().can_redo()) {
        const std::string name = project_.timeline().redo_names().front();
        after_edit(project_.timeline().redo(), "Redo " + name);
    }
}

/// Splits the selected event, or the first event under the cursor, at the cursor.
void CdAudioPage::split_at_cursor() {
    if (state_ != State::idle) {
        return;
    }
    const s64 at = view_->cursor();
    const auto& t = project_.timeline();
    const mastering::Event* target = nullptr;
    if (view_->selection() == CdSelection::event) {
        target = t.find_event(view_->selected_id());
    }
    if (target == nullptr || at <= target->start || at >= target->end()) {
        target = nullptr;
        for (const auto& e : t.events()) {
            if (at > e.start && at < e.end()) {
                target = &e;
                break;
            }
        }
    }
    if (target == nullptr) {
        show_notice(ui::NoticeKind::info, "Nothing to split", "Put the cursor in an event.");
        return;
    }
    auto split = project_.timeline().split_event(target->id, at);
    after_edit(split.ok() ? Result<void>{} : Result<void>(split.error()), "Split Event");
    if (split.ok()) {
        view_->select(CdSelection::event, split.value());
    }
}

/// Adds a track marker at the cursor with the pause of the disc, and selects it.
void CdAudioPage::add_track_marker() {
    if (state_ != State::idle) {
        return;
    }
    auto added = project_.timeline().add_track(view_->cursor(), project_.timeline().disc().default_pause);
    after_edit(added.ok() ? Result<void>{} : Result<void>(added.error()), "Add Track Marker");
    if (added.ok()) {
        view_->select(CdSelection::track, added.value());
    }
}

/// Adds an index marker at the cursor and selects it.
void CdAudioPage::add_index_marker() {
    if (state_ != State::idle) {
        return;
    }
    auto added = project_.timeline().add_index(view_->cursor());
    after_edit(added.ok() ? Result<void>{} : Result<void>(added.error()), "Add Index Marker");
    if (added.ok()) {
        view_->select(CdSelection::index, added.value());
    }
}

/// Deletes the selection through the view, which reports the edit.
void CdAudioPage::delete_selected() {
    if (state_ == State::idle) {
        view_->delete_selected();
    }
}

/// Sets the gain and the fades of the selected event in one undo group.
void CdAudioPage::apply_event(const CdEventSettings& settings) {
    if (state_ != State::idle || view_->selection() != CdSelection::event) {
        return;
    }
    auto& t = project_.timeline();
    const u64 id = view_->selected_id();
    t.begin_group("Event Settings");
    auto r = t.set_gain(id, settings.gain_db, settings.mute);
    if (r.ok()) {
        r = t.set_fades(id, settings.fade_in, settings.fade_out);
    }
    t.end_group();
    after_edit(r, "Event Settings");
}

/// Adds the effect to the selected event, and undoes it again when the render plan does not accept it.
void CdAudioPage::add_effect(std::string_view kind, f32 low_db, f32 mid_db, f32 high_db) {
    if (state_ != State::idle || view_->selection() != CdSelection::event) {
        return;
    }
    auto& t = project_.timeline();
    const auto* e = t.find_event(view_->selected_id());
    if (e == nullptr) {
        return;
    }
    auto effects = e->effects;
    mastering::EventEffect fx;
    fx.kind = std::string(kind);
    if (kind == "eq3") {
        fx.params = {{"low", low_db}, {"mid", mid_db}, {"high", high_db}};
    }
    effects.push_back(std::move(fx));
    auto r = t.set_effects(e->id, std::move(effects));
    if (r.ok()) {
        if (auto plan = project_.plan(); !plan.ok()) {
            (void)t.undo();
            r = plan.error();
        }
    }
    after_edit(r, "Add Effect");
}

/// Removes the effects of the selected event.
void CdAudioPage::clear_effects() {
    if (state_ != State::idle || view_->selection() != CdSelection::event) {
        return;
    }
    after_edit(project_.timeline().set_effects(view_->selected_id(), {}), "Remove Effects");
}

/// Sets the data and the pause of the selected track in one undo group.
void CdAudioPage::apply_track(const mastering::TrackData& data, s64 pause) {
    if (state_ != State::idle || view_->selection() != CdSelection::track) {
        return;
    }
    auto& t = project_.timeline();
    const u64 id = view_->selected_id();
    const auto* m = t.find_track(id);
    if (m == nullptr) {
        return;
    }
    const s64 position = m->position;
    const s64 old_pause = m->pause;
    t.begin_group("Track Settings");
    auto r = t.set_track_data(id, data);
    if (r.ok() && pause != old_pause) {
        r = t.move_track(id, position, pause);
    }
    t.end_group();
    after_edit(r, "Track Settings");
}

/// Sets the data of the disc.
void CdAudioPage::apply_disc(const mastering::DiscData& disc) {
    if (state_ != State::idle) {
        return;
    }
    after_edit(project_.timeline().set_disc(disc), "Disc Settings");
}

/// Sets the time format of the view and the texts.
void CdAudioPage::set_time_format(mastering::TimeFormat format) {
    format_ = format;
    view_->set_time_format(format);
    const auto it = std::find(kCdTimeFormats.begin(), kCdTimeFormats.end(), format);
    if (it != kCdTimeFormats.end()) {
        format_list_->set_selected(static_cast<usize>(it - kCdTimeFormats.begin()));
    }
    const f64 p = play_position();
    position_label_->set_text(
        time_text(p >= 0.0 ? static_cast<s64>(p) : mastering::sector_to_samples(view_->cursor())));
    refresh();
}

/// Selects the track marker of a row.
void CdAudioPage::select_track_row(usize row) {
    if (row >= row_tracks_.size()) {
        return;
    }
    syncing_ = true;
    table_->select(root_.context(), row);
    syncing_ = false;
    view_->select(CdSelection::track, row_tracks_[row]);
}

/// Renders the disc on the worker and shows the clips.
void CdAudioPage::check_clips() {
    if (state_ != State::idle) {
        return;
    }
    auto plan = project_.plan();
    if (!plan.ok()) {
        show_notice(ui::NoticeKind::error, "The disc could not be rendered", plan.error().message);
        return;
    }
    start_job("Checking", [this, plan = plan.value()](const std::function<bool(f64)>& progress) {
        auto found = mastering::check_clips(plan, {}, progress);
        post_([this, found = std::move(found)] {
            state_ = State::idle;
            if (!found.ok()) {
                show_notice(cancel_ ? ui::NoticeKind::info : ui::NoticeKind::error,
                            cancel_ ? "Cancelled" : "The clip check failed", found.error().message);
                refresh();
                return;
            }
            clip_check_ = found.value();
            view_->set_clips(clip_check_->positions);
            char peak[64];
            const f64 db = clip_check_->peak > 0.0F ? 20.0 * std::log10(static_cast<f64>(clip_check_->peak)) : -144.0;
            std::snprintf(peak, sizeof(peak), "The peak is %.2f dBFS.", db);
            if (clip_check_->clips == 0) {
                show_notice(ui::NoticeKind::success, "No clipping found", peak);
            } else {
                std::string at;
                for (usize i = 0; i < std::min<usize>(clip_check_->positions.size(), 5); ++i) {
                    at += (i == 0 ? "" : ", ") + time_text(clip_check_->positions[i]);
                }
                show_notice(ui::NoticeKind::warning, "Possible digital clipping in audio has been detected",
                            std::to_string(clip_check_->clips) + " clips, the first at " + at + ". " + peak);
            }
            refresh();
        });
    });
}

/// Writes a DDP fileset from a copy of the project on the worker.
void CdAudioPage::export_ddp(const std::filesystem::path& folder) {
    if (state_ != State::idle) {
        return;
    }
    start_job("Exporting DDP", [this, folder, copy = project_](const std::function<bool(f64)>& progress) mutable {
        auto report = copy.export_ddp(folder, {}, progress);
        post_([this, report = std::move(report)]() mutable {
            apply_export(std::move(report), "The DDP fileset could not be written", {});
        });
    });
}

/// Writes WAV and CUE from a copy of the project on the worker.
void CdAudioPage::export_wav_cue(const std::filesystem::path& folder, const std::string& name) {
    if (state_ != State::idle) {
        return;
    }
    start_job("Exporting WAV", [this, folder, name, copy = project_](const std::function<bool(f64)>& progress) mutable {
        auto report = copy.export_wav_cue(folder, name, {}, progress);
        post_([this, report = std::move(report)]() mutable {
            apply_export(std::move(report), "WAV and CUE could not be written", {});
        });
    });
}

/// Writes WAV and CUE to "Audio CD" in the output folder on the worker, then opens the Burn page with the sheet.
void CdAudioPage::burn() {
    if (state_ != State::idle) {
        return;
    }
    const auto folder = settings_.output_dir / "Audio CD";
    const auto name = file_stem(project_.timeline().disc().title);
    start_job("Preparing", [this, folder, name, copy = project_](const std::function<bool(f64)>& progress) mutable {
        auto report = copy.export_wav_cue(folder, name, {}, progress);
        post_([this, report = std::move(report), cue = folder / (name + ".cue")]() mutable {
            apply_export(std::move(report), "The disc could not be prepared", cue);
        });
    });
}

/// Asks the worker to stop.
void CdAudioPage::cancel() {
    cancel_ = true;
}

/// Starts a job on a new worker thread, after the previous one ended.
void CdAudioPage::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Joins the worker thread.
void CdAudioPage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Sets the busy state and the progress text, and runs the job with a progress function that posts each whole
/// percent and gives false after Cancel.
void CdAudioPage::start_job(const std::string& what, std::function<void(const std::function<bool(f64)>&)> job) {
    state_ = State::busy;
    progress_->set_progress(0.0f);
    progress_->set_done(false);
    progress_text_->set_text(what + "...");
    show_notice(ui::NoticeKind::info, "", "");
    update_controls();
    run_worker([this, job = std::move(job)] {
        int last = -1;
        const std::function<bool(f64)> progress = [this, &last](f64 f) {
            const int percent = static_cast<int>(std::clamp(f, 0.0, 1.0) * 100.0);
            if (percent != last) {
                last = percent;
                post_([this, percent] {
                    progress_->set_progress(static_cast<f32>(percent) / 100.0f);
                    root_.context().invalidate();
                });
            }
            return !cancel_.load();
        };
        job(progress);
    });
}

/// Puts the project from the worker in place, or shows the error.
void CdAudioPage::apply_project(Result<CdProject> result, const std::string& what, const std::string& done) {
    state_ = State::idle;
    progress_text_->set_text("");
    progress_->set_progress(0.0f);
    if (!result.ok()) {
        const bool cancelled = cancel_.load();
        show_notice(cancelled ? ui::NoticeKind::info : ui::NoticeKind::error, cancelled ? "Cancelled" : what,
                    result.error().message);
        refresh();
        return;
    }
    project_ = std::move(result).value();
    view_->set_project(project_);
    clip_check_.reset();
    show_notice(ui::NoticeKind::success, done, "");
    refresh();
}

/// Shows the files of an export, or the error; after a burn export, opens the Burn page with the CUE sheet.
void CdAudioPage::apply_export(Result<mastering::DiscExportReport> result, const std::string& what,
                               const std::filesystem::path& cue) {
    state_ = State::idle;
    progress_text_->set_text("");
    if (!result.ok()) {
        const bool cancelled = cancel_.load();
        show_notice(cancelled ? ui::NoticeKind::info : ui::NoticeKind::error, cancelled ? "Cancelled" : what,
                    result.error().message);
        refresh();
        return;
    }
    export_ = std::move(result).value();
    progress_->set_progress(1.0f);
    progress_->set_done(true);
    if (export_->clips) {
        clip_check_ = export_->clips;
        view_->set_clips(clip_check_->positions);
    }
    std::string detail = std::to_string(export_->files.size()) + " files";
    if (!export_->files.empty()) {
        detail += " in " + path_to_utf8(export_->files.front().parent_path());
    }
    for (const auto& w : export_->disc.warnings) {
        detail += ". " + w.message;
    }
    if (!cue.empty() && burn_action_) {
        show_notice(ui::NoticeKind::success, "Ready to burn", detail);
        refresh();
        burn_action_(cue);
        return;
    }
    show_notice(ui::NoticeKind::success, "Exported", detail);
    refresh();
}

/// Shows the error of an edit, or updates the page and the playback after a good edit.
void CdAudioPage::after_edit(const Result<void>& result, const std::string& what) {
    if (!result.ok()) {
        show_notice(ui::NoticeKind::error, what + " was not done", result.error().message);
    } else {
        show_notice(ui::NoticeKind::info, "", "");
        restart_preview();
    }
    view_->check_selection();
    refresh();
}

/// Makes the track rows, the status, the undo texts and the fields from the project.
void CdAudioPage::refresh() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    row_tracks_.clear();
    for (const auto& r : project_.track_rows()) {
        row_tracks_.push_back(r.marker);
        rows.push_back({std::to_string(r.number), time_text(mastering::sector_to_samples(r.start)),
                        time_text(mastering::sector_to_samples(r.length)),
                        time_text(mastering::sector_to_samples(r.pause)), r.title, r.performer, r.isrc,
                        std::to_string(r.indexes + 1)});
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    status_label_->set_text(status_text());
    undo_button_->set_text(undo_text());
    const auto redo = project_.timeline().redo_names();
    redo_button_->set_text(redo.empty() ? std::string("Redo") : "Redo " + redo.front());
    const auto& disc = project_.timeline().disc();
    disc_title_field_->set_text(disc.title);
    disc_performer_field_->set_text(disc.performer);
    upc_field_->set_text(disc.upc);
    cd_text_box_->set_checked(disc.cd_text);
    minutes_list_->set_selected(disc.cd_minutes >= 80 ? 1 : 0);
    fill_fields();
    update_controls();
}

/// Fills the event row from the selected event and the track row from the selected track.
void CdAudioPage::fill_fields() {
    const auto& t = project_.timeline();
    std::string selected;
    if (view_->selection() == CdSelection::event) {
        if (const auto* e = t.find_event(view_->selected_id())) {
            char gain[32];
            std::snprintf(gain, sizeof(gain), "%.1f", e->gain_db);
            gain_field_->set_text(gain);
            mute_box_->set_checked(e->mute);
            fade_in_shape_->set_selected(static_cast<usize>(e->fade_in.shape));
            fade_in_field_->set_text(time_text(mastering::sector_to_samples(e->fade_in.length)));
            fade_out_shape_->set_selected(static_cast<usize>(e->fade_out.shape));
            fade_out_field_->set_text(time_text(mastering::sector_to_samples(e->fade_out.length)));
            const auto* m = t.find_media(e->media);
            selected = "Event " + (m != nullptr ? m->name : std::string()) + ", " +
                       time_text(mastering::sector_to_samples(e->start)) + ", length " +
                       time_text(mastering::sector_to_samples(e->length));
            if (!e->effects.empty()) {
                selected += ", " + std::to_string(e->effects.size()) + " effects";
            }
        }
    } else if (view_->selection() == CdSelection::track) {
        if (const auto* m = t.find_track(view_->selected_id())) {
            title_field_->set_text(m->data.title);
            performer_field_->set_text(m->data.performer);
            isrc_field_->set_text(m->data.isrc);
            pause_field_->set_text(time_text(mastering::sector_to_samples(m->pause)));
            emphasis_box_->set_checked(m->data.pre_emphasis);
            copy_box_->set_checked(m->data.copy_permitted);
            const auto it = std::find(row_tracks_.begin(), row_tracks_.end(), m->id);
            selected = "Track " + std::to_string(it - row_tracks_.begin() + 1) + " at " +
                       time_text(mastering::sector_to_samples(m->position));
        }
    } else if (view_->selection() == CdSelection::index) {
        for (const auto& m : t.indexes()) {
            if (m.id == view_->selected_id()) {
                selected = "Index marker at " + time_text(mastering::sector_to_samples(m.position));
            }
        }
    }
    selection_label_->set_text(selected);
}

/// Enables the controls that fit the state and the selection.
void CdAudioPage::update_controls() {
    const bool idle = state_ == State::idle;
    for (auto* w : project_controls_) {
        w->set_enabled(idle);
    }
    save_button_->set_enabled(idle && (project_.modified() || project_.file().empty()));
    undo_button_->set_enabled(idle && project_.timeline().can_undo());
    redo_button_->set_enabled(idle && project_.timeline().can_redo());
    const bool event = idle && view_->selection() == CdSelection::event;
    for (auto* w : event_controls_) {
        w->set_enabled(event);
    }
    const bool track = idle && view_->selection() == CdSelection::track;
    for (auto* w : track_controls_) {
        w->set_enabled(track);
    }
    view_->set_enabled(idle);
    table_->set_enabled(idle);
    cancel_button_->set_visible(!idle);
    progress_->set_visible(!idle || progress_->progress() > 0.0f);
    play_button_->set_text(playing_ ? "Pause" : "Play");
    relayout();
}

/// Gives "Project Time Remaining: ...", the track count, and the file and its state.
std::string CdAudioPage::status_text() const {
    std::string s = project_.time_remaining_text();
    const usize tracks = project_.timeline().tracks().size();
    s += ", " + std::to_string(tracks) + (tracks == 1 ? " track" : " tracks");
    s += project_.file().empty() ? std::string(", not saved") : ", " + path_to_utf8(project_.file().filename());
    if (project_.modified() && !project_.file().empty()) {
        s += " (changed)";
    }
    return s;
}

/// Gives "Undo" and the name of the last edit.
std::string CdAudioPage::undo_text() const {
    const auto names = project_.timeline().undo_names();
    return names.empty() ? std::string("Undo") : "Undo " + names.front();
}

/// Gives the accessible name of the visible notice: its title and detail.
std::string CdAudioPage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Gives the position of the running player, or of the pause.
f64 CdAudioPage::play_position() const noexcept {
    return source_ ? source_->position() : resume_at_;
}

/// Shows the notice of the kind with the text, and hides the others.
void CdAudioPage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
    for (auto* n : notices_) {
        const bool show = !title.empty() && n->kind() == kind;
        n->set_visible(show);
        if (show) {
            n->set_text(title, detail);
        }
    }
    relayout();
}

/// Formats a sample position in the time format of the page.
std::string CdAudioPage::time_text(s64 samples) const {
    return mastering::format_time(samples, format_);
}

/// Parses a time in the time format of the page and rounds it to a sector.
std::optional<s64> CdAudioPage::parse_sectors(const std::string& text) const {
    const auto samples = mastering::parse_time(text, format_);
    if (!samples || *samples < 0) {
        return std::nullopt;
    }
    return mastering::sector_nearest(*samples);
}

/// Plays from the pause position, or from the cursor.
void CdAudioPage::play() {
    if (playing_) {
        return;
    }
    const f64 from = resume_at_ >= 0.0 ? resume_at_ : static_cast<f64>(mastering::sector_to_samples(view_->cursor()));
    start_preview(from);
}

/// Keeps the position and closes the output.
void CdAudioPage::pause() {
    if (!playing_) {
        return;
    }
    resume_at_ = play_position();
    close_preview();
    view_->set_playhead(resume_at_);
    update_controls();
}

/// Closes the output and forgets the pause position.
void CdAudioPage::stop() {
    close_preview();
    resume_at_ = -1.0;
    view_->set_playhead(-1.0);
    if (position_label_ != nullptr) {
        position_label_->set_text(time_text(mastering::sector_to_samples(view_->cursor())));
    }
    update_controls();
}

/// Clamps the rate and gives it to the player.
void CdAudioPage::set_rate(f64 rate) {
    rate_ = std::clamp(rate, mastering::TimelinePlayer::min_rate, mastering::TimelinePlayer::max_rate);
    if (source_) {
        source_->set_rate(rate_);
    }
    char text[16];
    std::snprintf(text, sizeof(text), "%.2f×", rate_);
    rate_label_->set_text(text);
    shuttle_->set_value(static_cast<f32>(rate_ / 4.0 + 0.5));
    relayout();
}

/// Makes the player of the current plan at the position, and opens and starts the output.
void CdAudioPage::start_preview(f64 position) {
    close_preview();
    auto plan = project_.plan();
    if (!plan.ok()) {
        show_notice(ui::NoticeKind::error, "The disc could not be played", plan.error().message);
        return;
    }
    auto player = mastering::TimelinePlayer::make(plan.value());
    if (!player.ok()) {
        show_notice(ui::NoticeKind::error, "The disc could not be played", player.error().message);
        return;
    }
    player.value()->seek(position);
    player.value()->set_rate(rate_);
    source_ = std::make_unique<CdPreviewSource>(std::move(player).value());
    audio::OutputConfig config;
    config.backend = audio_backend_;
    config.sample_rate = static_cast<u32>(mastering::samples_per_second);
    config.channels = 2;
    config.period_frames = 0;
    config.latency = audio::Latency::safe;
    auto opened = audio::AudioOutput::open(config, *source_);
    if (!opened.ok()) {
        source_.reset();
        show_notice(ui::NoticeKind::error, "No audio output", opened.error().message);
        return;
    }
    output_ = std::move(opened).value();
    if (auto started = output_->start(); !started.ok()) {
        close_preview();
        show_notice(ui::NoticeKind::error, "No audio output", started.error().message);
        return;
    }
    playing_ = true;
    resume_at_ = -1.0;
    root_.context().request_tick_at(0.0);
    update_controls();
}

/// Stops and closes the output, then frees the player.
void CdAudioPage::close_preview() {
    if (output_) {
        (void)output_->stop();
        output_.reset();
    }
    source_.reset();
    playing_ = false;
}

/// Makes the player again at the same position, so that the playback uses the edited timeline.
void CdAudioPage::restart_preview() {
    if (playing_) {
        start_preview(play_position());
    }
}

/// Plays or pauses with Space, undoes with Ctrl+Z, redoes with Ctrl+Y or Ctrl+Shift+Z, splits with S and adds markers
/// with T and I.
bool CdAudioPage::on_key(const ui::KeyEvent& event) {
    const bool ctrl = (event.modifiers & ui::mod_control) != 0;
    const bool shift = (event.modifiers & ui::mod_shift) != 0;
    if (event.key == ui::Key::space) {
        playing_ ? pause() : play();
        return true;
    }
    if (ctrl && (event.character == 'y' || (event.character == 'z' && shift))) {
        redo();
        return true;
    }
    if (ctrl && event.character == 'z') {
        undo();
        return true;
    }
    if (ctrl || event.modifiers != ui::mod_none) {
        return false;
    }
    switch (event.character) {
        case 's': split_at_cursor(); return true;
        case 't': add_track_marker(); return true;
        case 'i': add_index_marker(); return true;
        default: return false;
    }
}

/// Shows the file dialog and calls the function with the chosen paths.
void CdAudioPage::choose(ui::FileDialogOptions options,
                         std::function<void(const std::vector<std::filesystem::path>&)> fn) {
    ui::show_file_dialog(root_.context(), std::move(options), [this, fn = std::move(fn)](ui::FileDialogResult r) {
        if (r.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", r.message);
        }
        if (r.status == ui::FileDialogStatus::chosen && !r.paths.empty()) {
            fn(r.paths);
        }
    });
}

/// Asks for a layout and a repaint.
void CdAudioPage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
