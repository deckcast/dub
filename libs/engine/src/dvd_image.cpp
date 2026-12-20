// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dvd_image.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/cd/data_burn.hpp>
#include <deckcast/dvd/layer_break.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/volume_header.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <memory>
#include <system_error>
#include <tuple>

namespace dc::dub {
namespace {

/// The sector size.
constexpr u64 kSector = 2048;

/// Gives a name in capital letters.
std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

/// Gives the place of a VIDEO_TS file name in disc order: VIDEO_TS.IFO, .VOB, .BUP first, then each title set
/// (VTS_nn_0.IFO, VTS_nn_0.VOB to VTS_nn_9.VOB, VTS_nn_0.BUP), then other files by name.
std::tuple<int, int, int, std::string> disc_order(const std::string& name) {
    const std::string n = upper(name);
    if (n == "VIDEO_TS.IFO") {
        return {0, 0, 0, n};
    }
    if (n == "VIDEO_TS.VOB") {
        return {0, 0, 1, n};
    }
    if (n == "VIDEO_TS.BUP") {
        return {0, 0, 2, n};
    }
    if (n.size() == 12 && n.starts_with("VTS_") && n[6] == '_' && std::isdigit(static_cast<unsigned char>(n[4])) &&
        std::isdigit(static_cast<unsigned char>(n[5])) && std::isdigit(static_cast<unsigned char>(n[7]))) {
        const int set = (n[4] - '0') * 10 + (n[5] - '0');
        const int part = n[7] - '0';
        const std::string ext = n.substr(8);
        if (ext == ".IFO" && part == 0) {
            return {1, set, 0, n};
        }
        if (ext == ".VOB") {
            return {1, set, 1 + part, n};
        }
        if (ext == ".BUP" && part == 0) {
            return {1, set, 20, n};
        }
    }
    return {2, 0, 0, n};
}

/// Reads a whole file.
Result<std::vector<u8>> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    return std::vector<u8>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/// Gives the break points of all title sets as disc sectors, from the first block of each VTS IFO file on the disc
/// and its bytes.
Result<std::vector<dvd::BreakPoint>> disc_points(const std::vector<std::pair<u64, std::vector<u8>>>& title_sets) {
    std::vector<dvd::BreakPoint> points;
    for (const auto& [block, ifo] : title_sets) {
        auto vobs = dvd::title_vobs_sector(ifo);
        if (!vobs.ok()) {
            return vobs.error();
        }
        auto set_points = dvd::title_break_points(ifo);
        if (!set_points.ok()) {
            return set_points.error();
        }
        for (const auto& p : set_points.value()) {
            points.push_back({block + vobs.value() + p.sector, p.cell_start});
        }
    }
    return points;
}

/// Adds the files and AUDIO_TS to a builder, and plans the image with the layer break.
struct Prepared {
    fs::IsoBuilder builder;     ///< The tree of the image.
    fs::IsoBuildOptions build;  ///< The options with the padding of the break.
    DvdImageReport report;      ///< The plan.
    u64 bytes{0};               ///< The bytes of all files, for the progress.
};

/// Lists the files, adds them in disc order, plans the image, and chooses the layer break and its padding.
Result<std::unique_ptr<Prepared>> prepare(const std::filesystem::path& folder, const DvdImageOptions& options,
                                          const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    auto files = dvd_video_files(folder / "VIDEO_TS");
    if (!files.ok()) {
        return files.error();
    }
    auto prepared = std::make_unique<Prepared>();
    auto& p = *prepared;
    p.report.files = files.value();
    const fs::DateTime date = fs::now_local();
    if (auto ok = p.builder.add_folder("/AUDIO_TS", date); !ok.ok()) {
        return ok.error();
    }
    if (auto ok = p.builder.add_folder("/VIDEO_TS", date); !ok.ok()) {
        return ok.error();
    }
    for (const auto& f : p.report.files) {
        std::error_code ec;
        p.bytes += std::filesystem::file_size(f, ec);
    }
    auto done = std::make_shared<u64>(0);
    for (const auto& f : p.report.files) {
        std::error_code ec;
        const u64 size = std::filesystem::file_size(f, ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot read the size of " + path_to_utf8(f));
        }
        fs::FileReader read = fs::file_reader(f);
        const u64 total = std::max<u64>(1, p.bytes);
        /// Reads the file, counts the bytes for the progress and checks the cancel flag.
        fs::FileReader counted = [read, done, total, progress, cancel](u64 offset, std::span<u8> out) -> Result<void> {
            if (cancel != nullptr && cancel->load()) {
                return fail(ErrorCode::conflict, "The image was cancelled");
            }
            if (auto ok = read(offset, out); !ok.ok()) {
                return ok;
            }
            *done += out.size();
            if (progress) {
                progress(static_cast<f64>(*done) / static_cast<f64>(total));
            }
            return {};
        };
        if (auto ok = p.builder.add_file("/VIDEO_TS/" + upper(path_to_utf8(f.filename())), size, date, counted);
            !ok.ok()) {
            return ok.error();
        }
    }
    p.build.header =
        fs::default_header("DeckCast Dub", options.label.empty() ? std::string("DVD_VIDEO") : options.label, date);
    p.build.level = 1;
    p.build.joliet = false;
    p.build.udf = fs::UdfRevision::r1_02;
    p.build.data_align = dvd::kEccSectors;
    auto plan = p.builder.plan(p.build);
    if (!plan.ok()) {
        return plan.error();
    }
    const u64 sectors = plan.value().blocks;
    const u64 capacity = dvd::disc_sectors(options.disc);
    if (sectors > capacity) {
        return fail(ErrorCode::invalid_argument, "The image needs " + std::to_string(sectors) +
                                                     " sectors, more than the disc holds (" + std::to_string(capacity) +
                                                     ")");
    }
    p.report.sectors = sectors;
    if (sectors > dvd::disc_sectors(dvd::DiscSize::dvd5)) {
        std::vector<std::pair<u64, std::vector<u8>>> sets;
        for (usize i = 0; i < p.report.files.size(); ++i) {
            const std::string n = upper(path_to_utf8(p.report.files[i].filename()));
            if (n.starts_with("VTS_") && n.ends_with("_0.IFO")) {
                auto bytes = read_file(p.report.files[i]);
                if (!bytes.ok()) {
                    return bytes.error();
                }
                sets.emplace_back(plan.value().file_blocks[i].block, std::move(bytes).value());
            }
        }
        auto points = disc_points(sets);
        if (!points.ok()) {
            return points.error();
        }
        auto chosen = dvd::choose_layer_break(points.value(), sectors, static_cast<u64>(cd::dvd_plus_r_dl_layer0));
        if (!chosen.ok()) {
            return chosen.error();
        }
        p.report.layer_break = chosen.value().layer0_sectors;
        p.report.cell_start = chosen.value().cell_start;
        p.report.padding = chosen.value().padding;
        p.report.sectors += chosen.value().padding;
        p.build.data_padding = chosen.value().padding;
    }
    return prepared;
}

}  // namespace

/// Lists the regular files of the folder and sorts them in disc order.
Result<std::vector<std::filesystem::path>> dvd_video_files(const std::filesystem::path& video_ts) {
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::directory_iterator(video_ts, ec)) {
        if (e.is_regular_file()) {
            files.push_back(e.path());
        }
    }
    if (ec) {
        return fail(ErrorCode::not_found, "Cannot read the folder " + path_to_utf8(video_ts));
    }
    /// Puts the files in the order of the disc.
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
        return disc_order(path_to_utf8(a.filename())) < disc_order(path_to_utf8(b.filename()));
    });
    if (files.empty() || upper(path_to_utf8(files.front().filename())) != "VIDEO_TS.IFO") {
        return fail(ErrorCode::not_found, "The folder " + path_to_utf8(video_ts) + " has no VIDEO_TS.IFO");
    }
    return files;
}

/// Keeps letters, digits and "_" in capitals, turns spaces and "-" into "_", and cuts at 32 characters.
std::string dvd_volume_label(const std::string& name) {
    std::string out;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) != 0 && u < 0x80) {
            out.push_back(static_cast<char>(std::toupper(u)));
        } else if ((c == ' ' || c == '-' || c == '_') && !out.empty() && out.back() != '_') {
            out.push_back('_');
        }
        if (out.size() == 32) {
            break;
        }
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    return out.empty() ? std::string("DVD_VIDEO") : out;
}

/// Prepares the image without a write.
Result<DvdImageReport> plan_dvd_image(const std::filesystem::path& folder, const DvdImageOptions& options) {
    auto prepared = prepare(folder, options, {}, nullptr);
    if (!prepared.ok()) {
        return prepared.error();
    }
    return prepared.value()->report;
}

/// Prepares the image, then writes it into a new file. A failed write removes the file.
Result<DvdImageReport> make_dvd_image(const std::filesystem::path& folder, const std::filesystem::path& image,
                                      const DvdImageOptions& options, const std::function<void(f64)>& progress,
                                      const std::atomic<bool>* cancel) {
    auto prepared = prepare(folder, options, progress, cancel);
    if (!prepared.ok()) {
        return prepared.error();
    }
    auto& p = *prepared.value();
    auto sink = fs::FileSink::create(image, static_cast<u32>(kSector));
    if (!sink.ok()) {
        return sink.error();
    }
    auto built = p.builder.build(*sink.value(), p.build);
    sink.value().reset();
    if (!built.ok()) {
        std::error_code ec;
        std::filesystem::remove(image, ec);
        return built.error();
    }
    p.report.image = image;
    p.report.sectors = built.value().blocks;
    return p.report;
}

/// Reads each VTS IFO of /VIDEO_TS, finds the VOBU starts on an ECC block, and lets core choose among them.
u64 dvd_video_layer_break(fs::Volume& volume, u64 sectors) {
    if (sectors <= dvd::disc_sectors(dvd::DiscSize::dvd5)) {
        return 0;
    }
    auto folder = volume.find("/VIDEO_TS");
    if (!folder.ok()) {
        return 0;
    }
    auto entries = volume.list(folder.value());
    if (!entries.ok()) {
        return 0;
    }
    std::vector<std::pair<u64, std::vector<u8>>> sets;
    for (const auto& e : entries.value()) {
        const std::string n = upper(e.name);
        if (e.folder || !n.starts_with("VTS_") || !n.ends_with("_0.IFO") || e.extents.empty() || e.size > (1U << 24)) {
            continue;
        }
        std::vector<u8> bytes(static_cast<usize>(e.size));
        auto read = volume.read(e, 0, bytes);
        if (!read.ok() || read.value() != bytes.size()) {
            continue;
        }
        sets.emplace_back(e.extents.front().block, std::move(bytes));
    }
    auto points = disc_points(sets);
    if (!points.ok()) {
        return 0;
    }
    std::vector<dvd::BreakPoint> aligned;
    for (const auto& p : points.value()) {
        if (p.sector % dvd::kEccSectors == 0) {
            aligned.push_back(p);
        }
    }
    auto chosen = dvd::choose_layer_break(aligned, sectors, static_cast<u64>(cd::dvd_plus_r_dl_layer0));
    return chosen.ok() ? chosen.value().layer0_sectors : 0;
}

}  // namespace dc::dub
