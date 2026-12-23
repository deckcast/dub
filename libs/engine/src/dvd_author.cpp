// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dvd_author.hpp>

#include <deckcast/dvd/authoring.hpp>
#include <deckcast/dvd/check.hpp>
#include <deckcast/media/decoder.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <variant>

namespace dc::dub {
namespace {

/// The colour of the button frames of PlainPagePainter.
constexpr u8 kFrameGrey = 220;

/// Copies a picture into an area of a frame, scaled with the nearest pixel. The area is clipped to the frame.
void blit_scaled(media::RgbFrame& dst, const media::RgbFrame& src, s64 x, s64 y, s64 w, s64 h) {
    if (!src.valid() || w <= 0 || h <= 0) {
        return;
    }
    const s64 x0 = std::max<s64>(0, x);
    const s64 y0 = std::max<s64>(0, y);
    const s64 x1 = std::min<s64>(dst.width, x + w);
    const s64 y1 = std::min<s64>(dst.height, y + h);
    for (s64 dy = y0; dy < y1; ++dy) {
        const s64 sy = std::min<s64>(src.height - 1, (dy - y) * src.height / h);
        for (s64 dx = x0; dx < x1; ++dx) {
            const s64 sx = std::min<s64>(src.width - 1, (dx - x) * src.width / w);
            const usize d = (static_cast<usize>(dy) * dst.width + static_cast<usize>(dx)) * 3;
            const usize s = (static_cast<usize>(sy) * src.width + static_cast<usize>(sx)) * 3;
            std::copy_n(src.pixels.begin() + static_cast<std::ptrdiff_t>(s), 3,
                        dst.pixels.begin() + static_cast<std::ptrdiff_t>(d));
        }
    }
}

/// Fills an area of a frame with a grey level. The area is clipped to the frame.
void fill_grey(media::RgbFrame& dst, s64 x, s64 y, s64 w, s64 h, u8 grey) {
    const s64 x0 = std::max<s64>(0, x);
    const s64 y0 = std::max<s64>(0, y);
    const s64 x1 = std::min<s64>(dst.width, x + w);
    const s64 y1 = std::min<s64>(dst.height, y + h);
    for (s64 dy = y0; dy < y1; ++dy) {
        for (s64 dx = x0; dx < x1; ++dx) {
            const usize d = (static_cast<usize>(dy) * dst.width + static_cast<usize>(dx)) * 3;
            dst.pixels[d] = dst.pixels[d + 1] = dst.pixels[d + 2] = grey;
        }
    }
}

/// Gives the first error of the rules check as a failure, or nothing.
Result<void> check_rules(const dvd::Project& project) {
    for (const auto& issue : dvd::check_project(project)) {
        if (issue.severity == dvd::Severity::error) {
            return fail(ErrorCode::invalid_argument, "The project has an error: " + issue.message);
        }
    }
    return {};
}

/// Gives the video clip and the time in it where a chapter or title link starts, when the picture is a video clip of
/// that title. The clips play one after the other. A clip before the last that has no end gets its length from the
/// file. Gives nothing for another link, a picture that is not a clip of the title, or a chapter on a picture clip.
Result<std::optional<std::pair<std::string, s64>>> chapter_place(const dvd::Project& project, const dvd::Link& link,
                                                                 const std::string& picture,
                                                                 const std::filesystem::path& base) {
    using Place = std::optional<std::pair<std::string, s64>>;
    if (link.kind != dvd::LinkKind::chapter && link.kind != dvd::LinkKind::title) {
        return Place{};
    }
    const auto* title = project.find_title(link.target);
    if (title == nullptr || std::none_of(title->clips.begin(), title->clips.end(), [&](const dvd::Clip& clip) {
            /// Tells if the clip is the picture of the button.
            return clip.kind == dvd::ClipKind::video && clip.path == picture;
        })) {
        return Place{};
    }
    s64 time = 0;
    if (link.kind == dvd::LinkKind::chapter) {
        const auto chapter = std::find_if(title->chapters.begin(), title->chapters.end(), [&](const dvd::Chapter& c) {
            /// Finds the chapter of the link.
            return c.id == link.chapter;
        });
        if (chapter == title->chapters.end()) {
            return Place{};
        }
        time = chapter->time;
    }
    s64 at = 0;
    for (usize i = 0; i < title->clips.size(); ++i) {
        const auto& clip = title->clips[i];
        const bool last = i + 1 == title->clips.size();
        s64 length = 0;
        if (clip.kind == dvd::ClipKind::picture) {
            length = clip.duration > 0 ? clip.duration : title->slide_time;
        } else if (clip.out > clip.in) {
            length = clip.out - clip.in;
        } else if (!last) {
            auto info = media::probe_video(dvd_full_path(clip.path, base));
            if (!info.ok()) {
                return info.error();
            }
            length = std::max<s64>(0, info.value().duration - clip.in);
        }
        if (last || time < at + length) {
            if (clip.kind != dvd::ClipKind::video) {
                return Place{};
            }
            return Place{std::pair{clip.path, clip.in + std::max<s64>(0, time - at)}};
        }
        at += length;
    }
    return Place{};
}

/// Removes a folder and its files, and ignores an error (the work folder is only a cache).
void remove_folder(const std::filesystem::path& folder) {
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

}  // namespace

/// Paints the page on black and on white with the background taken away, then takes the see-through page from the two.
Result<media::RgbaFrame> DvdPagePainter::paint_overlay(const dvd::Project& project, const dvd::Menu& menu, u32 page) {
    dvd::Menu bare = menu;
    bare.background.clear();
    matte_ = 0;
    auto on_black = paint(project, bare, page);
    matte_ = 255;
    auto on_white = paint(project, bare, page);
    matte_ = 0;
    if (!on_black.ok()) {
        return on_black.error();
    }
    if (!on_white.ok()) {
        return on_white.error();
    }
    return media::overlay_from_mattes(on_black.value(), on_white.value());
}

/// Compares the extension, without case, with the video extensions that Dub offers.
bool dvd_is_video_file(const std::string& path) {
    static constexpr std::array<std::string_view, 13> kVideo{".mp4", ".m4v", ".mkv", ".webm", ".mpg", ".mpeg", ".vob",
                                                             ".avi", ".mov", ".m2v", ".wmv",  ".ts",  ".m2ts"};
    std::string ext = std::filesystem::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        /// Lowers one letter.
        return static_cast<char>(std::tolower(c));
    });
    return std::find(kVideo.begin(), kVideo.end(), ext) != kVideo.end();
}

/// Paints the background, then each picture item, then a 2-pixel frame for each button.
Result<media::RgbFrame> PlainPagePainter::paint(const dvd::Project& project, const dvd::Menu& menu, u32 page) {
    const auto size = dvd_page_size(project);
    media::RgbFrame frame{size.width, size.height,
                          std::vector<u8>(static_cast<usize>(size.width) * size.height * 3, matte())};
    if (!menu.background.empty()) {
        auto background = media::read_picture(dvd_full_path(menu.background, base_));
        if (!background.ok()) {
            return background.error();
        }
        blit_scaled(frame, background.value(), 0, 0, size.width, size.height);
    }
    if (page >= menu.pages.size()) {
        return fail(ErrorCode::invalid_argument, "The menu " + menu.name + " has no page " + std::to_string(page + 1));
    }
    const f64 w = size.width;
    const f64 h = size.height;
    for (const auto& item : menu.pages[page].items) {
        const s64 x = std::llround(item.rect.left * w);
        const s64 y = std::llround(item.rect.top * h);
        const s64 iw = std::llround((item.rect.right - item.rect.left) * w);
        const s64 ih = std::llround((item.rect.bottom - item.rect.top) * h);
        if (const auto* picture = dvd_item_picture(item); picture != nullptr && !dvd_is_video_file(*picture)) {
            auto pixels = media::read_picture(dvd_full_path(*picture, base_));
            if (!pixels.ok()) {
                return pixels.error();
            }
            blit_scaled(frame, pixels.value(), x, y, iw, ih);
        }
        if (item.button() != nullptr) {
            fill_grey(frame, x, y, iw, 2, kFrameGrey);
            fill_grey(frame, x, y + ih - 2, iw, 2, kFrameGrey);
            fill_grey(frame, x, y, 2, ih, kFrameGrey);
            fill_grey(frame, x + iw - 2, y, 2, ih, kFrameGrey);
        }
    }
    return frame;
}

/// Uses 480 or 576 lines and the width of square pixels for 4:3 or 16:9 (rounded to an even number).
DvdPageSize dvd_page_size(const dvd::Project& project) noexcept {
    const u32 height = dvd::frame_height(project.standard);
    const u32 width = project.aspect == dvd::Aspect::widescreen ? (height * 16 / 9 + 1) / 2 * 2 : height * 4 / 3;
    return {width, height};
}

/// Calls the painter for each page of each menu. A moving page gets the background alone and the see-through page.
Result<std::vector<DvdPageFrame>> paint_dvd_pages(const dvd::Project& project, DvdPagePainter& painter) {
    std::vector<DvdPageFrame> frames;
    for (const auto& menu : project.menus) {
        const bool video_background = dvd_is_video_file(menu.background);
        for (u32 p = 0; p < menu.pages.size(); ++p) {
            const bool moving = video_background || dvd_page_has_videos(menu.pages[p]);
            dvd::Menu shown = menu;
            if (video_background) {
                shown.background.clear();  // The still picture of a moving menu is the page on black.
            }
            if (moving) {
                shown.pages[p].items.clear();  // The videos and the see-through page go over the background.
            }
            auto frame = painter.paint(project, shown, p);
            if (!frame.ok()) {
                return frame.error();
            }
            DvdPageFrame f{menu.id, p, std::move(frame).value(), {}};
            if (moving) {
                auto overlay = painter.paint_overlay(project, menu, p);
                if (!overlay.ok()) {
                    return overlay.error();
                }
                f.overlay = std::move(overlay).value();
            }
            frames.push_back(std::move(f));
        }
    }
    return frames;
}

/// Gives the path of a picture item or the picture of a button.
const std::string* dvd_item_picture(const dvd::MenuItem& item) noexcept {
    if (const auto* picture = std::get_if<dvd::PictureItem>(&item.content)) {
        return &picture->path;
    }
    if (const auto* button = item.button(); button != nullptr && !button->picture.empty()) {
        return &button->picture;
    }
    return nullptr;
}

/// Looks for an item with a video picture.
bool dvd_page_has_videos(const dvd::MenuPage& page) {
    return std::any_of(page.items.begin(), page.items.end(), [](const dvd::MenuItem& item) {
        /// Tells if the picture of the item is a video.
        const auto* picture = dvd_item_picture(item);
        return picture != nullptr && dvd_is_video_file(*picture);
    });
}

/// Takes each item with a video picture. A button with a chapter or title link starts at the chapter in the clip.
Result<std::vector<DvdItemVideo>> dvd_page_videos(const dvd::Project& project, const dvd::MenuPage& page,
                                                  const std::filesystem::path& base) {
    std::vector<DvdItemVideo> videos;
    for (const auto& item : page.items) {
        const auto* picture = dvd_item_picture(item);
        if (picture == nullptr || !dvd_is_video_file(*picture)) {
            continue;
        }
        DvdItemVideo video{item.id, *picture, 0, item.rect};
        const auto* button = item.button();
        if (button != nullptr) {
            auto place = chapter_place(project, button->link, *picture, base);
            if (!place.ok()) {
                return place.error();
            }
            if (place.value()) {
                video.path = place.value()->first;
                video.start = place.value()->second;
            }
        }
        videos.push_back(std::move(video));
    }
    return videos;
}

/// Uses the length of the menu, or half a second.
s64 dvd_menu_length(const dvd::Menu& menu) noexcept {
    return menu.length > 0 ? menu.length : dvd::kTicksPerSecond / 2;
}

/// Uses the length of the menu, else probes the background video and the music and keeps the longer, else uses the
/// length of moving buttons.
Result<s64> dvd_menu_play_length(const dvd::Menu& menu, const std::filesystem::path& base) {
    if (menu.length > 0) {
        return menu.length;
    }
    s64 length = 0;
    if (dvd_is_video_file(menu.background)) {
        auto info = media::probe_video(dvd_full_path(menu.background, base));
        if (!info.ok()) {
            return info.error();
        }
        length = std::max(length, info.value().duration);
    }
    if (!menu.music.empty()) {
        auto decoder = media::Decoder::open(dvd_full_path(menu.music, base));
        if (!decoder.ok()) {
            return decoder.error();
        }
        if (const auto seconds = decoder.value()->info().duration_s) {
            length = std::max(length, static_cast<s64>(std::llround(*seconds * dvd::kTicksPerSecond)));
        }
    }
    if (length == 0 && std::any_of(menu.pages.begin(), menu.pages.end(), [](const dvd::MenuPage& page) {
            /// Tells if the page has a moving item.
            return dvd_page_has_videos(page);
        })) {
        length = kDvdMovingButtonsLength;
    }
    return length > 0 ? length : dvd_menu_length(menu);
}

/// Writes the picture once for each frame of the length, then the end of the stream (the writer adds the silence).
Result<void> encode_dvd_still(const media::RgbFrame& frame, s64 length, const std::filesystem::path& file,
                              const media::DvdVideoFormat& format) {
    auto writer = media::DvdStreamWriter::create(file, format);
    if (!writer.ok()) {
        return writer.error();
    }
    const s64 frame_ticks = media::dvd_frame_ticks(format.system);
    const s64 count = std::max<s64>(1, (length + frame_ticks - 1) / frame_ticks);
    for (s64 i = 0; i < count; ++i) {
        auto ok = writer.value()->write_frame(frame);
        if (!ok.ok()) {
            return ok.error();
        }
    }
    return writer.value()->finish();
}

/// Takes the background video or the picture, the videos of the items, the see-through page, the music and the length.
Result<media::DvdMenuSource> dvd_menu_source(const dvd::Project& project, const dvd::Menu& menu,
                                             const DvdPageFrame& page, const std::filesystem::path& base) {
    auto length = dvd_menu_play_length(menu, base);
    if (!length.ok()) {
        return length.error();
    }
    auto videos = dvd_page_videos(project, menu.pages[page.page], base);
    if (!videos.ok()) {
        return videos.error();
    }
    media::DvdMenuSource source;
    if (dvd_is_video_file(menu.background)) {
        source.video = dvd_full_path(menu.background, base);
    }
    for (const auto& v : videos.value()) {
        source.videos.push_back(
            {dvd_full_path(v.path, base), v.start, v.rect.left, v.rect.top, v.rect.right, v.rect.bottom});
    }
    source.overlay = page.overlay;
    source.still = page.frame;
    source.music = dvd_full_path(menu.music, base);
    source.length = length.value();
    return source;
}

/// Finds the picture by the menu and the page.
const DvdPageFrame* find_dvd_page(const std::vector<DvdPageFrame>& pages, u64 menu, u32 page) noexcept {
    const auto at = std::find_if(pages.begin(), pages.end(), [&](const DvdPageFrame& p) {
        /// Compares one picture.
        return p.menu == menu && p.page == page;
    });
    return at == pages.end() ? nullptr : &*at;
}

/// Gives the name of the work folder.
const char* dvd_streams_folder_name() noexcept {
    return "DUB_STREAMS";
}

/// Checks the rules, encodes the titles and the menu pages into the work folder, then authors the folder.
Result<DvdAuthorReport> author_dvd_project(const dvd::Project& project, const std::filesystem::path& base,
                                           const std::filesystem::path& folder, const std::vector<DvdPageFrame>& pages,
                                           const DvdAuthorOptions& options, const DvdAuthorProgressFn& progress,
                                           const std::atomic<bool>* cancel) {
    if (auto rules = check_rules(project); !rules.ok()) {
        return rules.error();
    }
    usize page_count = 0;
    for (const auto& menu : project.menus) {
        for (u32 p = 0; p < menu.pages.size(); ++p) {
            if (find_dvd_page(pages, menu.id, p) == nullptr) {
                return fail(ErrorCode::invalid_argument,
                            "The menu " + menu.name + " has no picture for page " + std::to_string(p + 1));
            }
            ++page_count;
        }
    }

    const auto streams = folder / dvd_streams_folder_name();
    auto plan = plan_dvd_encode(project, base, streams, options.encode);
    if (!plan.ok()) {
        return plan.error();
    }
    DvdAuthorReport report;
    report.streams = streams;
    report.video_kbps = plan.value().format.video_kbps;

    /// Sends the progress of the title encode.
    auto title_progress = [&](const DvdProjectProgress& p) {
        if (progress) {
            progress({DvdAuthorStage::titles, static_cast<u64>(std::max<s64>(0, p.done)),
                      static_cast<u64>(std::max<s64>(0, p.total))});
        }
    };
    auto titles = encode_dvd_plan(plan.value(), title_progress, cancel);
    if (!titles.ok()) {
        return titles.error();
    }
    report.titles = titles.value().size();

    dvd::AuthorInput input;
    for (const auto& t : titles.value()) {
        input.titles.push_back({t.title, t.file});
    }
    usize done_pages = 0;
    for (const auto& menu : project.menus) {
        for (u32 p = 0; p < menu.pages.size(); ++p) {
            if (cancel != nullptr && cancel->load()) {
                return fail(ErrorCode::conflict, "The authoring was stopped");
            }
            const auto file = streams / ("MENU_" + std::to_string(menu.id) + "_" + std::to_string(p + 1) + ".mpg");
            const auto* page = find_dvd_page(pages, menu.id, p);
            auto source = dvd_menu_source(project, menu, *page, base);
            if (!source.ok()) {
                return source.error();
            }
            const auto& made = source.value();
            auto ok = media::encode_dvd_menu(made, file, plan.value().format, {}, cancel);
            if (!ok.ok()) {
                return ok.error();
            }
            input.pages.push_back(
                {menu.id, p, file, !made.video.empty() || !made.videos.empty() || !made.music.empty()});
            ++done_pages;
            if (progress) {
                progress({DvdAuthorStage::menus, done_pages, page_count});
            }
        }
    }
    report.menu_pages = done_pages;

    /// Sends the progress of the authoring in sectors.
    auto author_progress = [&](u64 done, u64 total) {
        if (progress) {
            progress({DvdAuthorStage::authoring, done, total});
        }
    };
    auto authored = dvd::author_video_ts(project, input, folder, author_progress, cancel);
    if (!authored.ok()) {
        return authored.error();
    }
    report.files = authored.value().files;
    report.sectors = authored.value().sectors;
    if (!options.keep_streams) {
        remove_folder(streams);
    }
    return report;
}

}  // namespace dc::dub
