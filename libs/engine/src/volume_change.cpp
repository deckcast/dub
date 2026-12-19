// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/dub/data_build.hpp>
#include <deckcast/dub/volume_change.hpp>

#include <algorithm>
#include <fstream>
#include <system_error>
#include <utility>

namespace dc::dub {
namespace {

/// One file or folder of the copy, in the order of the writes.
struct CopyItem {
    std::filesystem::path source;  ///< The file or the folder of the computer.
    std::string target;            ///< The path in the volume.
    u64 size{0};                   ///< The size of a file; 0 for a folder.
    bool folder{false};            ///< The item is a folder.
};

/// Joins a folder of the volume and a name with one '/'.
std::string join(std::string_view folder, std::string_view name) {
    std::string out(folder);
    while (!out.empty() && out.back() == '/') {
        out.pop_back();
    }
    out += '/';
    out += name;
    return out;
}

/// Adds the source, and for a folder each of its entries in name order, to the list (depth first, so that each
/// folder comes before its contents).
Result<void> collect(const std::filesystem::path& source, const std::string& folder, std::vector<CopyItem>& out) {
    std::error_code ec;
    const std::string target = join(folder, path_to_utf8(source.filename()));
    if (std::filesystem::is_directory(source, ec)) {
        out.push_back(CopyItem{source, target, 0, true});
        std::vector<std::filesystem::path> children;
        for (const auto& item : std::filesystem::directory_iterator(source, ec)) {
            children.push_back(item.path());
        }
        if (ec) {
            return fail(ErrorCode::io, "Cannot read the folder " + path_to_utf8(source));
        }
        std::sort(children.begin(), children.end());
        for (const auto& child : children) {
            if (auto r = collect(child, target, out); !r.ok()) {
                return r;
            }
        }
        return {};
    }
    if (!std::filesystem::is_regular_file(source, ec)) {
        return fail(ErrorCode::not_found, path_to_utf8(source) + " is not a file or a folder");
    }
    const u64 size = std::filesystem::file_size(source, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot read the size of " + path_to_utf8(source));
    }
    out.push_back(CopyItem{source, target, size, false});
    return {};
}

/// Gives a reader of the data of a file of the computer. The writer reads in order, so the stream seeks only when
/// the offset is not the next byte.
fs::FileDataReader file_reader(std::ifstream& in, const std::filesystem::path& source) {
    return [&in, source](u64 offset, std::span<u8> out) -> Result<void> {
        if (static_cast<u64>(in.tellg()) != offset) {
            in.seekg(static_cast<std::streamoff>(offset));
        }
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (static_cast<usize>(in.gcount()) != out.size()) {
            return fail(ErrorCode::io, "Cannot read " + path_to_utf8(source));
        }
        return {};
    };
}

/// Tells if a change has the paths that it needs.
bool complete(const VolumeChange& change) noexcept {
    switch (change.kind) {
        case VolumeChangeKind::add: return change.paths.size() == 1 && !change.sources.empty();
        case VolumeChangeKind::rename: return change.paths.size() == 1 && !change.new_name.empty();
        case VolumeChangeKind::make_folder:
        case VolumeChangeKind::remove: return !change.paths.empty();
    }
    return false;
}

}  // namespace

/// Fills the add change.
VolumeChange volume_add(std::vector<std::filesystem::path> sources, std::string folder, bool replace) {
    VolumeChange change;
    change.kind = VolumeChangeKind::add;
    change.sources = std::move(sources);
    change.paths = {std::move(folder)};
    change.replace = replace;
    return change;
}

/// Lists all items first (for the progress over all bytes), then makes each folder and adds each file.
Result<VolumeChangeReport> copy_into_volume(fs::VolumeWriter& writer, const VolumeChange& change) {
    const std::string folder = change.paths.empty() ? std::string("/") : change.paths.front();
    std::vector<CopyItem> items;
    for (const auto& source : change.sources) {
        if (auto r = collect(source, folder, items); !r.ok()) {
            return r.error();
        }
    }
    u64 total = 0;
    for (const auto& item : items) {
        total += item.size;
    }
    VolumeChangeReport report;
    u64 done = 0;
    for (const auto& item : items) {
        if (change.cancel != nullptr && change.cancel->load()) {
            return fail(ErrorCode::conflict, "The copy was stopped");
        }
        if (item.folder) {
            if (auto made = writer.make_folder(item.target, file_date(item.source)); !made.ok()) {
                return made.error();
            }
            ++report.folders;
            continue;
        }
        std::ifstream in(item.source, std::ios::binary);
        if (!in) {
            return fail(ErrorCode::io, "Cannot open " + path_to_utf8(item.source));
        }
        fs::AddFileOptions options;
        options.modified = file_date(item.source);
        options.replace = change.replace;
        options.cancel = change.cancel;
        if (change.progress && total != 0) {
            options.progress = [&change, done, total, size = item.size](f64 f) {
                change.progress((static_cast<f64>(done) + f * static_cast<f64>(size)) / static_cast<f64>(total));
            };
        }
        if (auto added = writer.add_file(item.target, item.size, file_reader(in, item.source), options); !added.ok()) {
            return added.error();
        }
        done += item.size;
        ++report.files;
        report.bytes += item.size;
    }
    if (change.progress) {
        change.progress(1.0);
    }
    return report;
}

/// Opens the writer, does the change, and flushes even after an error, so that the changes made before it are on
/// the drive.
Result<VolumeChangeReport> apply_volume_change(fs::RawDrive& drive, u64 offset, u64 bytes, const VolumeChange& change) {
    if (!complete(change)) {
        return fail(ErrorCode::invalid_argument, "The change has not got the paths that it needs");
    }
    auto opened = fs::open_volume_writer(drive, offset, bytes);
    if (!opened.ok()) {
        return opened.error();
    }
    auto& writer = *opened.value();
    Result<VolumeChangeReport> result = VolumeChangeReport{};
    switch (change.kind) {
        case VolumeChangeKind::add: result = copy_into_volume(writer, change); break;
        case VolumeChangeKind::make_folder:
            for (const auto& path : change.paths) {
                if (auto made = writer.make_folder(path, {}, true); !made.ok()) {
                    result = made.error();
                    break;
                }
                ++result.value().folders;
            }
            break;
        case VolumeChangeKind::rename:
            if (auto renamed = writer.rename(change.paths.front(), change.new_name); !renamed.ok()) {
                result = renamed.error();
            }
            break;
        case VolumeChangeKind::remove:
            for (const auto& path : change.paths) {
                if (auto removed = writer.remove(path); !removed.ok()) {
                    result = removed.error();
                    break;
                }
                ++result.value().files;
            }
            break;
    }
    const auto flushed = writer.flush();
    if (!result.ok()) {
        return result;
    }
    if (!flushed.ok()) {
        return flushed.error();
    }
    result.value().file_system = writer.file_system();
    result.value().free_bytes = writer.free_bytes();
    return result;
}

}  // namespace dc::dub
