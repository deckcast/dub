// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dvd_menu_view.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/dvd_project.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

namespace dc::dub::app {

namespace {

/// One pixel of the 720-pixel frame, in frame units: the step of an arrow key in edit mode.
constexpr f64 kNudge = 1.0 / 720.0;

/// Converts a colour of the project to a colour of the window.
ui::Color to_color(const dvd::Rgba& c) noexcept {
    return {c.r, c.g, c.b, c.a};
}

/// Gives the text of a menu item for the canvas: the text, the label of a button, or the file name of a picture.
std::string item_text(const dvd::MenuItem& item) {
    if (const auto* text = std::get_if<dvd::TextItem>(&item.content)) {
        return text->text;
    }
    if (const auto* button = item.button()) {
        return button->label;
    }
    if (const auto* picture = std::get_if<dvd::PictureItem>(&item.content)) {
        return path_to_utf8(path_from_utf8(picture->path).filename());
    }
    return {};
}

/// Gives the text style of a menu item, or nullptr for a picture.
const dvd::TextStyle* item_style(const dvd::MenuItem& item) {
    if (const auto* text = std::get_if<dvd::TextItem>(&item.content)) {
        return &text->style;
    }
    if (const auto* button = item.button()) {
        return &button->style;
    }
    return nullptr;
}

/// Makes a text style of a size and a weight.
ui::TextStyle text_style(f32 size, f32 weight, bool tabular = false) {
    ui::TextStyle style;
    style.size = size;
    style.weight = weight;
    style.tabular = tabular;
    return style;
}

/// Gives the time in ticks of a time in seconds of the window clock.
s64 seconds_to_ticks(f64 seconds) {
    return static_cast<s64>(std::llround(seconds * static_cast<f64>(dvd::kTicksPerSecond)));
}

}  // namespace

/// Fits the shape of the aspect into the bounds and centres it.
ui::Rect dvd_frame_rect(const ui::Rect& bounds, dvd::Aspect aspect) noexcept {
    const f32 shape = aspect == dvd::Aspect::widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    f32 width = bounds.width;
    f32 height = width / shape;
    if (height > bounds.height) {
        height = bounds.height;
        width = height * shape;
    }
    return {bounds.x + (bounds.width - width) / 2.0f, bounds.y + (bounds.height - height) / 2.0f, width, height};
}

/// Searches the items from the top of the z-order.
u64 dvd_item_at(const dvd::MenuPage& page, f64 x, f64 y, bool buttons_only) noexcept {
    for (auto it = page.items.rbegin(); it != page.items.rend(); ++it) {
        if (buttons_only && it->button() == nullptr) {
            continue;
        }
        const auto& r = it->rect;
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
            return it->id;
        }
    }
    return 0;
}

/// Keeps the project and shows its first menu.
void DvdMenuView::set_project(dvd::Project* project) {
    project_ = project;
    player_ = nullptr;
    drag_ = Drag::none;
    show_page(project_ != nullptr && !project_->menus.empty() ? project_->menus.front().id : 0, 0);
}

/// Keeps the menu and the page, and clears the selection.
void DvdMenuView::show_page(u64 menu, u32 page) {
    menu_ = menu;
    page_ = page;
    if (selected_ != 0) {
        selected_ = 0;
        if (on_select_) {
            on_select_();
        }
    }
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Keeps the item when it is on the shown page, and calls the selection function after a change.
void DvdMenuView::select(u64 item) {
    const u64 next = find(item) != nullptr ? item : 0;
    if (next == selected_) {
        return;
    }
    selected_ = next;
    if (on_select_) {
        on_select_();
    }
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Keeps the player and shows its state, or goes back to edit mode.
void DvdMenuView::set_player(dvd::Player* player) {
    player_ = player;
    drag_ = Drag::none;
    last_tick_ = -1.0;
    shown_state_ = {};
    if (player_ != nullptr) {
        select(0);
        sync_preview();
        if (root() != nullptr) {
            root()->context().request_tick_at(root()->context().now());
        }
    }
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Gives the time to the player and follows its state.
void DvdMenuView::advance_preview(s64 ticks) {
    if (player_ == nullptr) {
        return;
    }
    s64 length = 0;
    const auto& state = player_->state();
    if (state.mode == dvd::PlayerMode::menu) {
        const auto* menu = project_->find_menu(state.menu);
        length = menu != nullptr && menu->length > 0 ? menu->length : dvd::kTicksPerSecond / 2;
    }
    player_->advance(ticks, length);
    sync_preview();
}

/// Names the menu and the page, or the title of the preview.
std::string DvdMenuView::accessible_name() const {
    if (project_ == nullptr) {
        return "DVD menu (no project)";
    }
    if (player_ != nullptr && player_->state().mode == dvd::PlayerMode::title) {
        const auto* title = project_->find_title(player_->state().title);
        return "Preview: title " + (title != nullptr ? title->name : std::string());
    }
    const auto* menu = project_->find_menu(menu_);
    if (menu == nullptr) {
        return "DVD menu (none)";
    }
    return (player_ != nullptr ? "Preview: " : "DVD menu: ") + menu->name + ", page " + std::to_string(page_ + 1);
}

/// Takes the width and at least 270 pixels of height.
ui::Size DvdMenuView::measure_content(ui::Context& /*ctx*/, ui::Size available) {
    return {available.width, std::max(available.height, 270.0f)};
}

/// Paints the frame and its contents, then the safe areas and the selection in edit mode.
void DvdMenuView::paint(ui::Painter& p, ui::Context& ctx) const {
    const ui::Palette& c = ctx.theme().colors;
    p.fill_rect(bounds(), c.surface);
    if (project_ == nullptr) {
        return;
    }
    const ui::Rect frame = dvd_frame_rect(bounds(), project_->aspect);
    p.fill_rect(frame, ui::Color{0, 0, 0, 255});
    p.push_clip(frame);
    if (player_ != nullptr && player_->state().mode == dvd::PlayerMode::title) {
        paint_title(p, ctx);
    } else if (player_ != nullptr && player_->state().mode == dvd::PlayerMode::stopped) {
        const auto& run = ctx.font().shape("Stopped", text_style(18.0f, 400.0f));
        p.draw_text(run, {frame.x + (frame.width - run.width) / 2.0f, frame.y + frame.height / 2.0f},
                    ui::Color{200, 200, 200, 255});
    } else if (const auto* menu = project_->find_menu(menu_); menu != nullptr && page_ < menu->pages.size()) {
        const u64 highlight = player_ != nullptr ? player_->state().selected : 0;
        const bool activated = player_ != nullptr && player_->state().activated;
        paint_page(p, ctx, *menu, menu->pages[page_], highlight, activated);
    }
    p.pop_clip();
    if (player_ == nullptr) {
        const ui::Stroke title_safe{ui::Color{0, 200, 255, 160}, 1.0f, ui::LineCap::butt, 4.0f};
        const ui::Stroke action_safe{ui::Color{255, 160, 0, 160}, 1.0f, ui::LineCap::butt, 4.0f};
        p.stroke_rect(to_window(dvd::safe_area(dvd::kTitleSafe)), title_safe);
        p.stroke_rect(to_window(dvd::safe_area(dvd::kActionSafe)), action_safe);
        if (const auto* item = find(selected_)) {
            const ui::Rect r = to_window(item->rect);
            p.stroke_rect(r, {c.focus, 2.0f});
            p.fill_rect({r.right() - handle_size / 2.0f, r.bottom() - handle_size / 2.0f, handle_size, handle_size},
                        c.focus);
        }
    }
    p.stroke_rect(bounds(), {focused() ? c.focus : c.line, 1.0f});
}

/// Draws a picture as a framed box with its file name, text in its style, and buttons with their highlight.
void DvdMenuView::paint_page(ui::Painter& p, ui::Context& ctx, const dvd::Menu& menu, const dvd::MenuPage& page,
                             u64 highlight, bool activated) const {
    const ui::Rect frame = dvd_frame_rect(bounds(), project_->aspect);
    for (const auto& item : page.items) {
        const ui::Rect r = to_window(item.rect);
        const std::string text = item_text(item);
        const auto* style = item_style(item);
        if (style == nullptr) {
            p.fill_rect(r, ui::Color{60, 60, 70, 255});
            p.stroke_rect(r, {ui::Color{120, 120, 140, 255}, 1.0f});
        }
        if (const auto* button = item.button(); button != nullptr && player_ == nullptr) {
            p.stroke_rect(r, {ui::Color{240, 240, 240, 90}, 1.0f, ui::LineCap::butt, 3.0f});
        }
        if (!text.empty()) {
            const f32 size = style != nullptr && style->size > 0.0
                                 ? static_cast<f32>(style->size) * frame.height
                                 : std::max(8.0f, std::min(r.height * 0.7f, frame.height * 0.08f));
            const ui::TextStyle ts = text_style(size, style != nullptr && style->bold ? 700.0f : 400.0f);
            const auto& run = ctx.font().shape(text, ts);
            const f32 x = r.x + std::max(0.0f, (r.width - run.width) / 2.0f);
            const f32 y = r.y + (r.height + run.ascent - run.descent) / 2.0f;
            const ui::Color color = style != nullptr ? to_color(style->color) : ui::Color{200, 200, 220, 255};
            if (style != nullptr && style->shadow) {
                p.draw_text(run, {x + 2.0f, y + 2.0f}, to_color(style->shadow_color));
            }
            p.draw_text(run, {x, y}, color);
        }
        if (player_ != nullptr && item.button() != nullptr) {
            const auto& set_index = item.id == highlight ? (activated ? menu.colors.activated : menu.colors.selected)
                                                         : menu.colors.inactive;
            if (set_index && *set_index < project_->color_sets.size()) {
                const auto& set = project_->color_sets[*set_index];
                p.fill_rect(r, to_color(set.colors[1]));
                p.stroke_rect(r, {to_color(set.colors[3]), 2.0f});
            }
        }
    }
}

/// Draws the name of the title and the time, as a stand-in for its video.
void DvdMenuView::paint_title(ui::Painter& p, ui::Context& ctx) const {
    const ui::Rect frame = dvd_frame_rect(bounds(), project_->aspect);
    const auto& state = player_->state();
    const auto* title = project_->find_title(state.title);
    const std::string name = title != nullptr ? title->name : std::string("Title");
    const auto& run = ctx.font().shape(name, text_style(22.0f, 700.0f));
    p.draw_text(run, {frame.x + (frame.width - run.width) / 2.0f, frame.y + frame.height * 0.45f},
                ui::Color{240, 240, 240, 255});
    const auto& time = ctx.font().shape(format_dvd_time(state.time), text_style(14.0f, 400.0f, true));
    p.draw_text(time, {frame.x + (frame.width - time.width) / 2.0f, frame.y + frame.height * 0.55f},
                ui::Color{180, 180, 180, 255});
}

/// In edit mode: a press selects the top item and starts a move, or a resize on the handle; a drag changes the
/// item. In the preview: a move selects the button under the pointer, and a press activates it.
bool DvdMenuView::on_pointer(ui::Context& ctx, const ui::PointerEvent& event) {
    if (project_ == nullptr) {
        return false;
    }
    const auto [x, y] = to_frame(event.position);
    auto* page = shown_page();
    if (player_ != nullptr) {
        if (player_->state().mode != dvd::PlayerMode::menu || page == nullptr) {
            return event.type == ui::PointerType::down;
        }
        const u64 button = dvd_item_at(*page, x, y, true);
        if (event.type == ui::PointerType::move && button != 0) {
            player_->select(button);
            ctx.invalidate();
            return true;
        }
        if (event.type == ui::PointerType::down && event.button == ui::PointerButton::left) {
            ctx.root().set_focus(this);
            if (button != 0) {
                player_->select(button);
                player_->activate();
                ctx.request_tick_at(ctx.now());
            }
            ctx.invalidate();
            return true;
        }
        return false;
    }
    if (event.type == ui::PointerType::down && event.button == ui::PointerButton::left) {
        ctx.root().set_focus(this);
        if (page == nullptr) {
            return true;
        }
        drag_ = Drag::none;
        if (const auto* item = find(selected_)) {
            const ui::Rect r = to_window(item->rect);
            if (std::abs(event.position.x - r.right()) <= handle_size &&
                std::abs(event.position.y - r.bottom()) <= handle_size) {
                drag_ = Drag::resize;
            }
        }
        if (drag_ == Drag::none) {
            select(dvd_item_at(*page, x, y));
            drag_ = selected_ != 0 ? Drag::move : Drag::none;
        }
        if (const auto* item = find(selected_)) {
            grab_x_ = x;
            grab_y_ = y;
            grab_rect_ = item->rect;
        }
        ctx.invalidate();
        return true;
    }
    if (event.type == ui::PointerType::move && drag_ != Drag::none) {
        auto* item = find(selected_);
        if (item == nullptr) {
            drag_ = Drag::none;
            return false;
        }
        const f64 dx = x - grab_x_;
        const f64 dy = y - grab_y_;
        dvd::Rect r = grab_rect_;
        if (drag_ == Drag::move) {
            const f64 w = r.right - r.left;
            const f64 h = r.bottom - r.top;
            r.left = std::clamp(r.left + dx, 0.0, 1.0 - w);
            r.top = std::clamp(r.top + dy, 0.0, 1.0 - h);
            r.right = r.left + w;
            r.bottom = r.top + h;
        } else {
            r.right = std::clamp(r.right + dx, r.left + min_item_size, 1.0);
            r.bottom = std::clamp(r.bottom + dy, r.top + min_item_size, 1.0);
        }
        item->rect = r;
        if (on_edit_) {
            on_edit_();
        }
        ctx.invalidate();
        return true;
    }
    if (event.type == ui::PointerType::up && drag_ != Drag::none) {
        drag_ = Drag::none;
        return true;
    }
    return false;
}

/// Edit mode: the arrows move the selected item by one pixel (ten with Shift), and Delete calls the delete
/// function. Preview: the arrows move the selection, Enter presses the button and Esc is the menu key.
bool DvdMenuView::on_key(ui::Context& ctx, const ui::KeyEvent& event) {
    if (event.type != ui::KeyType::down || project_ == nullptr) {
        return false;
    }
    const bool arrow = event.key == ui::Key::left || event.key == ui::Key::right || event.key == ui::Key::up ||
                       event.key == ui::Key::down;
    if (player_ != nullptr) {
        if (arrow) {
            player_->press(event.key == ui::Key::left    ? dvd::Direction::left
                           : event.key == ui::Key::right ? dvd::Direction::right
                           : event.key == ui::Key::up    ? dvd::Direction::up
                                                         : dvd::Direction::down);
        } else if (event.key == ui::Key::enter || event.key == ui::Key::space) {
            player_->activate();
            ctx.request_tick_at(ctx.now());
        } else if (event.key == ui::Key::escape) {
            player_->menu_key();
            sync_preview();
        } else {
            return false;
        }
        ctx.invalidate();
        return true;
    }
    auto* item = find(selected_);
    if (item == nullptr) {
        return false;
    }
    if (event.key == ui::Key::del || event.key == ui::Key::backspace) {
        if (on_delete_) {
            on_delete_();
        }
        return true;
    }
    if (!arrow) {
        return false;
    }
    const f64 step = (event.modifiers & ui::mod_shift) != 0 ? 10.0 * kNudge : kNudge;
    const f64 dx = event.key == ui::Key::left ? -step : event.key == ui::Key::right ? step : 0.0;
    const f64 dy = event.key == ui::Key::up ? -step : event.key == ui::Key::down ? step : 0.0;
    auto& r = item->rect;
    const f64 w = r.right - r.left;
    const f64 h = r.bottom - r.top;
    r.left = std::clamp(r.left + dx, 0.0, 1.0 - w);
    r.top = std::clamp(r.top + dy, 0.0, 1.0 - h);
    r.right = r.left + w;
    r.bottom = r.top + h;
    if (on_edit_) {
        on_edit_();
    }
    ctx.invalidate();
    return true;
}

/// Gives the time since the last tick to the player, and asks for the next tick in 1/30 s.
bool DvdMenuView::on_tick(ui::Context& ctx) {
    if (player_ == nullptr) {
        last_tick_ = -1.0;
        return false;
    }
    const f64 now = ctx.now();
    if (last_tick_ >= 0.0 && now > last_tick_) {
        advance_preview(seconds_to_ticks(now - last_tick_));
    }
    last_tick_ = now;
    ctx.request_tick_at(now + 1.0 / 30.0);
    return true;
}

/// Gives the page of the shown menu.
dvd::MenuPage* DvdMenuView::shown_page() const noexcept {
    if (project_ == nullptr) {
        return nullptr;
    }
    auto* menu = project_->find_menu(menu_);
    return menu != nullptr && page_ < menu->pages.size() ? &menu->pages[page_] : nullptr;
}

/// Searches the shown page.
dvd::MenuItem* DvdMenuView::find(u64 id) const noexcept {
    auto* page = shown_page();
    if (page == nullptr || id == 0) {
        return nullptr;
    }
    const auto it = std::find_if(page->items.begin(), page->items.end(), [id](const dvd::MenuItem& item) {
        /// Compares the id of one item.
        return item.id == id;
    });
    return it == page->items.end() ? nullptr : &*it;
}

/// Divides the offset in the frame by the size of the frame.
std::pair<f64, f64> DvdMenuView::to_frame(ui::Point p) const noexcept {
    if (project_ == nullptr) {
        return {0.0, 0.0};
    }
    const ui::Rect frame = dvd_frame_rect(bounds(), project_->aspect);
    if (frame.width <= 0.0f || frame.height <= 0.0f) {
        return {0.0, 0.0};
    }
    return {static_cast<f64>(p.x - frame.x) / static_cast<f64>(frame.width),
            static_cast<f64>(p.y - frame.y) / static_cast<f64>(frame.height)};
}

/// Scales the rectangle to the frame.
ui::Rect DvdMenuView::to_window(const dvd::Rect& r) const noexcept {
    const ui::Rect frame = dvd_frame_rect(bounds(), project_ != nullptr ? project_->aspect : dvd::Aspect::standard);
    return {frame.x + static_cast<f32>(r.left) * frame.width, frame.y + static_cast<f32>(r.top) * frame.height,
            static_cast<f32>(r.right - r.left) * frame.width, static_cast<f32>(r.bottom - r.top) * frame.height};
}

/// Shows the menu and the page of the player, and calls the preview function when the shown part changed.
void DvdMenuView::sync_preview() {
    if (player_ == nullptr) {
        return;
    }
    const auto& state = player_->state();
    if (state.mode == dvd::PlayerMode::menu) {
        menu_ = state.menu;
        page_ = state.page;
    }
    const bool changed = state.mode != shown_state_.mode || state.menu != shown_state_.menu ||
                         state.page != shown_state_.page || state.title != shown_state_.title;
    shown_state_ = state;
    if (changed && on_preview_change_) {
        on_preview_change_();
    }
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

}  // namespace dc::dub::app
