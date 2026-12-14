// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/forensic_image.hpp>

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// Gives a text in lower case (ASCII only).
std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return out;
}

/// Gives the modification time of a file as POSIX seconds, or 0 when the system does not give it.
s64 posix_time_of(const std::filesystem::path& file) {
    std::error_code ec;
    const auto when = std::filesystem::last_write_time(file, ec);
    if (ec) {
        return 0;
    }
    // The clocks can have other start times: move the time across through the difference of the two clocks now.
    const auto system =
        std::chrono::system_clock::now() + std::chrono::duration_cast<std::chrono::system_clock::duration>(
                                               when - std::filesystem::file_time_type::clock::now());
    return std::chrono::duration_cast<std::chrono::seconds>(system.time_since_epoch()).count();
}

/// Gives the sources of one file or of a folder tree for write_logical().
Result<std::vector<fs::LogicalSource>> logical_input(const std::filesystem::path& source) {
    std::error_code ec;
    if (std::filesystem::is_directory(source, ec)) {
        return fs::logical_sources(source);
    }
    if (!std::filesystem::is_regular_file(source, ec)) {
        return fail(ErrorCode::not_found, path_to_utf8(source) + " is not a file or a folder");
    }
    fs::LogicalSource one;
    one.path = path_to_utf8(source.filename());
    one.file = source;
    one.written = posix_time_of(source);
    return std::vector<fs::LogicalSource>{std::move(one)};
}

}  // namespace

/// Gives the name of a format.
const char* to_string(ForensicFormat format) noexcept {
    switch (format) {
        case ForensicFormat::e01: return "E01";
        case ForensicFormat::ex01: return "Ex01";
        case ForensicFormat::l01: return "L01";
    }
    return "E01";
}

/// Compares the name with the three format names, case ignored.
std::optional<ForensicFormat> forensic_format_from_name(std::string_view name) noexcept {
    std::string low;
    try {
        low = lower(name);
    } catch (...) {
        return std::nullopt;
    }
    if (low == "e01") {
        return ForensicFormat::e01;
    }
    if (low == "ex01") {
        return ForensicFormat::ex01;
    }
    if (low == "l01") {
        return ForensicFormat::l01;
    }
    return std::nullopt;
}

/// Selects the format from the extension of the path.
std::optional<ForensicFormat> forensic_format_of(const std::filesystem::path& path) {
    auto ext = path_to_utf8(path.extension());
    if (ext.empty()) {
        return std::nullopt;
    }
    return forensic_format_from_name(std::string_view(ext).substr(1));
}

/// Reads the signature of the file.
bool is_forensic_image(const std::filesystem::path& file) {
    return fs::is_ewf_file(file);
}

/// Opens the source and writes it with the core writer of the format.
Result<ForensicMakeReport> make_forensic_image(const std::filesystem::path& source, const std::filesystem::path& output,
                                               const ForensicMakeOptions& options,
                                               const std::function<void(f64)>& progress,
                                               const std::atomic<bool>* cancel) {
    std::error_code ec;
    if (!std::filesystem::exists(source, ec)) {
        return fail(ErrorCode::not_found, path_to_utf8(source) + " does not exist");
    }
    ForensicMakeReport report;
    report.format = options.format;
    Result<fs::EwfWriteReport> written = fail(ErrorCode::internal, "No write");
    if (options.format == ForensicFormat::l01) {
        auto sources = logical_input(source);
        if (!sources.ok()) {
            return sources.error();
        }
        report.entries = sources.value().size();
        fs::LogicalWriteOptions lo;
        lo.compression = options.compression;
        lo.segment_bytes = options.segment_bytes;
        lo.info = options.info;
        written = fs::write_logical(output, sources.value(), lo, progress, cancel);
    } else {
        if (std::filesystem::is_directory(source, ec)) {
            return fail(ErrorCode::invalid_argument,
                        std::string(to_string(options.format)) + " needs a disc image; use L01 for a folder");
        }
        auto disc = fs::open_disc_image(source);
        if (!disc.ok()) {
            return disc.error();
        }
        fs::EwfWriteOptions wo;
        wo.version = options.format == ForensicFormat::ex01 ? 2 : 1;
        wo.compression = options.compression;
        wo.segment_bytes = options.segment_bytes;
        wo.info = options.info;
        written = fs::write_ewf(output, *disc.value(), wo, progress, cancel);
    }
    if (!written.ok()) {
        return written.error();
    }
    report.files = std::move(written.value().files);
    report.media_bytes = written.value().media_bytes;
    report.md5 = to_hex(written.value().md5);
    report.sha1 = to_hex(written.value().sha1);
    return report;
}

/// Opens the image, then runs the core check of sectors or of files.
Result<ForensicVerifyReport> verify_forensic_image(const std::filesystem::path& first,
                                                   const std::function<void(f64)>& progress,
                                                   const std::atomic<bool>* cancel) {
    ForensicVerifyReport report;
    fs::EwfVerifyReport media;
    auto image = fs::EwfImage::open(first);
    if (!image.ok()) {
        return image.error();
    }
    report.info = image.value()->info();
    if (report.info.logical) {
        image.value().reset();  // LogicalEvidence opens the image again with its entry list.
        auto evidence = fs::LogicalEvidence::open(first);
        if (!evidence.ok()) {
            return evidence.error();
        }
        auto checked = fs::verify_logical(*evidence.value(), progress, cancel);
        if (!checked.ok()) {
            return checked.error();
        }
        report.files = checked.value().files;
        report.files_checked = checked.value().checked;
        report.mismatch = std::move(checked.value().mismatch);
        report.failed = std::move(checked.value().failed);
        media = std::move(checked.value().media);
    } else {
        auto checked = fs::verify_ewf(*image.value(), progress, cancel);
        if (!checked.ok()) {
            return checked.error();
        }
        media = std::move(checked.value());
    }
    report.chunks = media.chunks;
    report.bad_chunks = media.bad_chunks.size();
    if (!media.bad_chunks.empty()) {
        report.first_bad_chunk = media.bad_chunks.front();
    }
    report.md5 = to_hex(media.md5);
    report.sha1 = to_hex(media.sha1);
    report.md5_match = media.md5_match;
    report.sha1_match = media.sha1_match;
    return report;
}

}  // namespace dc::dub
