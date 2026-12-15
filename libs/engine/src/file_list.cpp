// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/file_list.hpp>

#include <deckcast/base/path.hpp>

#include <cctype>
#include <cstdio>
#include <fstream>
#include <system_error>

namespace dc::dub {
namespace {

/// Gives the date as "YYYY-MM-DD HH:MM:SS", or an empty text when the date is not set.
std::string list_date(const fs::DateTime& d) {
    if (!d.valid()) {
        return {};
    }
    char text[32];
    std::snprintf(text, sizeof text, "%04d-%02d-%02d %02d:%02d:%02d", d.year, d.month, d.day, d.hour, d.minute,
                  d.second);
    return text;
}

/// Replaces the characters that have a meaning in HTML and XML (&, <, >, " and ') with their references.
std::string escape_markup(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out += c; break;
        }
    }
    return out;
}

/// Adds the entries of a folder, and of the folders below it when recursive is true, to the list.
Result<void> collect_folder(ImageBrowser& browser, const std::string& folder, bool recursive,
                            const std::atomic<bool>* cancel, std::vector<FileListEntry>& out) {
    if (cancel != nullptr && cancel->load()) {
        return fail(ErrorCode::conflict, "The list was stopped");
    }
    auto items = browser.list(folder);
    if (!items.ok()) {
        return items.error();
    }
    const std::string base = folder == "/" ? std::string() : folder;
    for (const auto& e : items.value()) {
        out.push_back({base + "/" + e.name, e.folder, e.folder ? 0 : e.size, e.modified});
        if (e.folder && recursive) {
            auto below = collect_folder(browser, base + "/" + e.name, true, cancel, out);
            if (!below.ok()) {
                return below;
            }
        }
    }
    return {};
}

}  // namespace

/// Compares the lowercase extension with the three kinds.
std::optional<FileListFormat> file_list_format(const std::filesystem::path& file) {
    std::string ext = path_to_utf8(file.extension());
    for (auto& c : ext) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (ext == ".txt") {
        return FileListFormat::text;
    }
    if (ext == ".htm" || ext == ".html") {
        return FileListFormat::html;
    }
    if (ext == ".xml") {
        return FileListFormat::xml;
    }
    return std::nullopt;
}

/// Starts with the folder itself when it is not the root, then lists what it holds.
Result<std::vector<FileListEntry>> collect_file_list(ImageBrowser& browser, std::string_view folder, bool recursive,
                                                     const std::atomic<bool>* cancel) {
    std::vector<FileListEntry> out;
    std::string start(folder.empty() ? std::string_view("/") : folder);
    while (start.size() > 1 && start.back() == '/') {
        start.pop_back();
    }
    auto done = collect_folder(browser, start, recursive, cancel, out);
    if (!done.ok()) {
        return done.error();
    }
    return out;
}

/// Writes the header, one line or element for each entry, and the totals.
std::string render_file_list(std::string_view title, const std::vector<FileListEntry>& entries, FileListFormat format) {
    u64 files = 0;
    u64 folders = 0;
    u64 bytes = 0;
    for (const auto& e : entries) {
        if (e.folder) {
            ++folders;
        } else {
            ++files;
            bytes += e.size;
        }
    }
    const std::string totals =
        std::to_string(files) + " files, " + std::to_string(folders) + " folders, " + std::to_string(bytes) + " bytes";
    std::string out;
    if (format == FileListFormat::text) {
        out += std::string(title) + "\n\n";
        for (const auto& e : entries) {
            char line[64];
            std::snprintf(line, sizeof line, "%-19s  %14s  ", list_date(e.modified).c_str(),
                          e.folder ? "<folder>" : std::to_string(e.size).c_str());
            out += line + e.path + (e.folder ? "/" : "") + "\n";
        }
        out += "\n" + totals + "\n";
    } else if (format == FileListFormat::html) {
        const auto t = escape_markup(title);
        out += "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<title>" + t +
               "</title>\n</head>\n<body>\n<h1>" + t +
               "</h1>\n<table>\n<thead><tr><th>Path</th><th>Size</th><th>Date</th></tr></thead>\n<tbody>\n";
        for (const auto& e : entries) {
            out += "<tr><td>" + escape_markup(e.path) + (e.folder ? "/" : "") + "</td><td>" +
                   (e.folder ? std::string() : std::to_string(e.size)) + "</td><td>" + list_date(e.modified) +
                   "</td></tr>\n";
        }
        out += "</tbody>\n</table>\n<p>" + totals + "</p>\n</body>\n</html>\n";
    } else {
        out += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<filelist title=\"" + escape_markup(title) + "\" files=\"" +
               std::to_string(files) + "\" folders=\"" + std::to_string(folders) + "\" bytes=\"" +
               std::to_string(bytes) + "\">\n";
        for (const auto& e : entries) {
            out += e.folder ? "  <folder path=\"" : "  <file path=\"";
            out += escape_markup(e.path) + "\"";
            if (!e.folder) {
                out += " size=\"" + std::to_string(e.size) + "\"";
            }
            if (e.modified.valid()) {
                auto date = list_date(e.modified);
                date[10] = 'T';
                out += " modified=\"" + date + "\"";
            }
            out += "/>\n";
        }
        out += "</filelist>\n";
    }
    return out;
}

/// Checks the extension and the file, collects the list, then writes it.
Result<std::vector<FileListEntry>> save_file_list(ImageBrowser& browser, std::string_view folder,
                                                  std::string_view title, const std::filesystem::path& file,
                                                  bool overwrite, const std::atomic<bool>* cancel) {
    const auto format = file_list_format(file);
    if (!format) {
        return fail(ErrorCode::invalid_argument,
                    "The list file needs the extension .txt, .htm, .html or .xml: " + path_to_utf8(file));
    }
    std::error_code ec;
    if (!overwrite && std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::conflict, path_to_utf8(file) + " is there already");
    }
    auto entries = collect_file_list(browser, folder, true, cancel);
    if (!entries.ok()) {
        return entries.error();
    }
    const auto text = render_file_list(title, entries.value(), *format);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    return entries;
}

}  // namespace dc::dub
