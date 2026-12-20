// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/floppy_batch.hpp>

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/dub/floppy_image.hpp>

#include <cstdio>
#include <fstream>
#include <system_error>

namespace dc::dub {
namespace {

/// Makes a label safe for a file name: characters that Windows refuses become _.
std::string safe_label(std::string_view label) {
    std::string out;
    for (const char c : label) {
        const auto u = static_cast<unsigned char>(c);
        const bool bad = u < 0x20 || c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' ||
                         c == '|' || c == '?' || c == '*';
        out.push_back(bad ? '_' : c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) {
        out.pop_back();
    }
    return out.empty() ? std::string("NO_NAME") : out;
}

/// Gives the number with at least a count of digits.
std::string padded(u32 number, usize digits) {
    std::string text = std::to_string(number);
    if (text.size() < digits) {
        text.insert(0, digits - text.size(), '0');
    }
    return text;
}

/// Writes bytes to a file under a temporary name and renames it.
Result<void> write_sectors(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::filesystem::path temp = file;
    temp += ".part";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            std::error_code ec;
            std::filesystem::remove(temp, ec);
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
        }
    }
    std::error_code ec;
    std::filesystem::rename(temp, file, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    return {};
}

/// Reads one disk and saves it. It fills the file, the label, the bad sectors or the error of the disk.
Result<void> read_one(const FloppyBatchSettings& settings, FloppyBatchDisk& disk, const fs::FloppyProgress& progress,
                      const std::atomic<bool>* cancel) {
    auto read = read_floppy_drive(settings.drive, progress, cancel);
    if (!read.ok()) {
        if (read.error().code == ErrorCode::conflict) {
            return read.error();
        }
        disk.error = read.error().message;
        return {};
    }
    disk.bad_sectors = read.value().report.bad.size();
    auto bytes = read.value().report.image;
    auto image = FloppyImage::from_sectors(std::move(read.value().report.image), {});
    disk.label = image.ok() ? image.value().label() : std::string();
    const auto file = batch_image_name(settings.pattern, disk.number, disk.label);
    std::error_code ec;
    if (!settings.overwrite && std::filesystem::exists(file, ec)) {
        disk.error = path_to_utf8(file) + " is there already";
        return {};
    }
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    Result<void> saved;
    if (image.ok()) {
        saved = image.value().save(file);
    } else if (floppy_file_kind(file) == FloppyFileKind::sectors) {
        saved = write_sectors(file, bytes);
    } else {
        saved = fail(ErrorCode::unsupported, "The disk has no FAT volume; use a pattern for a file of sectors (.img)");
    }
    if (!saved.ok()) {
        disk.error = saved.error().message;
        return {};
    }
    disk.file = file;
    return {};
}

}  // namespace

/// Replaces the runs of # and {label}, or adds the number before the extension.
std::filesystem::path batch_image_name(const std::filesystem::path& pattern, u32 number, std::string_view label) {
    const std::string text = path_to_utf8(pattern);
    std::string out;
    bool numbered = false;
    for (usize i = 0; i < text.size();) {
        if (text[i] == '#') {
            usize run = 0;
            while (i + run < text.size() && text[i + run] == '#') {
                ++run;
            }
            out += padded(number, run);
            numbered = true;
            i += run;
        } else if (text.compare(i, 7, "{label}") == 0) {
            out += safe_label(label);
            i += 7;
        } else {
            out.push_back(text[i]);
            ++i;
        }
    }
    auto path = path_from_utf8(out);
    if (!numbered) {
        const auto ext = path.extension();
        auto stem = path.stem();
        stem += "-" + std::to_string(number);
        stem += ext;
        path = path.has_parent_path() ? path.parent_path() / stem : stem;
    }
    return path;
}

/// Asks for each disk, reads it and saves it, until the count is reached or the user stops.
Result<std::vector<FloppyBatchDisk>> run_floppy_batch(const FloppyBatchSettings& settings, const NextDisk& next,
                                                      const DiskDone& done, const fs::FloppyProgress& progress,
                                                      const std::atomic<bool>* cancel) {
    if (settings.pattern.empty()) {
        return fail(ErrorCode::invalid_argument, "The batch needs a pattern for the names of the images");
    }
    std::vector<FloppyBatchDisk> disks;
    u32 number = settings.first;
    u32 saved = 0;
    while (settings.count == 0 || saved < settings.count) {
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The batch was stopped");
        }
        if (!next || !next(number)) {
            break;
        }
        FloppyBatchDisk disk;
        disk.number = number;
        if (auto r = read_one(settings, disk, progress, cancel); !r.ok()) {
            return r.error();
        }
        if (done) {
            done(disk);
        }
        if (disk.error.empty()) {
            ++number;
            ++saved;
        }
        disks.push_back(std::move(disk));
    }
    return disks;
}

/// Names the file and tells the bad sectors or the error.
std::string describe_batch_disk(const FloppyBatchDisk& disk) {
    if (!disk.error.empty()) {
        return "Disk " + std::to_string(disk.number) + ": not saved: " + disk.error;
    }
    std::string line = path_to_utf8(disk.file) + ": saved";
    if (!disk.label.empty()) {
        line += " (label " + disk.label + ")";
    }
    if (disk.bad_sectors > 0) {
        line += ", " + std::to_string(disk.bad_sectors) + (disk.bad_sectors == 1 ? " bad sector" : " bad sectors");
    }
    return line;
}

}  // namespace dc::dub
