// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dvd_import.hpp>

#include <deckcast/dvd/import.hpp>
#include <deckcast/dvd/project_file.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/dvd_video.hpp>

#include <fstream>
#include <system_error>

namespace dc::dub {
namespace {

/// The sector size of the VOB files.
constexpr u64 kSector = 2048;

/// Writes a picture as a 24-bit BMP file (rows from the bottom, each padded to 4 bytes).
Result<void> write_bmp(const std::filesystem::path& file, const media::RgbFrame& frame) {
    const u32 row = (frame.width * 3 + 3) / 4 * 4;
    const u32 data = row * frame.height;
    std::vector<u8> out(54 + static_cast<usize>(data), 0);
    /// Writes a 32-bit value, low byte first.
    auto put32 = [&out](usize at, u32 v) {
        for (usize k = 0; k < 4; ++k) {
            out[at + k] = static_cast<u8>(v >> (8 * k));
        }
    };
    out[0] = 'B';
    out[1] = 'M';
    put32(2, static_cast<u32>(out.size()));
    put32(10, 54);
    put32(14, 40);
    put32(18, frame.width);
    put32(22, frame.height);
    out[26] = 1;
    out[28] = 24;
    put32(34, data);
    for (u32 y = 0; y < frame.height; ++y) {
        const u8* src = frame.pixels.data() + static_cast<usize>(frame.height - 1 - y) * frame.width * 3;
        u8* dst = out.data() + 54 + static_cast<usize>(y) * row;
        for (u32 x = 0; x < frame.width; ++x) {
            dst[x * 3] = src[x * 3 + 2];
            dst[x * 3 + 1] = src[x * 3 + 1];
            dst[x * 3 + 2] = src[x * 3];
        }
    }
    std::ofstream f(file, std::ios::binary);
    f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (!f) {
        return fail(ErrorCode::io, "The picture " + file.string() + " could not be written");
    }
    return {};
}

/// Copies the parts of the VOB files into one file, and sends the sectors done.
Result<u64> copy_spans(const std::vector<dvd::VobSpan>& spans, const std::filesystem::path& file, u64& done, u64 total,
                       const DvdImportProgressFn& progress, const std::atomic<bool>* cancel) {
    std::ofstream out(file, std::ios::binary);
    if (!out) {
        return fail(ErrorCode::io, "The stream " + file.string() + " could not be made");
    }
    std::vector<char> block(static_cast<usize>(kSector) * 256);
    u64 bytes = 0;
    for (const auto& span : spans) {
        std::ifstream in(span.file, std::ios::binary);
        if (!in) {
            return fail(ErrorCode::not_found, "The VOB file " + span.file.string() + " could not be opened");
        }
        in.seekg(static_cast<std::streamoff>(span.first_sector * kSector));
        u64 left = span.sectors;
        while (left > 0) {
            if (cancel != nullptr && cancel->load()) {
                return fail(ErrorCode::conflict, "The import was stopped");
            }
            const u64 n = std::min<u64>(left, block.size() / kSector);
            in.read(block.data(), static_cast<std::streamsize>(n * kSector));
            const auto got = static_cast<u64>(in.gcount());
            if (got == 0) {
                break;  // A VOB file shorter than its IFO says: keep what is there.
            }
            out.write(block.data(), static_cast<std::streamsize>(got));
            bytes += got;
            left -= n;
            done += n;
            if (progress) {
                progress(done, total);
            }
        }
    }
    if (!out) {
        return fail(ErrorCode::io, "The stream " + file.string() + " could not be written");
    }
    return bytes;
}

}  // namespace

/// Reads the folder with core, copies the streams, makes the still pictures and saves the project.
Result<DvdImportReport> import_dvd_folder(const std::filesystem::path& folder,
                                          const std::filesystem::path& project_file,
                                          const DvdImportProgressFn& progress, const std::atomic<bool>* cancel) {
    std::error_code ec;
    if (std::filesystem::exists(project_file, ec)) {
        return fail(ErrorCode::invalid_argument, "The project file " + project_file.string() + " exists");
    }
    auto imported = dvd::import_video_ts(folder);
    if (!imported.ok()) {
        return imported.error();
    }
    auto& data = imported.value();
    auto& project = data.project;
    const auto base = project_file.parent_path().empty() ? std::filesystem::path(".") : project_file.parent_path();
    std::filesystem::create_directories(base, ec);
    if (project_file.has_stem()) {
        project.name = project_file.stem().string();
    }

    u64 total = 0;
    for (const auto* streams : {&data.titles, &data.menus}) {
        for (const auto& [id, s] : *streams) {
            for (const auto& span : s.spans) {
                total += span.sectors;
            }
        }
    }
    DvdImportReport report;
    report.titles = project.titles.size();
    report.menus = project.menus.size();
    report.notes = data.notes;
    u64 done = 0;
    for (const auto* streams : {&data.titles, &data.menus}) {
        for (const auto& [id, s] : *streams) {
            const auto file = base / s.name;
            auto bytes = copy_spans(s.spans, file, done, total, progress, cancel);
            if (!bytes.ok()) {
                return bytes.error();
            }
            report.bytes += bytes.value();
            report.files.push_back(file);
        }
    }

    for (auto& menu : project.menus) {
        auto it = data.menus.find(menu.id);
        if (it == data.menus.end()) {
            continue;
        }
        const auto stream = base / it->second.name;
        // The sound of the menu VOB plays as the music of the menu.
        if (auto decoder = media::Decoder::open(stream); decoder.ok()) {
            menu.music = it->second.name;
        }
        if (!it->second.still) {
            continue;  // A moving menu keeps its video as the background.
        }
        auto info = media::probe_video(stream);
        media::VideoFrameRequest request;
        request.fps = 1.0;
        request.max_frames = 1;
        if (info.ok() && info.value().width > 0 && info.value().height > 0) {
            request.width = info.value().width;
            request.height = info.value().height;
        }
        auto frames = media::read_video_frames(stream, request, cancel);
        if (!frames.ok() || frames.value().empty()) {
            report.notes.push_back(menu.name + ": the still picture could not be read, so the menu keeps its video");
            continue;
        }
        const auto picture = std::filesystem::path(it->second.name).replace_extension(".bmp");
        if (auto written = write_bmp(base / picture, frames.value().front()); !written.ok()) {
            return written.error();
        }
        report.files.push_back(base / picture);
        menu.background = picture.string();
    }

    if (auto written = dvd::write_project(project_file, project); !written.ok()) {
        return written.error();
    }
    return report;
}

}  // namespace dc::dub
