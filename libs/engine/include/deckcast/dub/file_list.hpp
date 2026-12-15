// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Lists of the files of an image as text, HTML or XML (milestone 5, step 7). The extension of the output file
/// selects the kind: ".txt" gives text, ".htm" or ".html" gives HTML, and ".xml" gives XML. The list holds each
/// folder and file below a folder of the image, with its path, its size and its date.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/image_browse.hpp>

#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The kinds of a file list.
enum class FileListFormat {
    text,  ///< Plain text with columns.
    html,  ///< An HTML page with a table.
    xml,   ///< An XML document with one element for each folder and file.
};

/// Gives the kind of a file list from the extension of its file (case is not counted), or nothing for another
/// extension.
[[nodiscard]] std::optional<FileListFormat> file_list_format(const std::filesystem::path& file);

/// One folder or file of a file list.
struct FileListEntry {
    std::string path;       ///< The full path in the image, for example "/DOCS/README.TXT".
    bool folder{false};     ///< True for a folder.
    u64 size{0};            ///< The size in bytes of a file.
    fs::DateTime modified;  ///< The modification date, when the file system has it.
};

/// Lists a folder of the image and, when recursive is true, all folders below it. Each folder comes before the
/// entries in it, in the order of ImageBrowser::list(). A cancel stops it with ErrorCode::conflict.
[[nodiscard]] Result<std::vector<FileListEntry>> collect_file_list(ImageBrowser& browser, std::string_view folder,
                                                                   bool recursive = true,
                                                                   const std::atomic<bool>* cancel = nullptr);

/// Makes the text of a file list. The title is the first line of the text, the title of the page, or an attribute
/// of the XML root element. The list ends with the number of files and folders and the bytes of all files.
[[nodiscard]] std::string render_file_list(std::string_view title, const std::vector<FileListEntry>& entries,
                                           FileListFormat format);

/// Lists the folder of the image (collect_file_list()) and writes the list to the file, in the kind of its
/// extension. It fails with invalid_argument for another extension, with conflict when the file is there and
/// overwrite is false, and with io when the file cannot be written.
[[nodiscard]] Result<std::vector<FileListEntry>> save_file_list(ImageBrowser& browser, std::string_view folder,
                                                                std::string_view title,
                                                                const std::filesystem::path& file,
                                                                bool overwrite = false,
                                                                const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
