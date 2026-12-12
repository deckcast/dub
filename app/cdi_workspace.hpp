// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Create › CD-i title page: the scene list, the scene editor with its hotspots, the preview
/// that plays the compiled disc, and the commands that open, save and compile a CD-i project.
/// The compile runs on a worker thread; the result comes back through the post function.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/cdi_preview.hpp>
#include <deckcast/dub/cdi_project.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/ui/ui.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dc::dub::app {

/// Shows a CdiPreview: the frame at the size of the widget, with the aspect ratio kept. While it
/// plays, it moves the time on each frame. A click selects the hotspot under the pointer.
class CdiPreviewView : public ui::Widget {
public:
    /// Makes an empty view.
    CdiPreviewView();

    /// Sets the preview to show and the disc that it reads, and starts to play it. nullptr clears
    /// the view.
    void set_preview(std::unique_ptr<fs::BlockSource> disc, std::unique_ptr<CdiPreview> preview);

    /// Gives the preview, or nullptr.
    [[nodiscard]] CdiPreview* preview() noexcept { return preview_.get(); }

    /// Starts or stops the time.
    void set_playing(bool playing) noexcept { playing_ = playing; }

    /// Tells if the time moves.
    [[nodiscard]] bool playing() const noexcept { return playing_; }

    /// Selects a point of the picture, in picture pixels. Gives true when a hotspot was hit.
    bool click_picture(s32 x, s32 y);

    /// Sets the function that runs when the scene or the state changes, for the status text.
    void on_change(std::function<void()> fn) { on_change_ = std::move(fn); }

    /// Gives the last frame as an image, for the tests.
    [[nodiscard]] const std::shared_ptr<const ui::Image>& image() const noexcept { return image_; }

protected:
    /// Wants the picture size, or the space that it gets.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Paints a black area and the frame on it.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;
    /// Sends a click on the picture to the preview.
    bool on_pointer(ui::Context& ctx, const ui::PointerEvent& event) override;
    /// Moves the time while the preview plays.
    bool on_tick(ui::Context& ctx) override;

private:
    /// Gives the place of the picture in the bounds.
    [[nodiscard]] ui::Rect picture_rect() const noexcept;
    /// Makes the image from the frame of the preview.
    void update_image();

    std::unique_ptr<fs::BlockSource> disc_;
    std::unique_ptr<CdiPreview> preview_;
    std::shared_ptr<const ui::Image> image_;
    std::function<void()> on_change_;
    bool playing_{false};
    f64 last_tick_{-1};
};

/// The widgets and the logic of the Create › CD-i title page.
class CdiWorkspace {
public:
    /// Runs a function on the UI thread later.
    using Poster = std::function<void(std::function<void()>)>;

    /// Builds the page into the content column of the shell. Starts with a new project.
    CdiWorkspace(ui::Root& root, ui::Stack& page, Poster post);

    /// Waits for the worker.
    ~CdiWorkspace();

    CdiWorkspace(const CdiWorkspace&) = delete;
    CdiWorkspace& operator=(const CdiWorkspace&) = delete;

    /// Starts a new project with one empty scene.
    void new_project();

    /// Loads a project file.
    Result<void> open_project(const std::filesystem::path& file);

    /// Saves the project to a file, and remembers the file.
    Result<void> save_project(const std::filesystem::path& file);

    /// Sets the project and the file that it came from (the folder of the media files).
    void set_project(CdiProject project, std::filesystem::path file);

    /// Gives the project, with the edits of the user.
    [[nodiscard]] const CdiProject& project() const noexcept { return project_; }

    /// Adds a scene after the selected scene and selects it.
    void add_scene();

    /// Removes the selected scene.
    void remove_scene();

    /// Moves the selected scene up (-1) or down (+1).
    void move_scene(int delta);

    /// Selects a scene and shows it in the editor.
    void select_scene(usize index);

    /// Gives the index of the selected scene.
    [[nodiscard]] usize selected_scene() const noexcept { return scene_; }

    /// Adds a hotspot to the selected scene.
    void add_hotspot();

    /// Compiles the project into memory on the worker and plays it in the preview.
    void start_preview();

    /// Compiles the project into a BIN file and a CUE file next to it, on the worker.
    void make_disc(const std::filesystem::path& bin_file);

    /// Waits until the worker stops. The tests use it.
    void wait_for_worker();

    /// Gives the preview view.
    [[nodiscard]] CdiPreviewView& preview_view() noexcept { return *preview_; }

    /// Gives the text of the message line: the problems, the warnings or the result of the last job.
    [[nodiscard]] const std::string& message() const noexcept { return message_->text(); }

    /// Gives the model of the scene table, for the tests.
    [[nodiscard]] const ui::StringTableModel& scene_model() const noexcept { return *scene_model_; }

private:
    /// Makes the widgets.
    void build(ui::Stack& page);
    /// Makes the scene editor column.
    void build_editor(ui::Stack& column);
    /// Fills the scene table from the project.
    void update_scene_table();
    /// Fills the hotspot table of the selected scene.
    void update_hotspot_table();
    /// Fills the editor fields from the selected scene.
    void load_editor();
    /// Fills the fields of the selected hotspot.
    void load_hotspot();
    /// Updates the target lists with the scene ids.
    void update_targets();
    /// Shows the problems of the project on the message line. Gives true when there are none.
    bool show_problems();
    /// Gives the selected scene, or nullptr.
    CdiScene* scene() noexcept;
    /// Gives the selected hotspot, or nullptr.
    CdiHotspot* hotspot() noexcept;
    /// Asks the user for a media file and puts its path into a field.
    void browse(ui::TextField* field, std::vector<ui::FileFilter> filters, std::function<void(std::string)> set);
    /// Opens the file dialog for a project file.
    void choose_open();
    /// Opens the save dialog for the project file.
    void choose_save();
    /// Opens the save dialog for the disc image.
    void choose_disc();
    /// Runs a job on the worker thread after the last one ends.
    void run(std::function<void()> job);
    /// Shows a text on the message line.
    void set_message(std::string text);
    /// Updates the status text under the preview.
    void update_status();
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Poster post_;
    CdiProject project_;
    std::filesystem::path file_;
    usize scene_{0};
    usize hotspot_{0};
    bool loading_{false};

    std::shared_ptr<ui::StringTableModel> scene_model_;
    std::shared_ptr<ui::StringTableModel> hotspot_model_;
    ui::Label* file_label_{nullptr};
    ui::Label* message_{nullptr};
    ui::TextField* title_{nullptr};
    ui::TextField* publisher_{nullptr};
    ui::SegmentedControl* screen_{nullptr};
    ui::Dropdown* first_{nullptr};
    ui::Table* scenes_{nullptr};
    CdiPreviewView* preview_{nullptr};
    ui::Label* status_{nullptr};
    ui::Button* play_{nullptr};

    ui::TextField* id_{nullptr};
    ui::TextField* name_{nullptr};
    ui::TextField* picture_{nullptr};
    ui::SegmentedControl* coding_{nullptr};
    ui::TextField* overlay_{nullptr};
    ui::SegmentedControl* overlay_coding_{nullptr};
    ui::TextField* audio_{nullptr};
    ui::SegmentedControl* level_{nullptr};
    ui::CheckBox* stereo_{nullptr};
    ui::TextField* hold_{nullptr};
    ui::Dropdown* transition_{nullptr};
    ui::TextField* transition_ms_{nullptr};
    ui::Dropdown* end_kind_{nullptr};
    ui::Dropdown* end_target_{nullptr};
    ui::Table* hotspots_{nullptr};
    ui::TextField* hs_name_{nullptr};
    ui::TextField* hs_x_{nullptr};
    ui::TextField* hs_y_{nullptr};
    ui::TextField* hs_w_{nullptr};
    ui::TextField* hs_h_{nullptr};
    ui::Dropdown* hs_kind_{nullptr};
    ui::Dropdown* hs_target_{nullptr};

    std::thread worker_;
};

}  // namespace dc::dub::app
