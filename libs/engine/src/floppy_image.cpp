// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/floppy_image.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/greaseweazle.hpp>
#include <deckcast/fs/kryoflux.hpp>
#include <deckcast/fs/msa.hpp>
#include <deckcast/fs/packed_image.hpp>
#include <deckcast/fs/pc98.hpp>
#include <deckcast/fs/scp.hpp>
#include <deckcast/fs/volume_header.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <ctime>
#include <fstream>
#include <functional>
#include <span>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// Gives the extension in lower case, with its dot.
std::string lower_extension(const std::filesystem::path& file) {
    std::string ext = path_to_utf8(file.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

/// Joins a folder of the image and a name with one '/'.
std::string join(std::string_view folder, std::string_view name) {
    std::string out(folder);
    while (!out.empty() && out.back() == '/') {
        out.pop_back();
    }
    out += '/';
    out += name;
    return out;
}

/// Converts the time of a file to local calendar time, or gives an empty date.
fs::DateTime file_date(const std::filesystem::path& path) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return {};
    }
#if defined(_MSC_VER)
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(time);
#else
    // libc++ on macOS has no clock_cast; the file clock gives the conversion.
    const auto system = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        std::filesystem::file_time_type::clock::to_sys(time));
#endif
    const std::time_t t = std::chrono::system_clock::to_time_t(system);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &t) != 0) {
        return {};
    }
#else
    if (localtime_r(&t, &local) == nullptr) {
        return {};
    }
#endif
    fs::DateTime d;
    d.year = local.tm_year + 1900;
    d.month = local.tm_mon + 1;
    d.day = local.tm_mday;
    d.hour = local.tm_hour;
    d.minute = local.tm_min;
    d.second = local.tm_sec;
    return d;
}

/// Sets the time of a file from a local calendar date. A date that is not set changes nothing.
void set_file_date(const std::filesystem::path& path, const fs::DateTime& d) {
    if (!d.valid()) {
        return;
    }
    std::tm local{};
    local.tm_year = d.year - 1900;
    local.tm_mon = d.month - 1;
    local.tm_mday = d.day;
    local.tm_hour = d.hour;
    local.tm_min = d.minute;
    local.tm_sec = d.second;
    local.tm_isdst = -1;
    const std::time_t t = std::mktime(&local);
    if (t == static_cast<std::time_t>(-1)) {
        return;
    }
    const auto system = std::chrono::system_clock::from_time_t(t);
#if defined(_MSC_VER)
    const auto time = std::chrono::clock_cast<std::filesystem::file_time_type::clock>(system);
#else
    const auto time = std::chrono::time_point_cast<std::filesystem::file_time_type::duration>(
        std::filesystem::file_time_type::clock::from_sys(system));
#endif
    std::error_code ec;
    std::filesystem::last_write_time(path, time, ec);
}

/// Reads all bytes of a file, or fails with io.
Result<std::vector<u8>> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot open " + path_to_utf8(file));
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    return bytes;
}

/// Writes bytes to a file, or fails with io.
Result<void> write_file(const std::filesystem::path& file, std::span<const u8> bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    return {};
}

/// Reads the image of an IMZ file: the bytes of its largest entry.
Result<std::vector<u8>> read_imz(const std::filesystem::path& file) {
    auto source = fs::open_packed_source(file);
    if (!source.ok()) {
        return source.error();
    }
    const fs::PackedInfo* info = fs::packed_info(*source.value());
    const u64 size = info != nullptr ? info->size : source.value()->block_count() * source.value()->block_size();
    if (size > u64{64} * 1024 * 1024) {
        return fail(ErrorCode::unsupported, "The image in " + path_to_utf8(file) + " is too large for a floppy");
    }
    std::vector<u8> bytes(static_cast<usize>(size));
    if (auto r = source.value()->read_bytes(0, bytes); !r.ok()) {
        return r.error();
    }
    return bytes;
}

}  // namespace

/// Compares the extension with ".imz", ".msa", ".scp", ".fdi" and the D88 extensions, and the name with the form of
/// a KryoFlux track file.
FloppyFileKind floppy_file_kind(const std::filesystem::path& file) {
    if (fs::is_kryoflux_track_name(file)) {
        return FloppyFileKind::kryoflux;
    }
    static constexpr std::array<std::string_view, 5> kD88{".d88", ".d77", ".88d", ".d98", ".98d"};
    const std::string ext = lower_extension(file);
    if (std::find(kD88.begin(), kD88.end(), ext) != kD88.end()) {
        return FloppyFileKind::d88;
    }
    return ext == ".imz"   ? FloppyFileKind::imz
           : ext == ".msa" ? FloppyFileKind::msa
           : ext == ".scp" ? FloppyFileKind::scp
           : ext == ".fdi" ? FloppyFileKind::fdi
                           : FloppyFileKind::sectors;
}

/// Looks for the extension in the list of floppy image extensions.
bool is_floppy_image_file(const std::filesystem::path& file) {
    static constexpr std::array<std::string_view, 15> kExtensions{".ima", ".img", ".vfd", ".flp", ".dsk",
                                                                  ".st",  ".msa", ".imz", ".scp", ".fdi",
                                                                  ".d88", ".d77", ".88d", ".d98", ".98d"};
    const std::string ext = lower_extension(file);
    return std::find(kExtensions.begin(), kExtensions.end(), ext) != kExtensions.end() ||
           fs::is_kryoflux_track_name(file);
}

/// Keeps the image, its file and its state.
FloppyImage::FloppyImage(fs::FatImage image, std::filesystem::path file, bool changed)
    : image_(std::move(image)), file_(std::move(file)), changed_(changed) {}

/// Opens the sectors with the FAT reader and keeps them as a changed image.
Result<FloppyImage> FloppyImage::from_sectors(std::vector<u8> sectors, std::filesystem::path file) {
    auto image = fs::FatImage::open(std::move(sectors));
    if (!image.ok()) {
        return image.error();
    }
    return FloppyImage(std::move(image).value(), std::move(file), true);
}

/// Finds the format by name and formats an image of it.
Result<FloppyImage> FloppyImage::create(std::string_view format, const fs::FloppyOptions& options) {
    const fs::FloppyFormat* found = fs::find_floppy_format(format);
    if (found == nullptr) {
        return fail(ErrorCode::not_found, "No floppy format has the name " + std::string(format));
    }
    auto bytes = fs::make_floppy_image(*found, options);
    if (!bytes.ok()) {
        return bytes.error();
    }
    auto image = fs::FatImage::open(std::move(bytes).value());
    if (!image.ok()) {
        return image.error();
    }
    return FloppyImage(std::move(image).value(), {}, true);
}

/// Reads the sectors, the IMZ entry or the decoded MSA tracks, and opens the FAT volume.
Result<FloppyImage> FloppyImage::open(const std::filesystem::path& file) {
    const auto kind = floppy_file_kind(file);
    if (kind == FloppyFileKind::kryoflux) {
        auto dump = fs::read_kryoflux_dump(file);
        if (!dump.ok()) {
            return dump.error();
        }
        auto image = fs::FatImage::open(std::move(dump.value().image));
        if (!image.ok()) {
            return image.error();
        }
        FloppyImage opened(std::move(image).value(), file, false);
        opened.flux_ = std::move(dump.value().flux);
        return opened;
    }
    auto bytes = kind == FloppyFileKind::imz ? read_imz(file) : read_file(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    fs::FluxMap flux;
    if (kind == FloppyFileKind::msa) {
        auto disk = fs::decode_msa(bytes.value());
        if (!disk.ok()) {
            return disk.error();
        }
        bytes = std::move(disk.value().image);
    } else if (kind == FloppyFileKind::scp) {
        auto scp = fs::decode_scp(bytes.value());
        if (!scp.ok()) {
            return scp.error();
        }
        auto report = fs::read_scp_image(scp.value());
        if (!report.ok()) {
            return report.error();
        }
        bytes = std::move(report.value().image);
        flux = std::move(report.value().flux);
    } else if (kind == FloppyFileKind::d88 || kind == FloppyFileKind::fdi) {
        auto disk = fs::is_d88(bytes.value()) ? fs::decode_d88(bytes.value())
                    : fs::is_fdi(bytes.value())
                        ? fs::decode_fdi(bytes.value())
                        : Result<fs::Pc98Disk>(fail(ErrorCode::parse, "The file is not a D88 or FDI image"));
        if (!disk.ok()) {
            return disk.error();
        }
        bytes = std::move(disk.value().image);
    }
    auto image = fs::FatImage::open(std::move(bytes).value());
    if (!image.ok()) {
        return image.error();
    }
    FloppyImage opened(std::move(image).value(), file, false);
    opened.flux_ = std::move(flux);
    return opened;
}

/// Writes a temporary file next to the target and renames it.
Result<void> FloppyImage::save(const std::filesystem::path& file) {
    if (floppy_file_kind(file) == FloppyFileKind::kryoflux) {
        const auto* format = this->format();
        if (format == nullptr) {
            return fail(ErrorCode::invalid_argument, "The image does not have the size of a floppy format");
        }
        auto geometry = fs::track_geometry(*format);
        if (!geometry.ok()) {
            return geometry.error();
        }
        const auto folder = file.has_parent_path() ? file.parent_path() : std::filesystem::path(".");
        if (auto saved = fs::save_kryoflux_image(folder, geometry.value(), image_.bytes()); !saved.ok()) {
            return saved;
        }
        file_ = file;
        changed_ = false;
        return {};
    }
    std::filesystem::path temp = file;
    temp += ".part";
    Result<void> written;
    if (floppy_file_kind(file) == FloppyFileKind::imz) {
        fs::MemorySource source(image_.bytes(), 512);
        fs::PackOptions options;
        options.format = fs::PackedFormat::zip;
        options.level = 9;
        std::filesystem::path inner = file.filename();
        inner.replace_extension(".IMA");
        options.inner_name = inner;
        written = fs::write_packed_image(temp, source, options);
    } else if (floppy_file_kind(file) == FloppyFileKind::scp) {
        const auto* format = this->format();
        if (format == nullptr) {
            return fail(ErrorCode::invalid_argument, "The image does not have the size of a floppy format");
        }
        auto geometry = fs::track_geometry(*format);
        if (!geometry.ok()) {
            return geometry.error();
        }
        auto scp = fs::save_scp_image(geometry.value(), image_.bytes());
        if (!scp.ok()) {
            return scp.error();
        }
        written = write_file(temp, scp.value());
    } else if (floppy_file_kind(file) == FloppyFileKind::d88 || floppy_file_kind(file) == FloppyFileKind::fdi) {
        auto geometry = fs::pc98_geometry(image_.bytes());
        if (!geometry.ok()) {
            return geometry.error();
        }
        auto encoded = floppy_file_kind(file) == FloppyFileKind::d88
                           ? fs::encode_d88(image_.bytes(), geometry.value(), fs::d88_media(geometry.value()))
                           : fs::encode_fdi(image_.bytes(), geometry.value());
        if (!encoded.ok()) {
            return encoded.error();
        }
        written = write_file(temp, encoded.value());
    } else if (floppy_file_kind(file) == FloppyFileKind::msa) {
        auto geometry = fs::floppy_geometry(image_.bytes());
        if (!geometry.ok()) {
            return geometry.error();
        }
        auto msa = fs::encode_msa(image_.bytes(), geometry.value().first, geometry.value().second);
        if (!msa.ok()) {
            return msa.error();
        }
        written = write_file(temp, msa.value());
    } else {
        written = write_file(temp, image_.bytes());
    }
    std::error_code ec;
    if (!written.ok()) {
        std::filesystem::remove(temp, ec);
        return written;
    }
    std::filesystem::rename(temp, file, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    file_ = file;
    changed_ = false;
    return {};
}

/// Opens the bytes with the FAT reader of core and lists the folder.
Result<std::vector<fs::Entry>> FloppyImage::list(std::string_view folder) const {
    fs::MemorySource source(image_.bytes(), 512);
    auto volume = fs::open_fat(source);
    if (!volume.ok()) {
        return volume.error();
    }
    if (folder.empty() || folder == "/") {
        return volume.value().list(volume.value().root());
    }
    auto entry = volume.value().find(folder);
    if (!entry.ok()) {
        return entry.error();
    }
    if (!entry.value().folder) {
        return fail(ErrorCode::invalid_argument, std::string(folder) + " is a file, not a folder");
    }
    return volume.value().list(entry.value());
}

/// Checks the target folder, then copies the source.
Result<void> FloppyImage::inject(const std::filesystem::path& source, std::string_view folder, bool replace) {
    if (!folder.empty() && folder != "/") {
        auto listed = list(folder);
        if (!listed.ok()) {
            return listed.error();
        }
    }
    return inject_one(source, std::string(folder), replace);
}

/// Adds the file, or makes the folder and adds each of its entries in name order.
Result<void> FloppyImage::inject_one(const std::filesystem::path& source, const std::string& folder, bool replace) {
    std::error_code ec;
    const std::string name = path_to_utf8(source.filename());
    const std::string target = join(folder, name);
    if (std::filesystem::is_directory(source, ec)) {
        auto made = image_.make_folder(target, file_date(source), false);
        if (!made.ok()) {
            return made;
        }
        changed_ = true;
        std::vector<std::filesystem::path> children;
        for (const auto& item : std::filesystem::directory_iterator(source, ec)) {
            children.push_back(item.path());
        }
        if (ec) {
            return fail(ErrorCode::io, "Cannot read the folder " + path_to_utf8(source));
        }
        std::sort(children.begin(), children.end());
        for (const auto& child : children) {
            if (auto r = inject_one(child, target, replace); !r.ok()) {
                return r;
            }
        }
        return {};
    }
    if (!std::filesystem::is_regular_file(source, ec)) {
        return fail(ErrorCode::not_found, path_to_utf8(source) + " is not a file or a folder");
    }
    auto data = read_file(source);
    if (!data.ok()) {
        return data.error();
    }
    auto added = image_.add_file(target, data.value(), file_date(source), replace);
    if (added.ok()) {
        changed_ = true;
    }
    return added;
}

/// Reads the entry, then writes the file or makes the folder and extracts each of its entries.
Result<void> FloppyImage::extract(std::string_view path, const std::filesystem::path& target, bool overwrite) const {
    fs::MemorySource source(image_.bytes(), 512);
    auto volume = fs::open_fat(source);
    if (!volume.ok()) {
        return volume.error();
    }
    auto entry = volume.value().find(path);
    if (!entry.ok()) {
        return entry.error();
    }
    std::error_code ec;
    std::filesystem::create_directories(target, ec);
    // The recursion writes one entry of the volume into a folder of the computer.
    std::function<Result<void>(const fs::Entry&, const std::filesystem::path&)> write;
    /// Writes a file with its date, or a folder with its entries.
    write = [&](const fs::Entry& e, const std::filesystem::path& into) -> Result<void> {
        const std::filesystem::path out = into / path_from_utf8(e.name);
        std::error_code err;
        if (e.folder) {
            std::filesystem::create_directories(out, err);
            if (err) {
                return fail(ErrorCode::io, "Cannot make the folder " + path_to_utf8(out));
            }
            auto children = volume.value().list(e);
            if (!children.ok()) {
                return children.error();
            }
            for (const auto& child : children.value()) {
                if (auto r = write(child, out); !r.ok()) {
                    return r;
                }
            }
            return {};
        }
        if (!overwrite && std::filesystem::exists(out, err)) {
            return fail(ErrorCode::conflict, path_to_utf8(out) + " is there already");
        }
        std::vector<u8> data(static_cast<usize>(e.size));
        auto n = volume.value().read(e, 0, data);
        if (!n.ok()) {
            return n.error();
        }
        if (auto r = write_file(out, data); !r.ok()) {
            return r;
        }
        set_file_date(out, e.modified);
        return {};
    };
    return write(entry.value(), target);
}

/// Deletes with the FAT editor of core.
Result<void> FloppyImage::remove(std::string_view path) {
    auto r = image_.remove(path);
    changed_ = changed_ || r.ok();
    return r;
}

/// Renames with the FAT editor of core.
Result<void> FloppyImage::rename(std::string_view path, std::string_view new_name) {
    auto r = image_.rename(path, new_name);
    changed_ = changed_ || r.ok();
    return r;
}

/// Makes the folder and its missing parents with the date of now.
Result<void> FloppyImage::make_folder(std::string_view path) {
    auto r = image_.make_folder(path, fs::now_local(), true);
    changed_ = changed_ || r.ok();
    return r;
}

/// Sets the label with the FAT editor of core.
Result<void> FloppyImage::set_label(std::string_view label) {
    auto r = image_.set_label(label);
    changed_ = changed_ || r.ok();
    return r;
}

/// Reads 512 bytes and gives them to the FAT editor of core.
Result<void> FloppyImage::load_boot_sector(const std::filesystem::path& file) {
    auto bytes = read_file(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    if (bytes.value().size() < 512) {
        return fail(ErrorCode::invalid_argument, path_to_utf8(file) + " has fewer than 512 bytes");
    }
    auto r = image_.set_boot_sector(std::span<const u8>(bytes.value()).first(512));
    changed_ = changed_ || r.ok();
    return r;
}

/// Writes the first sector of the image.
Result<void> FloppyImage::save_boot_sector(const std::filesystem::path& file) const {
    return write_file(file, std::span<const u8>(image_.bytes()).first(512));
}

/// Reads the label as the FAT reader of core gives it.
std::string FloppyImage::label() const {
    fs::MemorySource source(image_.bytes(), 512);
    auto volume = fs::open_fat(source);
    return volume.ok() ? volume.value().info().label : std::string();
}

}  // namespace dc::dub
