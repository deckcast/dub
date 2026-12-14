// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dub/image_browse.hpp>
#include <deckcast/dub/image_convert.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "test_dir.hpp"

namespace dc::dub {
namespace {

using test::read_file;
using test::TestDir;

/// Gives size bytes of a pattern that depends on seed.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 7 + seed + (i >> 11));
    }
    return out;
}

/// The files of the test volume: a long name in a folder, a file in a subfolder, and a file in the root.
struct TestFiles {
    std::vector<u8> report = pattern(70000, 1);
    std::vector<u8> photo = pattern(5000, 2);
    std::vector<u8> readme = pattern(10, 3);
};

/// Builds a volume of the test files into a sink.
fs::IsoBuildResult build_volume(fs::BlockSink& sink, const TestFiles& files, fs::IsoBuildOptions options) {
    fs::IsoBuilder builder;
    fs::DateTime date;
    date.year = 2026;
    date.month = 12;
    date.day = 14;
    EXPECT_TRUE(
        builder
            .add_file("/Documents/Quarterly report 2026.pdf", files.report.size(), date, fs::bytes_reader(files.report))
            .ok());
    EXPECT_TRUE(
        builder.add_file("/Documents/Photos/beach.jpg", files.photo.size(), date, fs::bytes_reader(files.photo)).ok());
    EXPECT_TRUE(builder.add_file("/README.TXT", files.readme.size(), date, fs::bytes_reader(files.readme)).ok());
    options.header.label = "BROWSE_TEST";
    auto built = builder.build(sink, options);
    EXPECT_TRUE(built.ok()) << built.error().message;
    return built.ok() ? built.value() : fs::IsoBuildResult{};
}

/// Writes the test volume as an ISO file.
void write_iso(const std::filesystem::path& file, const TestFiles& files, fs::IsoBuildOptions options = {}) {
    auto sink = fs::FileSink::create(file, 2048);
    ASSERT_TRUE(sink.ok());
    build_volume(*sink.value(), files, options);
}

/// Lists a Joliet ISO file, reads a file, and gives the volume facts.
TEST(ImageBrowser, ListsAJolietIsoFile) {
    TestDir dir;
    TestFiles files;
    write_iso(dir.path() / "in.iso", files);
    auto browser = open_image_browser(dir.path() / "in.iso");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::joliet);
    EXPECT_EQ(b.info().format, fs::ImageFormat::iso);
    EXPECT_EQ(b.info().label, "BROWSE_TEST");
    EXPECT_EQ(b.info().session, 1);

    auto root = b.list("/");
    ASSERT_TRUE(root.ok()) << root.error().message;
    ASSERT_EQ(root.value().size(), 2U);
    EXPECT_EQ(root.value()[0].name, "Documents");  // Folders first.
    EXPECT_TRUE(root.value()[0].folder);
    EXPECT_EQ(root.value()[1].name, "README.TXT");
    EXPECT_EQ(root.value()[1].size, 10U);

    auto docs = b.list("/Documents");
    ASSERT_TRUE(docs.ok());
    ASSERT_EQ(docs.value().size(), 2U);
    EXPECT_EQ(docs.value()[0].name, "Photos");
    EXPECT_EQ(docs.value()[1].name, "Quarterly report 2026.pdf");
    EXPECT_EQ(docs.value()[1].modified.year, 2026);

    std::vector<u8> head(100);
    auto n = b.read("/Documents/Quarterly report 2026.pdf", 1000, head);
    ASSERT_TRUE(n.ok());
    EXPECT_EQ(n.value(), 100U);
    EXPECT_TRUE(std::equal(head.begin(), head.end(), files.report.begin() + 1000));

    EXPECT_EQ(b.list("/Nothing").error().code, ErrorCode::not_found);
    EXPECT_EQ(b.list("/README.TXT").error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(b.stat("/Documents/Photos/beach.jpg").ok());
}

/// Extracts the root folder and one folder; the files are the same as the source.
TEST(ImageBrowser, ExtractsFilesAndFolders) {
    TestDir dir;
    TestFiles files;
    write_iso(dir.path() / "in.iso", files);
    auto browser = open_image_browser(dir.path() / "in.iso");
    ASSERT_TRUE(browser.ok());

    u64 last_done = 0;
    u64 last_total = 0;
    auto all = browser.value()->extract("/", dir.path() / "all", [&](u64 done, u64 total, const std::string&) {
        EXPECT_GE(done, last_done);
        last_done = done;
        last_total = total;
    });
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(all.value().files, 3U);
    EXPECT_EQ(all.value().bytes, 75010U);
    EXPECT_TRUE(all.value().failed.empty());
    EXPECT_EQ(last_done, 75010U);
    EXPECT_EQ(last_total, 75010U);
    EXPECT_EQ(read_file(dir.path() / "all" / "Documents" / "Quarterly report 2026.pdf"), files.report);
    EXPECT_EQ(read_file(dir.path() / "all" / "Documents" / "Photos" / "beach.jpg"), files.photo);
    EXPECT_EQ(read_file(dir.path() / "all" / "README.TXT"), files.readme);

    auto one = browser.value()->extract("/Documents/Photos", dir.path() / "one");
    ASSERT_TRUE(one.ok());
    EXPECT_EQ(one.value().files, 1U);
    EXPECT_EQ(read_file(dir.path() / "one" / "Photos" / "beach.jpg"), files.photo);

    auto file = browser.value()->extract("/README.TXT", dir.path() / "file");
    ASSERT_TRUE(file.ok());
    EXPECT_EQ(read_file(dir.path() / "file" / "README.TXT"), files.readme);

    std::atomic<bool> cancel{true};
    EXPECT_EQ(browser.value()->extract("/", dir.path() / "cancelled", {}, &cancel).error().code, ErrorCode::conflict);
}

/// A bridge volume opens as UDF, or as ISO 9660 when the options ask for it.
TEST(ImageBrowser, OpensUdfOrIsoOfABridgeVolume) {
    TestDir dir;
    TestFiles files;
    fs::IsoBuildOptions options;
    options.udf = fs::UdfRevision::r2_01;
    write_iso(dir.path() / "bridge.iso", files, options);

    auto udf = open_image_browser(dir.path() / "bridge.iso");
    ASSERT_TRUE(udf.ok()) << udf.error().message;
    EXPECT_EQ(udf.value()->info().file_system, BrowseFileSystem::udf);
    EXPECT_TRUE(udf.value()->info().has_iso);
    EXPECT_TRUE(udf.value()->info().has_udf);
    auto docs = udf.value()->list("/Documents");
    ASSERT_TRUE(docs.ok()) << docs.error().message;
    ASSERT_EQ(docs.value().size(), 2U);
    EXPECT_EQ(docs.value()[1].name, "Quarterly report 2026.pdf");
    ASSERT_TRUE(udf.value()->extract("/Documents/Quarterly report 2026.pdf", dir.path() / "u").ok());
    EXPECT_EQ(read_file(dir.path() / "u" / "Quarterly report 2026.pdf"), files.report);

    BrowseOptions prefer_iso;
    prefer_iso.prefer_iso = true;
    auto iso = open_image_browser(dir.path() / "bridge.iso", prefer_iso);
    ASSERT_TRUE(iso.ok());
    EXPECT_EQ(iso.value()->info().file_system, BrowseFileSystem::joliet);
}

/// A BIN/CUE copy of the volume (raw 2352-byte sectors) gives the same files.
TEST(ImageBrowser, ReadsRawSectorImages) {
    TestDir dir;
    TestFiles files;
    write_iso(dir.path() / "in.iso", files);
    ImageConvertSettings settings;
    settings.input = dir.path() / "in.iso";
    settings.output = dir.path() / "copy.cue";
    settings.format = ImageOutput::bin_cue;
    ASSERT_TRUE(convert_image(settings).ok());
    auto browser = open_image_browser(dir.path() / "copy.cue");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().format, fs::ImageFormat::cue);
    ASSERT_TRUE(browser.value()->extract("/", dir.path() / "out").ok());
    EXPECT_EQ(read_file(dir.path() / "out" / "Documents" / "Quarterly report 2026.pdf"), files.report);
}

/// An enhanced CD (audio in session 1, data in session 2) opens the volume of session 2, whose extents are absolute.
TEST(ImageBrowser, OpensTheDataSessionOfAnEnhancedCd) {
    TestDir dir;
    TestFiles files;
    // 400 sectors of audio, then the data session at 400 + 11400 (the lead-out, lead-in and pregap).
    constexpr u32 kAudio = 400;
    constexpr u32 kDataStart = kAudio + 11400;
    {
        std::ofstream audio(dir.path() / "audio.bin", std::ios::binary);
        const auto samples = pattern(usize{kAudio} * fs::kRawSectorBytes, 9);
        audio.write(reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(samples.size()));
    }
    fs::MemorySink sink(2048);
    fs::IsoBuildOptions options;
    options.session_start = kDataStart;
    build_volume(sink, files, options);
    const auto& user = sink.bytes();
    {
        std::ofstream data(dir.path() / "second.bin", std::ios::binary);
        std::array<u8, fs::kRawSectorBytes> raw{};
        for (usize i = 0; i * 2048 < user.size(); ++i) {
            fs::encode_mode1_sector(static_cast<u32>(kDataStart + i),
                                    std::span<const u8, fs::kUserSectorBytes>(user.data() + i * 2048, 2048), raw);
            data.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
        }
    }
    {
        std::ofstream cue(dir.path() / "enhanced.cue");
        cue << "REM SESSION 01\nFILE \"audio.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
               "REM SESSION 02\nFILE \"second.bin\" BINARY\n  TRACK 02 MODE1/2352\n    INDEX 01 00:00:00\n";
    }
    auto browser = open_image_browser(dir.path() / "enhanced.cue");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().session, 2);
    EXPECT_EQ(browser.value()->info().sessions, 2);
    EXPECT_EQ(browser.value()->info().track, 2);
    ASSERT_TRUE(browser.value()->extract("/Documents/Photos/beach.jpg", dir.path() / "out").ok());
    EXPECT_EQ(read_file(dir.path() / "out" / "beach.jpg"), files.photo);

    BrowseOptions first;
    first.session = 1;
    EXPECT_EQ(open_image_browser(dir.path() / "enhanced.cue", first).error().code, ErrorCode::not_found);
}

/// Names that could leave the destination folder become safe names.
TEST(ImageBrowser, MakesSafeFileNames) {
    EXPECT_EQ(safe_file_name(".."), "_");
    EXPECT_EQ(safe_file_name("."), "_");
    EXPECT_EQ(safe_file_name(""), "_");
    EXPECT_EQ(safe_file_name("../etc/passwd"), ".._etc_passwd");
    EXPECT_EQ(safe_file_name("C:\\a"), "C__a");
    EXPECT_EQ(safe_file_name("photo 1.jpg"), "photo 1.jpg");
    EXPECT_EQ(safe_file_name("caf\xC3\xA9"), "caf\xC3\xA9");
}

/// An image without a data track and a file that is not an image fail.
TEST(ImageBrowser, RefusesImagesWithoutAFileSystem) {
    TestDir dir;
    {
        std::ofstream audio(dir.path() / "audio.bin", std::ios::binary);
        const std::vector<char> zeros(fs::kRawSectorBytes * 300, 0);
        audio.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
        std::ofstream cue(dir.path() / "audio.cue");
        cue << "FILE \"audio.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n";
    }
    EXPECT_EQ(open_image_browser(dir.path() / "audio.cue").error().code, ErrorCode::not_found);
    {
        std::ofstream blank(dir.path() / "blank.iso", std::ios::binary);
        const std::vector<char> zeros(2048 * 40, 0);
        blank.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    }
    EXPECT_EQ(open_image_browser(dir.path() / "blank.iso").error().code, ErrorCode::unsupported);
}

}  // namespace
}  // namespace dc::dub
