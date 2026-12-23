// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/dub/host_tree.hpp>
#include <deckcast/dub/vcd_author.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/vcd/still_stream.hpp>

#include "image_output.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <tuple>
#include <utility>

namespace dc::dub {
namespace {

/// The folder of the CD-i player on the disc.
constexpr const char* kCdiFolder = "/CDI/";

/// Gives the name of a file with a number, for example "MPEGAV/AVSEQ01.DAT".
std::string numbered(const char* format, u32 number) {
    char text[32];
    std::snprintf(text, sizeof text, format, number);
    return text;
}

/// The digits as 5 rows of 3 pixels. The high bit of each row is the left pixel.
constexpr u8 kDigits[10][5] = {{7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
                               {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7}};

/// Draws a digit in white. dot is the size of one pixel of the digit. The digit is clipped to the frame.
void draw_digit(media::RgbFrame& frame, u32 digit, u32 left, u32 top, u32 dot) {
    for (u32 y = top; y < std::min(top + 5 * dot, frame.height); ++y) {
        for (u32 x = left; x < std::min(left + 3 * dot, frame.width); ++x) {
            if (((kDigits[digit][(y - top) / dot] >> (2 - (x - left) / dot)) & 1) != 0) {
                std::fill_n(frame.pixels.begin() + static_cast<std::ptrdiff_t>((usize{y} * frame.width + x) * 3), 3,
                            u8{240});
            }
        }
    }
}

/// Gives the message of a stopped make.
Error stopped() {
    return fail(ErrorCode::conflict, "Making the Video CD was stopped");
}

/// Makes the image of one project.
class ImageMaker {
public:
    /// Keeps the inputs, which must live longer than the maker.
    ImageMaker(const VcdProject& project, const std::filesystem::path& base, const std::vector<DvdPageFrame>& pages,
               const VcdImageOptions& options, const VcdImageProgressFn& progress, const std::atomic<bool>* cancel)
        : project_(project),
          base_(base),
          pages_(pages),
          options_(options),
          progress_(progress),
          cancel_(cancel),
          format_(vcd_video_format(project)),
          work_(std::filesystem::path(options.bin) += ".streams", options.keep_streams) {}

    /// Runs all steps.
    Result<VcdImageReport> run();

private:
    /// Sends the progress.
    void tell(VcdImageStage stage, u64 done, u64 total) const {
        if (progress_) {
            progress_({stage, done, total});
        }
    }
    /// Checks the project and the output files.
    Result<void> check();
    /// Encodes the titles that need it, and gives each track its file.
    Result<void> make_titles();
    /// Encodes the menu pages, and gives each segment item its file.
    Result<void> make_menus();
    /// Encodes a page that does not move.
    Result<void> make_still(const media::RgbFrame& frame, const std::filesystem::path& file) const;
    /// Makes the files of the CD-i player with the entries at 0. fill_cdi_index() puts in the correct places.
    Result<void> add_cdi_player(std::vector<vcd::DataFile>& files);
    /// Writes the play index again with the places of the entries.
    Result<void> fill_cdi_index(const vcd::DiscWriter& writer);
    /// Places all parts and writes the image and the CUE sheet.
    Result<void> write_disc();

    const VcdProject& project_;
    const std::filesystem::path& base_;
    const std::vector<DvdPageFrame>& pages_;
    const VcdImageOptions& options_;
    const VcdImageProgressFn& progress_;
    const std::atomic<bool>* cancel_;
    media::DvdVideoFormat format_;
    WorkFolder work_;
    VcdDiscPlan plan_;
    std::shared_ptr<std::vector<u8>> cdi_index_;  ///< The play index. The disc writer reads it during the write.
    VcdImageReport report_;
};

/// Takes the first error of the check as the failure and keeps the warnings.
Result<void> ImageMaker::check() {
    if (options_.bin.filename().empty()) {
        return fail(ErrorCode::invalid_argument, "The BIN file has no name");
    }
    for (const auto& issue : check_vcd_project(project_)) {
        if (issue.severity == dvd::Severity::error) {
            return fail(ErrorCode::invalid_argument, "The project has an error: " + issue.message);
        }
        report_.warnings.push_back(issue.message);
    }
    report_.bin = options_.bin;
    report_.cue = cue_file_of(options_.bin);
    return options_.overwrite ? Result<void>{} : need_new_files({report_.bin, report_.cue});
}

/// Uses the encode of a DVD project with the format of the disc, without the titles that need no encode.
Result<void> ImageMaker::make_titles() {
    auto plan = plan_dvd_encode(project_.content, base_, work_.folder, {});
    if (!plan.ok()) {
        return plan.error();
    }
    auto& p = plan.value();
    p.format = format_;
    const auto& titles = project_.content.titles;
    for (usize i = 0; i < titles.size(); ++i) {
        const bool ready = vcd_encode_reason(project_, titles[i], base_, cancel_).empty();
        plan_.disc.tracks[i].file = ready ? dvd_full_path(titles[i].clips.front().path, base_) : p.titles[i].file;
        report_.copied += ready ? 1 : 0;
        if (ready) {
            p.duration -= p.titles[i].duration;
            p.titles[i].file.clear();
        }
    }
    std::erase_if(p.titles, [](const DvdTitlePlan& t) {
        /// Tells if a title needs no encode.
        return t.file.empty();
    });
    if (is_cancelled(cancel_)) {
        return stopped();
    }
    /// Sends the progress of the encode.
    auto title_progress = [&](const DvdProjectProgress& t) {
        tell(VcdImageStage::titles, static_cast<u64>(std::max<s64>(0, t.done)),
             static_cast<u64>(std::max<s64>(0, t.total)));
    };
    auto outputs = encode_dvd_plan(p, title_progress, cancel_);
    if (!outputs.ok()) {
        return outputs.error();
    }
    report_.encoded = outputs.value().size();
    return {};
}

/// Encodes the picture in normal and in high resolution, and puts both into one stream.
Result<void> ImageMaker::make_still(const media::RgbFrame& frame, const std::filesystem::path& file) const {
    const auto kind = project_.settings.kind;
    const auto system =
        project_.content.standard == dvd::VideoStandard::pal ? vcd::VideoSystem::pal : vcd::VideoSystem::ntsc;
    std::vector<u8> pictures[2];
    for (const bool high : {false, true}) {
        const auto size = vcd::still_size(kind, system, high);
        auto picture = media::encode_disc_still(frame, {size.width, size.height}, format_,
                                                high ? vcd::kHighStillBytes : vcd::kStillBytes);
        if (!picture.ok()) {
            return picture.error();
        }
        pictures[high ? 1 : 0] = std::move(picture).value();
    }
    auto stream = vcd::make_still_stream(kind, pictures[0], pictures[1]);
    if (!stream.ok()) {
        return stream.error();
    }
    return write_file_atomic(file, std::span<const u8>(stream.value()));
}

/// Makes a still or a clip for each page.
Result<void> ImageMaker::make_menus() {
    for (usize i = 0; i < plan_.pages.size(); ++i) {
        if (is_cancelled(cancel_)) {
            return stopped();
        }
        const auto [menu_id, page_index] = plan_.pages[i];
        const auto& menu = *project_.content.find_menu(menu_id);
        const auto* page = find_dvd_page(pages_, menu_id, page_index);
        if (page == nullptr) {
            return fail(ErrorCode::invalid_argument,
                        "The menu " + menu.name + " has no picture for page " + std::to_string(page_index + 1));
        }
        const auto file = work_.folder / numbered("MENU_%04u.mpg", static_cast<u32>(i + 1));
        if (vcd_page_moves(menu, page_index)) {
            auto source = dvd_menu_source(project_.content, menu, *page, base_);
            if (!source.ok()) {
                return source.error();
            }
            if (auto ok = media::encode_dvd_menu(source.value(), file, format_, {}, cancel_); !ok.ok()) {
                return ok.error();
            }
        } else if (auto ok = make_still(page->frame, file); !ok.ok()) {
            return ok.error();
        }
        plan_.disc.segments[i].file = file;
        tell(VcdImageStage::menus, i + 1, plan_.pages.size());
    }
    report_.menu_pages = plan_.pages.size();
    return {};
}

/// Leaves the player out with a warning when its index is too large.
Result<void> ImageMaker::add_cdi_player(std::vector<vcd::DataFile>& files) {
    if (project_.settings.kind != vcd::DiscKind::video_cd || !project_.settings.cdi_player) {
        return {};
    }
    auto folder = vcd_cdi_folder(vcd_cdi_plan(project_, plan_));
    if (!folder.ok()) {
        if (folder.error().code != ErrorCode::invalid_argument) {
            return folder.error();
        }
        report_.warnings.push_back("The disc has no CD-i player. " + folder.error().message);
        return {};
    }
    for (auto& file : folder.value()) {
        const u64 size = file.data.size();
        if (file.name != kVcdPlayIndexFile) {
            files.push_back({kCdiFolder + file.name, size, fs::bytes_reader(std::move(file.data))});
            continue;
        }
        cdi_index_ = std::make_shared<std::vector<u8>>(std::move(file.data));
        /// Reads the index that fill_cdi_index() made.
        auto read = [index = cdi_index_](u64 offset, std::span<u8> out) -> Result<void> {
            if (offset > index->size() || out.size() > index->size() - offset) {
                return fail(ErrorCode::invalid_argument, "The read is after the end of the play index");
            }
            std::copy_n(index->begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
            return {};
        };
        files.push_back({kCdiFolder + file.name, size, std::move(read)});
    }
    plan_.disc.application = std::string(kVcdPlayerPath);
    report_.cdi_player = true;
    return {};
}

/// The size of the index depends only on the numbers of its parts, so it does not change.
Result<void> ImageMaker::fill_cdi_index(const vcd::DiscWriter& writer) {
    if (!cdi_index_) {
        return {};
    }
    auto index = vcd_cdi_index(vcd_cdi_plan(project_, plan_, &writer));
    if (!index.ok()) {
        return index.error();
    }
    if (index.value().size() != cdi_index_->size()) {
        return fail(ErrorCode::internal, "The size of the CD-i play index changed");
    }
    *cdi_index_ = std::move(index).value();
    return {};
}

/// Removes a part-written image after a failure.
Result<void> ImageMaker::write_disc() {
    vcd::PlanOptions plan_options;
    plan_options.cancel = cancel_;
    /// Sends the progress of the stream scan.
    plan_options.progress = [this](u64 done, u64 total) { tell(VcdImageStage::reading, done, total); };
    if (auto ok = add_cdi_player(plan_options.files); !ok.ok()) {
        return ok.error();
    }
    std::vector<VcdExtraFile> extra_files;
    if (!project_.settings.files.empty()) {
        auto files = list_vcd_extra_files(dvd_full_path(project_.settings.files, base_));
        if (!files.ok()) {
            return files.error();
        }
        extra_files = std::move(files).value();
    }
    for (const auto& extra : extra_files) {
        std::error_code ec;
        const u64 size = std::filesystem::file_size(extra.file, ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot read " + path_to_utf8(extra.file) + ": " + ec.message());
        }
        plan_options.files.push_back({extra.path, size, fs::file_reader(extra.file)});
    }
    auto writer = vcd::DiscWriter::plan(plan_.disc, plan_options);
    if (!writer.ok()) {
        return writer.error();
    }
    for (const auto& problem : writer.value().problems()) {
        // The check of the project has the problems of the disc model already.
        if (std::find(report_.warnings.begin(), report_.warnings.end(), problem.text) == report_.warnings.end()) {
            report_.warnings.push_back(problem.text);
        }
    }
    if (auto ok = fill_cdi_index(writer.value()); !ok.ok()) {
        return ok.error();
    }
    auto sink = fs::FileSink::create(report_.bin, fs::kRawSectorBytes);
    if (!sink.ok()) {
        return sink.error();
    }
    /// Sends the progress of the write.
    auto write_progress = [this](u64 done, u64 total) { tell(VcdImageStage::writing, done, total); };
    auto written = writer.value().write(*sink.value(), write_progress, cancel_);
    sink.value().reset();
    if (written.ok()) {
        written = write_file_atomic(report_.cue,
                                    std::string_view(writer.value().cue_sheet(path_to_utf8(report_.bin.filename()))));
    }
    if (!written.ok()) {
        std::error_code ec;
        std::filesystem::remove(report_.bin, ec);
        return written.error();
    }
    report_.sectors = writer.value().sectors();
    return {};
}

/// Runs the steps in order. The work folder goes away at the end.
Result<VcdImageReport> ImageMaker::run() {
    if (auto ok = check(); !ok.ok()) {
        return ok.error();
    }
    if (auto ok = work_.make(); !ok.ok()) {
        return ok.error();
    }
    report_.streams = work_.folder;
    plan_ = plan_vcd_disc(project_);
    for (const auto step : {&ImageMaker::make_titles, &ImageMaker::make_menus, &ImageMaker::write_disc}) {
        if (auto ok = (this->*step)(); !ok.ok()) {
            return ok.error();
        }
    }
    return report_;
}

/// Gives the number of a link for the CD-i player.
u16 cdi_link(const vcd::Link& link) noexcept {
    return link.list ? static_cast<u16>(*link.list) : kVcdNone;
}

/// Gives the wait time for the CD-i player.
u16 cdi_wait(s32 seconds) noexcept {
    return seconds == vcd::kNoEnd ? kVcdNone : static_cast<u16>(std::min<s32>(seconds, kVcdNone - 1));
}

/// Makes the items of the CD-i player: one for each different play item of the lists.
class CdiItems {
public:
    /// Keeps the project, the plan of its disc, and the writer with the places (or nullptr).
    CdiItems(const VcdProject& project, const VcdDiscPlan& plan, const vcd::DiscWriter* writer)
        : project_(project), plan_(plan), writer_(writer) {}

    /// Gives the number of the item of a play item, and adds a new item.
    u16 number_of(const vcd::PlayRef& ref) {
        if (ref.kind == vcd::PlayRef::Kind::nothing) {
            return kVcdNone;
        }
        const auto [at, added] =
            known_.try_emplace({ref.kind == vcd::PlayRef::Kind::segment, ref.item, ref.entry}, items_.size());
        if (added) {
            items_.push_back(item_of(ref));
        }
        return static_cast<u16>(at->second);
    }
    /// Gives the items.
    std::vector<VcdCdiItem> take() { return std::move(items_); }

private:
    /// Makes an item. The names are those of the disc writer.
    [[nodiscard]] VcdCdiItem item_of(const vcd::PlayRef& ref) const {
        VcdCdiItem item;
        if (ref.kind != vcd::PlayRef::Kind::segment) {
            item.file = numbered("MPEGAV/AVSEQ%02u.DAT", ref.item + 1);
            item.track = static_cast<u16>(ref.item + 1);
            if (writer_ != nullptr && ref.kind == vcd::PlayRef::Kind::entry && ref.entry > 0) {
                const auto& place = writer_->tracks()[ref.item];
                item.first_sector = place.entries[ref.entry - 1] - place.sector;
            }
            return item;
        }
        const u32 first = writer_ != nullptr ? writer_->segments()[ref.item].first : ref.item;
        item.file = numbered("SEGMENT/ITEM%04u.DAT", first + 1);
        const auto& page = plan_.pages[ref.item];
        item.still = !vcd_page_moves(*project_.content.find_menu(page.menu), page.page);
        if (item.still) {
            item.video_channel = 2;  // The channel of a still of normal resolution.
            item.audio_channel = kVcdNoChannel;
        }
        return item;
    }

    const VcdProject& project_;
    const VcdDiscPlan& plan_;
    const vcd::DiscWriter* writer_;
    std::map<std::tuple<bool, u32, u32>, usize> known_;
    std::vector<VcdCdiItem> items_;
};

}  // namespace

/// Draws the digits at the start of the label at the left side of the button, at half of its height.
Result<media::RgbFrame> NumberPagePainter::paint(const dvd::Project& project, const dvd::Menu& menu, u32 page) {
    auto frame = plain_.paint(project, menu, page);
    if (!frame.ok()) {
        return frame;
    }
    auto& f = frame.value();
    for (const auto& item : menu.pages[page].items) {
        const auto* b = item.button();
        if (b == nullptr || !vcd_button_has_number(*b)) {
            continue;
        }
        const f64 height = (item.rect.bottom - item.rect.top) * f.height;
        const u32 dot = std::max<u32>(1, static_cast<u32>(height / 10.0));
        const u32 top = static_cast<u32>(std::max(0.0, item.rect.top * f.height + (height - 5.0 * dot) / 2.0));
        u32 left = static_cast<u32>(std::max(0.0, item.rect.left * f.width)) + 2 * dot;
        for (usize i = 0; i < b->label.size() && b->label[i] >= '0' && b->label[i] <= '9'; ++i, left += 4 * dot) {
            draw_digit(f, static_cast<u32>(b->label[i] - '0'), left, top, dot);
        }
    }
    return frame;
}

/// Lists the folder, then each folder in it. The names of the disc come from the names of the files.
Result<std::vector<VcdExtraFile>> list_vcd_extra_files(const std::filesystem::path& folder) {
    std::vector<VcdExtraFile> files;
    std::vector<std::pair<std::filesystem::path, std::string>> folders{{folder, ""}};
    for (usize i = 0; i < folders.size(); ++i) {
        const auto [host, disc] = folders[i];  // A copy: the list can move when a folder is added.
        auto entries = sorted_entries(host);
        if (!entries.ok()) {
            return entries.error();
        }
        for (const auto& entry : entries.value()) {
            std::error_code ec;
            const std::string path = join_image_path(disc, path_to_utf8(entry.filename()));
            if (std::filesystem::is_directory(entry, ec)) {
                folders.emplace_back(entry, path);
            } else if (std::filesystem::is_regular_file(entry, ec)) {
                files.push_back({path, entry});
            }
        }
    }
    return files;
}

/// Uses the usual format of the disc, with the TV system and the video rate of the project.
media::DvdVideoFormat vcd_video_format(const VcdProject& project) noexcept {
    const bool super = project.settings.kind == vcd::DiscKind::super_video_cd;
    auto format = media::disc_video_format(
        super ? media::VideoDisc::super_video_cd : media::VideoDisc::video_cd,
        project.content.standard == dvd::VideoStandard::pal ? media::TvSystem::pal : media::TvSystem::ntsc);
    if (super) {
        format.widescreen = project.content.aspect == dvd::Aspect::widescreen;
        format.video_kbps = project.settings.video_kbps;
    }
    return format;
}

/// Looks at the parts of the title first, then reads the file.
std::string vcd_encode_reason(const VcdProject& project, const dvd::Title& title, const std::filesystem::path& base,
                              const std::atomic<bool>* cancel) {
    if (title.clips.size() != 1 || title.clips.front().kind != dvd::ClipKind::video) {
        return "The title has more than one part or a picture";
    }
    const auto& clip = title.clips.front();
    if (clip.in != 0 || clip.out != 0 || !title.music.empty()) {
        return "The title uses a part of the file or its own music";
    }
    vcd::OpenOptions options;
    options.cancel = cancel;
    auto file = vcd::PackFile::open(dvd_full_path(clip.path, base), options);
    if (!file.ok()) {
        return file.error().message;
    }
    const auto& facts = file.value().facts();
    const auto problems = vcd::check_stream(facts, project.settings.kind, vcd::StreamUse::track);
    if (!problems.empty()) {
        return problems.front().text;
    }
    const bool pal = project.content.standard == dvd::VideoStandard::pal;
    return (facts.system() == vcd::VideoSystem::pal) == pal ? "" : "The file has the other TV system";
}

/// Copies the lists. The CD-i player needs a list for each number, so a number without a list shows its menu again.
VcdCdiPlan vcd_cdi_plan(const VcdProject& project, const VcdDiscPlan& disc_plan, const vcd::DiscWriter* writer) {
    const vcd::Disc& disc = disc_plan.disc;
    VcdCdiPlan plan;
    plan.standard = project.content.standard == dvd::VideoStandard::pal ? VcdStandard::pal : VcdStandard::ntsc;
    CdiItems items(project, disc_plan, writer);
    // The tracks come first, so that the player shows them in order on a disc without lists.
    for (u32 i = 0; i < disc.tracks.size(); ++i) {
        items.number_of({vcd::PlayRef::Kind::track, i, 0});
    }
    for (usize i = 0; i < disc.lists.size(); ++i) {
        const auto& from = disc.lists[i];
        VcdCdiList list;
        list.previous = cdi_link(from.previous);
        list.next = cdi_link(from.next);
        list.return_list = cdi_link(from.back);
        if (const auto* play = std::get_if<vcd::PlayList>(&from.body)) {
            list.kind = VcdCdiListKind::play;
            list.wait_seconds = cdi_wait(play->wait);
            for (const auto& ref : play->items) {
                list.refs.push_back(items.number_of(ref));
            }
        } else if (const auto* selection = std::get_if<vcd::SelectionList>(&from.body)) {
            list.kind = VcdCdiListKind::selection;
            list.default_list = cdi_link(selection->by_default);
            list.timeout_list = cdi_link(selection->timeout);
            list.wait_seconds = cdi_wait(selection->wait);
            list.base_number = selection->first_number;
            list.background = items.number_of(selection->item);
            for (const auto& choice : selection->choices) {
                list.refs.push_back(choice.list ? cdi_link(choice) : static_cast<u16>(i));
            }
        } else {
            list.kind = VcdCdiListKind::end;
        }
        plan.lists.push_back(std::move(list));
    }
    plan.first_list = plan.lists.empty() ? kVcdNone : u16{0};
    plan.items = items.take();
    return plan;
}

/// Runs an ImageMaker.
Result<VcdImageReport> make_vcd_image(const VcdProject& project, const std::filesystem::path& base,
                                      const std::vector<DvdPageFrame>& pages, const VcdImageOptions& options,
                                      const VcdImageProgressFn& progress, const std::atomic<bool>* cancel) {
    return ImageMaker(project, base, pages, options, progress, cancel).run();
}

}  // namespace dc::dub
