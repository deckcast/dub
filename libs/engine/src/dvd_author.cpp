// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dvd_author.hpp>

#include <deckcast/dvd/authoring.hpp>
#include <deckcast/dvd/check.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <system_error>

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

/// Removes a folder and its files, and ignores an error (the work folder is only a cache).
void remove_folder(const std::filesystem::path& folder) {
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

}  // namespace

/// Paints the background, then each picture item, then a 2-pixel frame for each button.
Result<media::RgbFrame> PlainPagePainter::paint(const dvd::Project& project, const dvd::Menu& menu, u32 page) {
    const auto size = dvd_page_size(project);
    media::RgbFrame frame{size.width, size.height,
                          std::vector<u8>(static_cast<usize>(size.width) * size.height * 3, 0)};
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
        if (const auto* picture = std::get_if<dvd::PictureItem>(&item.content)) {
            auto pixels = media::read_picture(dvd_full_path(picture->path, base_));
            if (!pixels.ok()) {
                return pixels.error();
            }
            blit_scaled(frame, pixels.value(), x, y, iw, ih);
        } else if (item.button() != nullptr) {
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

/// Calls the painter for each page of each menu.
Result<std::vector<DvdPageFrame>> paint_dvd_pages(const dvd::Project& project, DvdPagePainter& painter) {
    std::vector<DvdPageFrame> frames;
    for (const auto& menu : project.menus) {
        for (u32 p = 0; p < menu.pages.size(); ++p) {
            auto frame = painter.paint(project, menu, p);
            if (!frame.ok()) {
                return frame.error();
            }
            frames.push_back({menu.id, p, std::move(frame).value()});
        }
    }
    return frames;
}

/// Uses the length of the menu, or half a second.
s64 dvd_menu_length(const dvd::Menu& menu) noexcept {
    return menu.length > 0 ? menu.length : dvd::kTicksPerSecond / 2;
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
    /// Finds the picture of a page.
    auto find_page = [&](u64 menu, u32 page) -> const DvdPageFrame* {
        for (const auto& p : pages) {
            if (p.menu == menu && p.page == page) {
                return &p;
            }
        }
        return nullptr;
    };
    usize page_count = 0;
    for (const auto& menu : project.menus) {
        for (u32 p = 0; p < menu.pages.size(); ++p) {
            if (find_page(menu.id, p) == nullptr) {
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
            auto ok = encode_dvd_still(find_page(menu.id, p)->frame, dvd_menu_length(menu), file, plan.value().format);
            if (!ok.ok()) {
                return ok.error();
            }
            input.pages.push_back({menu.id, p, file});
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
