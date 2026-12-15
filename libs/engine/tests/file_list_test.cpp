// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dub/file_list.hpp>
#include <deckcast/dub/image_browse.hpp>
#include <deckcast/fs/fat_image.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Writes a 1.44 MB floppy image with a folder, a file in it and a file whose name has the characters & and ', and
/// opens it in a browser.
std::unique_ptr<ImageBrowser> make_floppy(const std::filesystem::path& file) {
    auto bytes = fs::make_floppy_image(*fs::find_floppy_format("1.44 MB"), {"LISTS"});
    EXPECT_TRUE(bytes.ok());
    auto image = fs::FatImage::open(std::move(bytes).value());
    EXPECT_TRUE(image.ok());
    fs::DateTime date;
    date.year = 2026;
    date.month = 12;
    date.day = 15;
    date.hour = 6;
    date.minute = 30;
    date.second = 10;
    const std::vector<u8> readme(100, 'a');
    const std::vector<u8> notes(2048, 'b');
    EXPECT_TRUE(image.value().make_folder("/DOCS", date).ok());
    EXPECT_TRUE(image.value().add_file("/DOCS/README.TXT", readme, date).ok());
    EXPECT_TRUE(image.value().add_file("/A&B'C.TXT", notes, date).ok());
    const auto out = image.value().take();
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    auto browser = open_image_browser(file);
    EXPECT_TRUE(browser.ok()) << (browser.ok() ? "" : browser.error().message);
    return browser.ok() ? std::move(browser).value() : nullptr;
}

/// Reads a whole file as text.
std::string read_text(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Picks the kind from the extension, without the case of the letters.
TEST(FileList, PicksTheFormatFromTheExtension) {
    EXPECT_EQ(file_list_format("a.txt"), FileListFormat::text);
    EXPECT_EQ(file_list_format("a.HTM"), FileListFormat::html);
    EXPECT_EQ(file_list_format("a.html"), FileListFormat::html);
    EXPECT_EQ(file_list_format("a.Xml"), FileListFormat::xml);
    EXPECT_FALSE(file_list_format("a.csv").has_value());
    EXPECT_FALSE(file_list_format("a").has_value());
}

/// Collects the folders and files, recursively or not, and from a folder below the root.
TEST(FileList, CollectsTheEntries) {
    test::TestDir dir;
    auto browser = make_floppy(dir.path() / "lists.ima");
    ASSERT_NE(browser, nullptr);
    auto all = collect_file_list(*browser, "/");
    ASSERT_TRUE(all.ok()) << all.error().message;
    std::vector<std::string> paths;
    for (const auto& e : all.value()) {
        paths.push_back(e.path);
    }
    EXPECT_EQ(paths, (std::vector<std::string>{"/DOCS", "/DOCS/README.TXT", "/A&B'C.TXT"}));
    EXPECT_TRUE(all.value()[0].folder);
    EXPECT_EQ(all.value()[1].size, 100u);
    auto top = collect_file_list(*browser, "/", false);
    ASSERT_TRUE(top.ok());
    EXPECT_EQ(top.value().size(), 2u);
    auto docs = collect_file_list(*browser, "/DOCS/");
    ASSERT_TRUE(docs.ok());
    ASSERT_EQ(docs.value().size(), 1u);
    EXPECT_EQ(docs.value()[0].path, "/DOCS/README.TXT");
    std::atomic<bool> cancel{true};
    auto stopped = collect_file_list(*browser, "/", true, &cancel);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
}

/// Writes the three kinds, escapes the markup characters, and refuses another extension and a file that is there.
TEST(FileList, SavesTextHtmlAndXml) {
    test::TestDir dir;
    auto browser = make_floppy(dir.path() / "lists.ima");
    ASSERT_NE(browser, nullptr);

    ASSERT_TRUE(save_file_list(*browser, "/", "lists.ima", dir.path() / "list.txt").ok());
    const auto text = read_text(dir.path() / "list.txt");
    EXPECT_EQ(text.substr(0, 11), "lists.ima\n\n");
    EXPECT_NE(text.find("2026-12-15 06:30:10        <folder>  /DOCS/\n"), std::string::npos) << text;
    EXPECT_NE(text.find("2026-12-15 06:30:10             100  /DOCS/README.TXT\n"), std::string::npos) << text;
    EXPECT_NE(text.find("\n2 files, 1 folders, 2148 bytes\n"), std::string::npos);

    ASSERT_TRUE(save_file_list(*browser, "/", "A & B", dir.path() / "list.html").ok());
    const auto html = read_text(dir.path() / "list.html");
    EXPECT_EQ(html.substr(0, 15), "<!DOCTYPE html>");
    EXPECT_NE(html.find("<title>A &amp; B</title>"), std::string::npos);
    EXPECT_NE(html.find("<tr><td>/A&amp;B&apos;C.TXT</td><td>2048</td><td>2026-12-15 06:30:10</td></tr>"),
              std::string::npos)
        << html;

    ASSERT_TRUE(save_file_list(*browser, "/", "lists", dir.path() / "list.xml").ok());
    const auto xml = read_text(dir.path() / "list.xml");
    EXPECT_NE(xml.find("<filelist title=\"lists\" files=\"2\" folders=\"1\" bytes=\"2148\">"), std::string::npos);
    EXPECT_NE(xml.find("  <folder path=\"/DOCS\" modified=\"2026-12-15T06:30:10\"/>"), std::string::npos) << xml;
    EXPECT_NE(xml.find("  <file path=\"/A&amp;B&apos;C.TXT\" size=\"2048\" modified=\"2026-12-15T06:30:10\"/>"),
              std::string::npos);

    auto bad = save_file_list(*browser, "/", "x", dir.path() / "list.csv");
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::invalid_argument);
    auto there = save_file_list(*browser, "/", "x", dir.path() / "list.txt");
    ASSERT_FALSE(there.ok());
    EXPECT_EQ(there.error().code, ErrorCode::conflict);
    EXPECT_TRUE(save_file_list(*browser, "/", "x", dir.path() / "list.txt", true).ok());
}

}  // namespace
}  // namespace dc::dub
