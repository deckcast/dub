// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "cdi_workspace.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/cdi_compile.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/cdi.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>

#include "cdi_assets.hpp"

namespace dc::dub::app {
namespace {

/// The names of the transitions, in the order of CdiTransition.
const std::vector<std::string>& transition_names() {
    static const std::vector<std::string> names{"Cut",     "Dissolve",  "Wipe left", "Wipe right",
                                                "Wipe up", "Wipe down", "Mosaic"};
    return names;
}

/// The names of the actions, in the order of CdiActionKind.
const std::vector<std::string>& action_names() {
    static const std::vector<std::string> names{"None", "Go to", "Next scene", "Previous scene", "Quit"};
    return names;
}

/// The file filters of the picture dialog.
std::vector<ui::FileFilter> picture_filters() {
    return {{"Pictures", {"*.png", "*.jpg", "*.jpeg"}}};
}

/// The file filters of the audio dialog.
std::vector<ui::FileFilter> audio_filters() {
    return {{"Audio", {"*.wav", "*.flac", "*.mp3", "*.ogg", "*.aiff", "*.aif", "*.m4a"}}, {"All files", {"*"}}};
}

/// Reads a whole number from a field. Gives the fallback when the text is not a number.
s64 number_of(const std::string& text, s64 fallback) {
    s64 v = 0;
    const auto* end = text.data() + text.size();
    const auto r = std::from_chars(text.data(), end, v);
    return r.ec == std::errc{} && r.ptr == end ? v : fallback;
}

/// Gives the text of a picture coding.
std::string coding_text(CdiPictureCoding c) {
    switch (c) {
        case CdiPictureCoding::dyuv: return "DYUV";
        case CdiPictureCoding::clut7: return "CLUT7";
        case CdiPictureCoding::rl7: return "RL7";
    }
    return "";
}

/// Gives the file name part of a path text, for the tables.
std::string short_name(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

/// Makes a scene id that the project does not use yet: "scene1", "scene2", ...
std::string free_scene_id(const CdiProject& p) {
    for (int i = 1;; ++i) {
        std::string id = "scene" + std::to_string(i);
        if (find_cdi_scene(p, id) < 0) {
            return id;
        }
    }
}

}  // namespace

// --- CdiPreviewView ---------------------------------------------------------------------------

/// Gives the view a name for assistive technology.
CdiPreviewView::CdiPreviewView() {
    set_accessible_name("CD-i preview");
}

/// Keeps the disc and the preview, and shows the first frame.
void CdiPreviewView::set_preview(std::unique_ptr<fs::BlockSource> disc, std::unique_ptr<CdiPreview> preview) {
    preview_.reset();
    disc_ = std::move(disc);
    preview_ = std::move(preview);
    playing_ = preview_ != nullptr;
    last_tick_ = -1;
    update_image();
    if (on_change_) {
        on_change_();
    }
}

/// Sends the click to the preview and shows the new frame.
bool CdiPreviewView::click_picture(s32 x, s32 y) {
    if (!preview_) {
        return false;
    }
    auto hit = preview_->click(x, y);
    const bool ok = hit.ok() && hit.value();
    update_image();
    if (on_change_) {
        on_change_();
    }
    return ok;
}

/// Wants twice the picture size, or less when the space is smaller.
ui::Size CdiPreviewView::measure_content(ui::Context&, ui::Size available) {
    const f32 w = std::min(available.width > 0 ? available.width : 768.0F, 768.0F);
    return {w, w * 280.0F / 384.0F};
}

/// Keeps the 384 : 280 shape (the picture aspect of a PAL player) in the middle of the bounds.
ui::Rect CdiPreviewView::picture_rect() const noexcept {
    const auto& b = bounds();
    const f32 pw = preview_ ? static_cast<f32>(preview_->width()) : 384.0F;
    const f32 ph = preview_ ? static_cast<f32>(preview_->height()) : 280.0F;
    const f32 scale = std::min(b.width / pw, b.height / ph);
    const f32 w = pw * scale;
    const f32 h = ph * scale;
    return {b.x + (b.width - w) / 2, b.y + (b.height - h) / 2, w, h};
}

/// Paints the black screen and the frame.
void CdiPreviewView::paint(ui::Painter& painter, ui::Context&) const {
    painter.fill_rect(bounds(), ui::Color{0, 0, 0, 255}, 4);
    if (image_) {
        painter.draw_image(image_, picture_rect());
    }
}

/// Changes a click into picture pixels and sends it to the preview.
bool CdiPreviewView::on_pointer(ui::Context& ctx, const ui::PointerEvent& event) {
    if (event.type != ui::PointerType::down || event.button != ui::PointerButton::left || !preview_) {
        return false;
    }
    const auto r = picture_rect();
    if (r.width <= 0 || r.height <= 0) {
        return false;
    }
    const auto x = static_cast<s32>((event.position.x - r.x) * static_cast<f32>(preview_->width()) / r.width);
    const auto y = static_cast<s32>((event.position.y - r.y) * static_cast<f32>(preview_->height()) / r.height);
    click_picture(x, y);
    ctx.invalidate();
    return true;
}

/// Moves the time by the frame clock, at about 25 frames a second.
bool CdiPreviewView::on_tick(ui::Context& ctx) {
    if (!preview_ || !playing_ || preview_->finished()) {
        last_tick_ = -1;
        return false;
    }
    const f64 now = ctx.now();
    ctx.request_tick_at(now + 0.04);
    if (last_tick_ < 0) {
        last_tick_ = now;
        return false;
    }
    const usize scene = preview_->scene();
    auto moved = preview_->advance(std::min(now - last_tick_, 0.25));
    last_tick_ = now;
    if (!moved) {
        playing_ = false;
    }
    update_image();
    if (on_change_ && (scene != preview_->scene() || preview_->finished() || !playing_)) {
        on_change_();
    }
    return true;
}

/// Copies the RGB frame into a new image.
void CdiPreviewView::update_image() {
    if (!preview_) {
        image_.reset();
        return;
    }
    const auto& f = preview_->frame();
    auto img = std::make_shared<ui::Image>();
    img->width = static_cast<int>(preview_->width());
    img->height = static_cast<int>(preview_->height());
    img->pixels.resize(f.size() / 3);
    for (usize i = 0; i < img->pixels.size(); ++i) {
        img->pixels[i] = ui::Color{f[i * 3], f[i * 3 + 1], f[i * 3 + 2], 255};
    }
    image_ = std::move(img);
}

// --- CdiWorkspace -----------------------------------------------------------------------------

/// Builds the widgets and starts a new project.
CdiWorkspace::CdiWorkspace(ui::Root& root, ui::Stack& page, Poster post) : root_(root), post_(std::move(post)) {
    scene_model_ = std::make_shared<ui::StringTableModel>();
    hotspot_model_ = std::make_shared<ui::StringTableModel>();
    build(page);
    new_project();
}

/// Waits for the job on the worker.
CdiWorkspace::~CdiWorkspace() {
    wait_for_worker();
}

/// Makes the header, the project row, and the three columns: scenes, preview, editor.
void CdiWorkspace::build(ui::Stack& page) {
    page.set_gap(10.0F);
    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("CD-i title", ui::TextRole::heading);
    file_label_ = &header.emplace<ui::Label>("", ui::TextRole::caption);
    file_label_->set_flex(1);
    header.emplace<ui::Button>("New").on_click([this] { new_project(); });
    header.emplace<ui::Button>("Open...").on_click([this] { choose_open(); });
    header.emplace<ui::Button>("Save").on_click([this] {
        if (file_.empty()) {
            choose_save();
        } else if (auto ok = save_project(file_); !ok) {
            set_message("The project was not saved: " + ok.error().message);
        }
    });
    header.emplace<ui::Button>("Save as...").on_click([this] { choose_save(); });
    header.emplace<ui::Button>("Make disc...", ui::ButtonKind::primary).on_click([this] { choose_disc(); });

    auto& project_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    project_row.set_align(ui::Align::center);
    title_ = &project_row.emplace<ui::TextField>("", "Title (the volume label)");
    title_->set_flex(2);
    title_->on_change([this](const std::string& t) { project_.title = t; });
    publisher_ = &project_row.emplace<ui::TextField>("", "Publisher");
    publisher_->set_flex(2);
    publisher_->on_change([this](const std::string& t) { project_.publisher = t; });
    screen_ = &project_row.emplace<ui::SegmentedControl>(std::vector<std::string>{"PAL", "NTSC"});
    screen_->on_change([this](int i) { project_.screen = i == 1 ? CdiScreen::ntsc : CdiScreen::pal; });
    project_row.emplace<ui::Label>("First scene", ui::TextRole::caption);
    first_ = &project_row.emplace<ui::Dropdown>(std::vector<std::string>{""});
    first_->set_fixed_size({150, 0});
    first_->on_change([this](usize i) {
        if (!loading_ && i < project_.scenes.size()) {
            project_.first_scene = project_.scenes[i].id;
        }
    });

    message_ = &page.emplace<ui::Label>("", ui::TextRole::caption);
    message_->set_wrap(true);

    auto& columns = page.emplace<ui::Stack>(ui::Axis::horizontal, 14.0F);
    columns.set_flex(1);
    columns.set_align(ui::Align::stretch);

    // Scenes.
    auto& left = columns.emplace<ui::Stack>(ui::Axis::vertical, 6.0F);
    left.set_fixed_size({300, 0});
    left.emplace<ui::Label>("Scenes", ui::TextRole::heading);
    scenes_ = &left.emplace<ui::Table>(std::vector<ui::Column>{{"Id", 90, 1, ui::TextAlign::left, false, false},
                                                               {"Picture", 110, 1, ui::TextAlign::left, false, false},
                                                               {"Coding", 60, 0, ui::TextAlign::left, false, false}},
                                       scene_model_, ui::SelectionMode::single);
    scenes_->set_flex(1);
    scenes_->on_selection_change([this] {
        const auto rows = scenes_->selected_rows();
        if (!rows.empty() && rows.front() != scene_) {
            select_scene(rows.front());
        }
    });
    auto& scene_buttons = left.emplace<ui::Stack>(ui::Axis::horizontal, 6.0F);
    scene_buttons.emplace<ui::Button>("Add").on_click([this] { add_scene(); });
    scene_buttons.emplace<ui::Button>("Remove").on_click([this] { remove_scene(); });
    scene_buttons.emplace<ui::Button>("Up").on_click([this] { move_scene(-1); });
    scene_buttons.emplace<ui::Button>("Down").on_click([this] { move_scene(1); });

    // Preview.
    auto& middle = columns.emplace<ui::Stack>(ui::Axis::vertical, 6.0F);
    middle.set_flex(1);
    middle.emplace<ui::Label>("Preview", ui::TextRole::heading);
    preview_ = &middle.emplace<CdiPreviewView>();
    preview_->on_change([this] { update_status(); });
    auto& preview_row = middle.emplace<ui::Stack>(ui::Axis::horizontal, 6.0F);
    preview_row.set_align(ui::Align::center);
    preview_row.emplace<ui::Button>("Compile and play", ui::ButtonKind::primary).on_click([this] { start_preview(); });
    play_ = &preview_row.emplace<ui::Button>("Pause");
    play_->on_click([this] {
        preview_->set_playing(!preview_->playing());
        update_status();
    });
    status_ = &preview_row.emplace<ui::Label>("Not compiled", ui::TextRole::caption);
    status_->set_flex(1);
    middle
        .emplace<ui::Label>("Click the preview to select a hotspot. The preview does not play the audio yet.",
                            ui::TextRole::caption)
        .set_wrap(true);

    // Scene editor.
    auto& scroll = columns.emplace<ui::ScrollView>();
    scroll.set_fixed_size({380, 0});
    auto& right = scroll.set_content(std::make_unique<ui::Stack>(ui::Axis::vertical, 6.0F));
    build_editor(right);
}

/// Makes the fields of the scene editor and of the hotspots.
void CdiWorkspace::build_editor(ui::Stack& column) {
    column.emplace<ui::Label>("Scene", ui::TextRole::heading);
    auto field_row = [&column](const char* label) -> ui::Stack& {
        auto& row = column.emplace<ui::Stack>(ui::Axis::horizontal, 6.0F);
        row.set_align(ui::Align::center);
        row.emplace<ui::Label>(label, ui::TextRole::caption).set_fixed_size({90, 0});
        return row;
    };

    auto& id_row = field_row("Id");
    id_ = &id_row.emplace<ui::TextField>("", "a-z, 0-9, _");
    id_->set_flex(1);
    id_->on_change([this](const std::string& t) {
        if (auto* s = scene(); s && !loading_) {
            const auto old = s->id;
            s->id = t;
            // Keep the links to this scene.
            if (project_.first_scene == old) {
                project_.first_scene = t;
            }
            for (auto& other : project_.scenes) {
                if (other.on_end.target == old) {
                    other.on_end.target = t;
                }
                for (auto& h : other.hotspots) {
                    if (h.action.target == old) {
                        h.action.target = t;
                    }
                }
            }
            update_scene_table();
            update_targets();
        }
    });
    auto& name_row = field_row("Name");
    name_ = &name_row.emplace<ui::TextField>("", "A name for you");
    name_->set_flex(1);
    name_->on_change([this](const std::string& t) {
        if (auto* s = scene(); s && !loading_) {
            s->name = t;
        }
    });

    auto& pic_row = field_row("Picture");
    picture_ = &pic_row.emplace<ui::TextField>("", "PNG or JPEG");
    picture_->set_flex(1);
    picture_->on_change([this](const std::string& t) {
        if (auto* s = scene(); s && !loading_) {
            s->picture = t;
            update_scene_table();
        }
    });
    pic_row.emplace<ui::Button>("...").on_click([this] {
        browse(picture_, picture_filters(), [this](std::string p) {
            if (auto* s = scene()) {
                s->picture = std::move(p);
                update_scene_table();
            }
        });
    });
    auto& coding_row = field_row("Coding");
    coding_ = &coding_row.emplace<ui::SegmentedControl>(std::vector<std::string>{"DYUV", "CLUT7", "RL7"});
    coding_->on_change([this](int i) {
        if (auto* s = scene(); s && !loading_) {
            s->coding = static_cast<CdiPictureCoding>(i);
            update_scene_table();
        }
    });

    auto& ov_row = field_row("Overlay");
    overlay_ = &ov_row.emplace<ui::TextField>("", "Optional: buttons on plane B");
    overlay_->set_flex(1);
    overlay_->on_change([this](const std::string& t) {
        if (auto* s = scene(); s && !loading_) {
            s->overlay = t;
        }
    });
    ov_row.emplace<ui::Button>("...").on_click([this] {
        browse(overlay_, picture_filters(), [this](std::string p) {
            if (auto* s = scene()) {
                s->overlay = std::move(p);
            }
        });
    });
    auto& ovc_row = field_row("Overlay coding");
    overlay_coding_ = &ovc_row.emplace<ui::SegmentedControl>(std::vector<std::string>{"CLUT7", "RL7"});
    overlay_coding_->on_change([this](int i) {
        if (auto* s = scene(); s && !loading_) {
            s->overlay_coding = i == 0 ? CdiPictureCoding::clut7 : CdiPictureCoding::rl7;
        }
    });
    column.emplace<ui::Label>("The top-left colour of the overlay is transparent.", ui::TextRole::caption)
        .set_wrap(true);

    auto& audio_row = field_row("Audio");
    audio_ = &audio_row.emplace<ui::TextField>("", "Optional");
    audio_->set_flex(1);
    audio_->on_change([this](const std::string& t) {
        if (auto* s = scene(); s && !loading_) {
            s->audio = t;
        }
    });
    audio_row.emplace<ui::Button>("...").on_click([this] {
        browse(audio_, audio_filters(), [this](std::string p) {
            if (auto* s = scene()) {
                s->audio = std::move(p);
            }
        });
    });
    auto& level_row = field_row("Audio level");
    level_ = &level_row.emplace<ui::SegmentedControl>(std::vector<std::string>{"A", "B", "C"}, 2);
    level_->on_change([this](int i) {
        if (auto* s = scene(); s && !loading_) {
            s->audio_format.level = static_cast<formats::CdiAudioLevel>(i);
        }
    });
    stereo_ = &level_row.emplace<ui::CheckBox>("Stereo");
    stereo_->on_change([this](bool on) {
        if (auto* s = scene(); s && !loading_) {
            s->audio_format.stereo = on;
        }
    });

    auto& hold_row = field_row("Hold (ms)");
    hold_ = &hold_row.emplace<ui::TextField>("", "0: until the audio ends");
    hold_->set_flex(1);
    hold_->on_change([this](const std::string& t) {
        if (auto* s = scene(); s && !loading_) {
            s->hold_ms = static_cast<u32>(std::max<s64>(0, number_of(t, 0)));
        }
    });
    auto& tr_row = field_row("Transition");
    transition_ = &tr_row.emplace<ui::Dropdown>(transition_names());
    transition_->set_flex(1);
    transition_->on_change([this](usize i) {
        if (auto* s = scene(); s && !loading_) {
            s->transition = static_cast<CdiTransition>(i);
        }
    });
    transition_ms_ = &tr_row.emplace<ui::TextField>("", "ms");
    transition_ms_->set_fixed_size({70, 0});
    transition_ms_->on_change([this](const std::string& t) {
        if (auto* s = scene(); s && !loading_) {
            s->transition_ms = static_cast<u32>(std::clamp<s64>(number_of(t, 0), 0, 60000));
        }
    });
    auto& end_row = field_row("At the end");
    end_kind_ = &end_row.emplace<ui::Dropdown>(action_names());
    end_kind_->set_flex(1);
    end_kind_->on_change([this](usize i) {
        if (auto* s = scene(); s && !loading_) {
            s->on_end.kind = static_cast<CdiActionKind>(i);
        }
    });
    end_target_ = &end_row.emplace<ui::Dropdown>(std::vector<std::string>{""});
    end_target_->set_fixed_size({120, 0});
    end_target_->on_change([this](usize i) {
        if (auto* s = scene(); s && !loading_ && i < project_.scenes.size()) {
            s->on_end.target = project_.scenes[i].id;
        }
    });

    column.emplace<ui::Label>("Hotspots", ui::TextRole::heading);
    hotspots_ =
        &column.emplace<ui::Table>(std::vector<ui::Column>{{"Name", 80, 1, ui::TextAlign::left, false, false},
                                                           {"Area", 120, 1, ui::TextAlign::left, false, false},
                                                           {"Action", 100, 1, ui::TextAlign::left, false, false}},
                                   hotspot_model_, ui::SelectionMode::single);
    hotspots_->set_fixed_size({0, 120});
    hotspots_->on_selection_change([this] {
        const auto rows = hotspots_->selected_rows();
        if (!rows.empty()) {
            hotspot_ = rows.front();
            load_hotspot();
        }
    });
    auto& hs_buttons = column.emplace<ui::Stack>(ui::Axis::horizontal, 6.0F);
    hs_buttons.emplace<ui::Button>("Add hotspot").on_click([this] { add_hotspot(); });
    hs_buttons.emplace<ui::Button>("Remove hotspot").on_click([this] {
        if (auto* s = scene(); s && hotspot_ < s->hotspots.size()) {
            s->hotspots.erase(s->hotspots.begin() + static_cast<std::ptrdiff_t>(hotspot_));
            hotspot_ = hotspot_ > 0 ? hotspot_ - 1 : 0;
            update_hotspot_table();
            load_hotspot();
        }
    });

    auto& hn_row = field_row("Name");
    hs_name_ = &hn_row.emplace<ui::TextField>("", "Hotspot name");
    hs_name_->set_flex(1);
    hs_name_->on_change([this](const std::string& t) {
        if (auto* h = hotspot(); h && !loading_) {
            h->name = t;
            update_hotspot_table();
        }
    });
    auto& area_row = field_row("x, y, w, h");
    auto number_field = [this, &area_row](s32 CdiRect::*member) {
        auto* f = &area_row.emplace<ui::TextField>("", "0");
        f->set_flex(1);
        f->on_change([this, member](const std::string& t) {
            if (auto* h = hotspot(); h && !loading_) {
                h->area.*member = static_cast<s32>(std::clamp<s64>(number_of(t, 0), -1000, 1000));
                update_hotspot_table();
            }
        });
        return f;
    };
    hs_x_ = number_field(&CdiRect::x);
    hs_y_ = number_field(&CdiRect::y);
    hs_w_ = number_field(&CdiRect::width);
    hs_h_ = number_field(&CdiRect::height);
    auto& act_row = field_row("Action");
    hs_kind_ = &act_row.emplace<ui::Dropdown>(action_names());
    hs_kind_->set_flex(1);
    hs_kind_->on_change([this](usize i) {
        if (auto* h = hotspot(); h && !loading_) {
            h->action.kind = static_cast<CdiActionKind>(i);
            update_hotspot_table();
        }
    });
    hs_target_ = &act_row.emplace<ui::Dropdown>(std::vector<std::string>{""});
    hs_target_->set_fixed_size({120, 0});
    hs_target_->on_change([this](usize i) {
        if (auto* h = hotspot(); h && !loading_ && i < project_.scenes.size()) {
            h->action.target = project_.scenes[i].id;
            update_hotspot_table();
        }
    });
    column.emplace<ui::Label>("Areas are in screen pixels: 384 × 280 (PAL) or 384 × 240 (NTSC).", ui::TextRole::caption)
        .set_wrap(true);
}

/// Makes a project with one scene that has no picture yet.
void CdiWorkspace::new_project() {
    CdiProject p;
    p.title = "NEW_TITLE";
    CdiScene s;
    s.id = "scene1";
    p.scenes.push_back(s);
    p.first_scene = s.id;
    set_project(std::move(p), {});
    set_message("New project. Add pictures to the scenes, then compile and play.");
}

/// Loads the file and shows the project.
Result<void> CdiWorkspace::open_project(const std::filesystem::path& file) {
    auto p = load_cdi_project(file);
    if (!p) {
        return p.error();
    }
    set_project(std::move(p).value(), file);
    set_message("Opened " + path_to_utf8(file.filename()) + ".");
    return {};
}

/// Writes the project as JSON and remembers the file.
Result<void> CdiWorkspace::save_project(const std::filesystem::path& file) {
    if (auto ok = save_cdi_project(project_, file); !ok) {
        return ok;
    }
    file_ = file;
    file_label_->set_text(path_to_utf8(file_));
    set_message("Saved " + path_to_utf8(file.filename()) + ".");
    return {};
}

/// Replaces the project and fills all the widgets.
void CdiWorkspace::set_project(CdiProject project, std::filesystem::path file) {
    project_ = std::move(project);
    file_ = std::move(file);
    loading_ = true;
    title_->set_text(project_.title);
    publisher_->set_text(project_.publisher);
    screen_->set_selected(project_.screen == CdiScreen::ntsc ? 1 : 0);
    loading_ = false;
    file_label_->set_text(file_.empty() ? "Not saved" : path_to_utf8(file_));
    scene_ = 0;
    hotspot_ = 0;
    preview_->set_preview(nullptr, nullptr);
    update_scene_table();
    update_targets();
    load_editor();
    if (!project_.scenes.empty()) {
        scenes_->select(root_.context(), 0);
    }
    update_status();
}

/// Adds a scene after the selected one, with a new id.
void CdiWorkspace::add_scene() {
    CdiScene s;
    s.id = free_scene_id(project_);
    const usize at = project_.scenes.empty() ? 0 : scene_ + 1;
    project_.scenes.insert(project_.scenes.begin() + static_cast<std::ptrdiff_t>(at), s);
    if (project_.first_scene.empty()) {
        project_.first_scene = s.id;
    }
    update_scene_table();
    update_targets();
    select_scene(at);
}

/// Removes the selected scene. The project keeps at least one scene.
void CdiWorkspace::remove_scene() {
    if (project_.scenes.size() <= 1 || scene_ >= project_.scenes.size()) {
        set_message("A title needs at least one scene.");
        return;
    }
    const auto id = project_.scenes[scene_].id;
    project_.scenes.erase(project_.scenes.begin() + static_cast<std::ptrdiff_t>(scene_));
    if (project_.first_scene == id) {
        project_.first_scene = project_.scenes.front().id;
    }
    update_scene_table();
    update_targets();
    select_scene(std::min(scene_, project_.scenes.size() - 1));
}

/// Swaps the selected scene with the one before or after it.
void CdiWorkspace::move_scene(int delta) {
    const auto to = static_cast<s64>(scene_) + delta;
    if (to < 0 || to >= static_cast<s64>(project_.scenes.size())) {
        return;
    }
    std::swap(project_.scenes[scene_], project_.scenes[static_cast<usize>(to)]);
    update_scene_table();
    update_targets();
    select_scene(static_cast<usize>(to));
}

/// Shows the scene in the editor and selects its row.
void CdiWorkspace::select_scene(usize index) {
    if (index >= project_.scenes.size()) {
        return;
    }
    scene_ = index;
    hotspot_ = 0;
    const auto rows = scenes_->selected_rows();
    if (rows.empty() || rows.front() != index) {
        scenes_->select(root_.context(), index);
    }
    load_editor();
    relayout();
}

/// Adds a hotspot in the middle of the screen to the selected scene.
void CdiWorkspace::add_hotspot() {
    auto* s = scene();
    if (!s) {
        return;
    }
    CdiHotspot h;
    h.name = "hotspot" + std::to_string(s->hotspots.size() + 1);
    h.area = {142, 110, 100, 60};
    s->hotspots.push_back(h);
    hotspot_ = s->hotspots.size() - 1;
    update_hotspot_table();
    load_hotspot();
}

/// Checks the project, then compiles it into memory on the worker. The preview opens the disc.
void CdiWorkspace::start_preview() {
    if (!show_problems()) {
        return;
    }
    set_message("Compiling...");
    run([this, project = project_, folder = file_.parent_path()] {
        FileCdiAssets assets(folder);
        fs::MemorySink sink(fs::kCdiRawSector);
        auto disc = compile_cdi_project(project, assets, sink);
        std::string text;
        std::unique_ptr<fs::BlockSource> source;
        std::unique_ptr<CdiPreview> preview;
        if (!disc) {
            text = "The compile failed: " + disc.error().message;
        } else {
            source = std::make_unique<fs::MemorySource>(sink.take(), fs::kCdiRawSector);
            auto opened = CdiPreview::open(*source);
            if (!opened) {
                text = "The preview did not open the disc: " + opened.error().message;
            } else {
                preview = std::move(opened).value();
                char line[120];
                std::snprintf(line, sizeof line, "Compiled: %.1f s of records.", disc.value().play_seconds);
                text = line;
                for (const auto& w : disc.value().warnings) {
                    text += " " + w.scene + ": " + w.message;
                }
            }
        }
        // The disc and the preview go to the UI thread; shared_ptr makes the function copyable.
        auto shared = std::make_shared<std::pair<std::unique_ptr<fs::BlockSource>, std::unique_ptr<CdiPreview>>>(
            std::move(source), std::move(preview));
        post_([this, shared, text] {
            if (shared->second) {
                preview_->set_preview(std::move(shared->first), std::move(shared->second));
            }
            set_message(text);
            update_status();
        });
    });
}

/// Checks the project, then compiles it into the BIN file and writes the CUE file next to it.
void CdiWorkspace::make_disc(const std::filesystem::path& bin_file) {
    if (!show_problems()) {
        return;
    }
    set_message("Making the disc image...");
    run([this, project = project_, folder = file_.parent_path(), bin_file] {
        std::string text;
        auto sink = fs::FileSink::create(bin_file, fs::kCdiRawSector);
        if (!sink) {
            text = "The image file did not open: " + sink.error().message;
        } else {
            FileCdiAssets assets(folder);
            auto disc = compile_cdi_project(project, assets, *sink.value());
            sink.value().reset();
            if (!disc) {
                text = "The compile failed: " + disc.error().message;
            } else {
                auto cue = bin_file;
                cue.replace_extension(".cue");
                std::ofstream(cue) << cdi_cue_sheet(path_to_utf8(bin_file.filename()));
                text = "Wrote " + path_to_utf8(bin_file.filename()) + " and " + path_to_utf8(cue.filename()) + ".";
                for (const auto& w : disc.value().warnings) {
                    text += " " + w.scene + ": " + w.message;
                }
            }
        }
        post_([this, text] { set_message(text); });
    });
}

/// Joins the worker thread when it runs.
void CdiWorkspace::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Fills the rows of the scene table.
void CdiWorkspace::update_scene_table() {
    std::vector<std::vector<std::string>> rows;
    for (const auto& s : project_.scenes) {
        rows.push_back({s.id, s.picture.empty() ? "(none)" : short_name(s.picture), coding_text(s.coding)});
    }
    scene_model_->set_rows(std::move(rows));
    scenes_->rows_changed(root_.context());
    relayout();
}

/// Fills the rows of the hotspot table.
void CdiWorkspace::update_hotspot_table() {
    std::vector<std::vector<std::string>> rows;
    if (const auto* s = scene()) {
        for (const auto& h : s->hotspots) {
            std::string action = action_names()[static_cast<usize>(h.action.kind)];
            if (h.action.kind == CdiActionKind::go_to) {
                action += " " + h.action.target;
            }
            rows.push_back({h.name,
                            std::to_string(h.area.x) + ", " + std::to_string(h.area.y) + " " +
                                std::to_string(h.area.width) + "×" + std::to_string(h.area.height),
                            action});
        }
    }
    hotspot_model_->set_rows(std::move(rows));
    hotspots_->rows_changed(root_.context());
    relayout();
}

/// Puts the values of the selected scene into the editor.
void CdiWorkspace::load_editor() {
    const auto* s = scene();
    loading_ = true;
    id_->set_text(s ? s->id : "");
    name_->set_text(s ? s->name : "");
    picture_->set_text(s ? s->picture : "");
    coding_->set_selected(s ? static_cast<int>(s->coding) : 0);
    overlay_->set_text(s ? s->overlay : "");
    overlay_coding_->set_selected(s && s->overlay_coding == CdiPictureCoding::rl7 ? 1 : 0);
    audio_->set_text(s ? s->audio : "");
    level_->set_selected(s ? static_cast<int>(s->audio_format.level) : 2);
    stereo_->set_checked(s && s->audio_format.stereo);
    hold_->set_text(s ? std::to_string(s->hold_ms) : "");
    transition_->set_selected(s ? static_cast<usize>(s->transition) : 0);
    transition_ms_->set_text(s ? std::to_string(s->transition_ms) : "");
    end_kind_->set_selected(s ? static_cast<usize>(s->on_end.kind) : 0);
    const auto end = s ? find_cdi_scene(project_, s->on_end.target) : -1;
    end_target_->set_selected(end >= 0 ? static_cast<usize>(end) : 0);
    loading_ = false;
    update_hotspot_table();
    load_hotspot();
}

/// Puts the values of the selected hotspot into its fields.
void CdiWorkspace::load_hotspot() {
    const auto* h = hotspot();
    loading_ = true;
    hs_name_->set_text(h ? h->name : "");
    hs_x_->set_text(h ? std::to_string(h->area.x) : "");
    hs_y_->set_text(h ? std::to_string(h->area.y) : "");
    hs_w_->set_text(h ? std::to_string(h->area.width) : "");
    hs_h_->set_text(h ? std::to_string(h->area.height) : "");
    hs_kind_->set_selected(h ? static_cast<usize>(h->action.kind) : 0);
    const auto t = h ? find_cdi_scene(project_, h->action.target) : -1;
    hs_target_->set_selected(t >= 0 ? static_cast<usize>(t) : 0);
    loading_ = false;
    for (auto* w : std::initializer_list<ui::Widget*>{hs_name_, hs_x_, hs_y_, hs_w_, hs_h_, hs_kind_, hs_target_}) {
        w->set_enabled(h != nullptr);
    }
    if (h && hotspots_->selected_rows() != std::vector<usize>{hotspot_}) {
        hotspots_->select(root_.context(), hotspot_);
    }
    relayout();
}

/// Puts the scene ids into the first-scene list and the two target lists.
void CdiWorkspace::update_targets() {
    std::vector<std::string> ids;
    for (const auto& s : project_.scenes) {
        ids.push_back(s.id);
    }
    if (ids.empty()) {
        ids.emplace_back("");
    }
    loading_ = true;
    first_->set_options(ids);
    end_target_->set_options(ids);
    hs_target_->set_options(ids);
    const auto first = find_cdi_scene(project_, project_.first_scene);
    first_->set_selected(first >= 0 ? static_cast<usize>(first) : 0);
    loading_ = false;
    load_editor();
}

/// Lists the problems of validate_cdi_project on the message line.
bool CdiWorkspace::show_problems() {
    const auto issues = validate_cdi_project(project_);
    if (issues.empty()) {
        return true;
    }
    std::string text = "Fix these problems first:";
    for (const auto& i : issues) {
        text += " " + (i.scene.empty() ? std::string("Project") : "Scene " + i.scene) + ": " + i.message;
    }
    set_message(text);
    return false;
}

/// Gives the selected scene, or nullptr.
CdiScene* CdiWorkspace::scene() noexcept {
    return scene_ < project_.scenes.size() ? &project_.scenes[scene_] : nullptr;
}

/// Gives the selected hotspot of the selected scene, or nullptr.
CdiHotspot* CdiWorkspace::hotspot() noexcept {
    auto* s = scene();
    return s && hotspot_ < s->hotspots.size() ? &s->hotspots[hotspot_] : nullptr;
}

/// Shows the open dialog. The chosen path is made relative to the project folder when it is inside it.
void CdiWorkspace::browse(ui::TextField* field, std::vector<ui::FileFilter> filters,
                          std::function<void(std::string)> set) {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.filters = std::move(filters);
    options.folder = file_.parent_path();
    ui::show_file_dialog(root_.context(), std::move(options),
                         [this, field, set = std::move(set)](ui::FileDialogResult r) {
                             if (r.status != ui::FileDialogStatus::chosen || r.paths.empty()) {
                                 return;
                             }
                             auto p = r.paths.front();
                             if (!file_.empty()) {
                                 std::error_code ec;
                                 const auto rel = std::filesystem::relative(p, file_.parent_path(), ec);
                                 if (!ec && !rel.empty() && *rel.begin() != "..") {
                                     p = rel;
                                 }
                             }
                             auto text = path_to_utf8(p);
                             std::replace(text.begin(), text.end(), '\\', '/');
                             loading_ = true;
                             field->set_text(text);
                             loading_ = false;
                             set(text);
                             relayout();
                         });
}

/// Asks for a project file and opens it.
void CdiWorkspace::choose_open() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Open a CD-i project";
    options.filters = {{"CD-i projects", {"*.dcdi", "*.json"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult r) {
        if (r.status == ui::FileDialogStatus::chosen && !r.paths.empty()) {
            if (auto ok = open_project(r.paths.front()); !ok) {
                set_message("The project did not open: " + ok.error().message);
            }
        }
    });
}

/// Asks for a file name and saves the project.
void CdiWorkspace::choose_save() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Save the CD-i project";
    options.file_name = project_.title.empty() ? "title.dcdi" : project_.title + ".dcdi";
    options.filters = {{"CD-i projects", {"*.dcdi"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult r) {
        if (r.status == ui::FileDialogStatus::chosen && !r.paths.empty()) {
            if (auto ok = save_project(r.paths.front()); !ok) {
                set_message("The project was not saved: " + ok.error().message);
            }
        }
    });
}

/// Asks for the name of the BIN file and makes the disc.
void CdiWorkspace::choose_disc() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Make the CD-i disc image";
    options.file_name = (project_.title.empty() ? std::string("title") : project_.title) + ".bin";
    options.filters = {{"BIN and CUE", {"*.bin"}}};
    options.folder = file_.parent_path();
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult r) {
        if (r.status == ui::FileDialogStatus::chosen && !r.paths.empty()) {
            make_disc(r.paths.front());
        }
    });
}

/// Waits for the last job, then starts a thread for the new one.
void CdiWorkspace::run(std::function<void()> job) {
    wait_for_worker();
    worker_ = std::thread(std::move(job));
}

/// Shows the text and asks for a layout.
void CdiWorkspace::set_message(std::string text) {
    message_->set_text(std::move(text));
    relayout();
}

/// Shows the scene, the time and the state of the preview.
void CdiWorkspace::update_status() {
    auto* p = preview_->preview();
    if (!p) {
        status_->set_text("Not compiled");
        play_->set_enabled(false);
    } else if (p->finished()) {
        status_->set_text("The title ended (quit).");
        play_->set_enabled(false);
    } else {
        const usize n = p->scene();
        const auto id = n < project_.scenes.size() ? project_.scenes[n].id : std::to_string(n);
        status_->set_text("Scene " + id + (preview_->playing() ? ", playing" : ", paused"));
        play_->set_enabled(true);
        play_->set_text(preview_->playing() ? "Pause" : "Play");
    }
    relayout();
}

/// Asks the root for a new layout and a repaint.
void CdiWorkspace::relayout() {
    root_.context().invalidate_layout();
}

}  // namespace dc::dub::app
