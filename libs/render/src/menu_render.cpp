// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/menu_render.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/media/dvd_video.hpp>
#include <deckcast/ui/surface.hpp>

#include <algorithm>
#include <variant>

namespace dc::dub {
namespace {

/// Converts a colour of the project to a colour of dc_ui.
ui::Color to_color(const dvd::Rgba& c) noexcept {
    return {c.r, c.g, c.b, c.a};
}

/// Gives the text of a menu item: the text, the label of a button, or the file name of a picture.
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
ui::TextStyle text_style(f32 size, f32 weight) {
    ui::TextStyle style;
    style.size = size;
    style.weight = weight;
    return style;
}

/// Scales a rectangle of the project (0 to 1) to the frame.
ui::Rect to_frame(const ui::Rect& frame, const dvd::Rect& r) noexcept {
    return {frame.x + static_cast<f32>(r.left) * frame.width, frame.y + static_cast<f32>(r.top) * frame.height,
            static_cast<f32>(r.right - r.left) * frame.width, static_cast<f32>(r.bottom - r.top) * frame.height};
}

/// Converts an RGB picture of dc_media to an opaque RGBA image of dc_ui.
ui::Image to_image(const media::RgbFrame& frame) {
    ui::Image image;
    image.width = static_cast<int>(frame.width);
    image.height = static_cast<int>(frame.height);
    image.pixels.resize(static_cast<usize>(frame.width) * frame.height);
    for (usize i = 0; i < image.pixels.size(); ++i) {
        image.pixels[i] = {frame.pixels[i * 3], frame.pixels[i * 3 + 1], frame.pixels[i * 3 + 2], 255};
    }
    return image;
}

}  // namespace

/// Reads the picture with dc_media the first time, then gives the kept result.
std::shared_ptr<const ui::Image> PictureCache::get(const std::string& path) {
    if (auto it = pictures_.find(path); it != pictures_.end()) {
        return it->second;
    }
    std::shared_ptr<const ui::Image> image;
    auto frame = media::read_picture(dvd_full_path(path, base_));
    if (frame.ok()) {
        image = std::make_shared<const ui::Image>(to_image(frame.value()));
    } else {
        last_error_ = frame.error().message;
    }
    pictures_.emplace(path, image);
    return image;
}

/// Draws the background, then each item in z-order: a picture, text with its shadow, a button label, and the marks of
/// the style.
void paint_dvd_page(ui::Painter& p, ui::Font& font, const ui::Rect& frame, const dvd::Project& project,
                    const dvd::Menu& menu, const dvd::MenuPage& page, const PagePaintStyle& style) {
    const bool video_background = dvd_is_video_file(menu.background);
    if (style.background_frame != nullptr && video_background && style.videos) {
        p.draw_image(style.background_frame, frame);
    } else if (style.pictures != nullptr && !menu.background.empty() && (style.videos || !video_background)) {
        if (auto background = style.pictures->get(menu.background)) {
            p.draw_image(background, frame);
        }
    }
    for (const auto& item : page.items) {
        const ui::Rect r = to_frame(frame, item.rect);
        const auto* text_style_of_item = item_style(item);
        std::string text = item_text(item);
        if (const auto* picture = dvd_item_picture(item)) {
            const bool video = dvd_is_video_file(*picture);
            const bool is_button = item.button() != nullptr;
            std::shared_ptr<const ui::Image> image;
            if (video && style.videos) {
                if (auto it = style.item_frames.find(item.id); it != style.item_frames.end()) {
                    image = it->second;
                }
            }
            if (image == nullptr && style.pictures != nullptr && (style.videos || !video)) {
                image = style.pictures->get(*picture);
            }
            if (image != nullptr) {
                p.draw_image(image, r);
                if (!is_button) {
                    text.clear();
                }
            } else if (!is_button && (style.videos || !video)) {
                p.fill_rect(r, ui::Color{60, 60, 70, 255});
                p.stroke_rect(r, {ui::Color{120, 120, 140, 255}, 1.0f});
            } else if (!is_button) {
                text.clear();
            }
        }
        if (item.button() != nullptr && style.edit_marks) {
            p.stroke_rect(r, {ui::Color{240, 240, 240, 90}, 1.0f, ui::LineCap::butt, 3.0f});
        }
        if (!text.empty()) {
            const auto* ts = text_style_of_item;
            const f32 size = ts != nullptr && ts->size > 0.0
                                 ? static_cast<f32>(ts->size) * frame.height
                                 : std::max(8.0f, std::min(r.height * 0.7f, frame.height * 0.08f));
            const auto& run = font.shape(text, text_style(size, ts != nullptr && ts->bold ? 700.0f : 400.0f));
            const f32 x = r.x + std::max(0.0f, (r.width - run.width) / 2.0f);
            const f32 y = r.y + (r.height + run.ascent - run.descent) / 2.0f;
            const ui::Color color = ts != nullptr ? to_color(ts->color) : ui::Color{200, 200, 220, 255};
            if (ts != nullptr && ts->shadow) {
                p.draw_text(run, {x + 2.0f, y + 2.0f}, to_color(ts->shadow_color));
            }
            p.draw_text(run, {x, y}, color);
        }
        if (style.highlights && item.button() != nullptr) {
            const auto& set_index = item.id == style.highlight
                                        ? (style.activated ? menu.colors.activated : menu.colors.selected)
                                        : menu.colors.inactive;
            if (set_index && *set_index < project.color_sets.size()) {
                const auto& set = project.color_sets[*set_index];
                p.fill_rect(r, to_color(set.colors[1]));
                p.stroke_rect(r, {to_color(set.colors[3]), 2.0f});
            }
        }
    }
}

/// Keeps the base folder for the pictures and takes the built-in font.
SurfacePagePainter::SurfacePagePainter(std::filesystem::path base)
    : pictures_(std::move(base)), font_(ui::Font::builtin()) {}

/// Draws the page on the matte (black unless paint_overlay() runs) into a surface of the page size, then copies the
/// pixels to RGB.
Result<media::RgbFrame> SurfacePagePainter::paint(const dvd::Project& project, const dvd::Menu& menu, u32 page) {
    if (page >= menu.pages.size()) {
        return fail(ErrorCode::invalid_argument, "The menu " + menu.name + " has no page " + std::to_string(page + 1));
    }
    if (!menu.background.empty() && !dvd_is_video_file(menu.background) && pictures_.get(menu.background) == nullptr) {
        return fail(ErrorCode::io,
                    "The background of the menu " + menu.name + " cannot be read: " + pictures_.last_error());
    }
    for (const auto& item : menu.pages[page].items) {
        if (const auto* picture = dvd_item_picture(item);
            picture != nullptr && !dvd_is_video_file(*picture) && pictures_.get(*picture) == nullptr) {
            return fail(ErrorCode::io, "The picture " + *picture + " cannot be read: " + pictures_.last_error());
        }
    }
    const auto size = dvd_page_size(project);
    const ui::Rect frame{0.0f, 0.0f, static_cast<f32>(size.width), static_cast<f32>(size.height)};
    ui::SoftwareSurface surface({frame.width, frame.height});
    auto& painter = surface.begin();
    painter.fill_rect(frame, ui::Color{matte(), matte(), matte(), 255});
    PagePaintStyle style;
    style.pictures = &pictures_;
    style.videos = false;  // The encode puts the videos between the background and the see-through page.
    paint_dvd_page(painter, *font_, frame, project, menu, menu.pages[page], style);
    surface.end();
    media::RgbFrame out{static_cast<u32>(surface.width()), static_cast<u32>(surface.height()), {}};
    out.pixels.resize(static_cast<usize>(out.width) * out.height * 3);
    const auto pixels = surface.pixels();
    for (usize i = 0; i < pixels.size(); ++i) {
        out.pixels[i * 3] = static_cast<u8>(pixels[i] >> 16);
        out.pixels[i * 3 + 1] = static_cast<u8>(pixels[i] >> 8);
        out.pixels[i * 3 + 2] = static_cast<u8>(pixels[i]);
    }
    return out;
}

}  // namespace dc::dub
