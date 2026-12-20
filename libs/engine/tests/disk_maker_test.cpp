// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dub/disk_maker.hpp>
#include <deckcast/fs/adfs.hpp>
#include <deckcast/fs/amiga.hpp>
#include <deckcast/fs/apple2.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cpm.hpp>
#include <deckcast/fs/d64.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Writes bytes to a file of the computer.
void write_bytes(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Gives bytes of a pattern.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 7 + seed);
    }
    return out;
}

/// An image that a test opened with the core reader of its computer.
struct Opened {
    std::unique_ptr<fs::MemorySource> source;  ///< The bytes of the image.
    std::unique_ptr<fs::Volume> volume;        ///< The volume, or nullptr when the reader failed.
};

/// Opens an image with the core reader of a computer.
Opened open_image(std::string_view system, std::vector<u8> bytes) {
    Opened o;
    o.source = std::make_unique<fs::MemorySource>(std::move(bytes), 1);
    auto& s = *o.source;
    if (system == "amiga") {
        if (auto v = fs::open_amiga(s); v.ok()) {
            o.volume = std::make_unique<fs::AmigaVolume>(std::move(v).value());
        }
    } else if (system == "acorn") {
        if (auto v = fs::open_adfs(s); v.ok()) {
            o.volume = std::make_unique<fs::AdfsVolume>(std::move(v).value());
        }
    } else if (system == "c64") {
        if (auto v = fs::open_d64(s); v.ok()) {
            o.volume = std::make_unique<fs::D64Volume>(std::move(v).value());
        }
    } else if (system == "apple2") {
        if (auto v = fs::open_apple2(s); v.ok()) {
            o.volume = std::make_unique<fs::Apple2Volume>(std::move(v).value());
        }
    } else if (system == "cpm") {
        if (auto f = fs::detect_cpm_format(s); f.ok()) {
            if (auto v = fs::open_cpm(s, *f.value()); v.ok()) {
                o.volume = std::make_unique<fs::CpmVolume>(std::move(v).value());
            }
        }
    }
    return o;
}

/// Reads a whole file of a volume, or gives an empty list when the path is not there.
std::vector<u8> read_all(fs::Volume& v, std::string_view path) {
    auto e = v.find(path);
    if (!e.ok()) {
        ADD_FAILURE() << "No " << path;
        return {};
    }
    std::vector<u8> out(static_cast<usize>(e.value().size));
    EXPECT_TRUE(v.read(e.value(), 0, out).ok());
    return out;
}

/// Lists the five computers and finds them and their formats without case.
TEST(DiskMaker, ListsTheComputers) {
    ASSERT_EQ(disk_makers().size(), 5U);
    for (const auto* m : disk_makers()) {
        EXPECT_EQ(find_disk_maker(m->system()), m);
        EXPECT_FALSE(m->formats().empty());
        EXPECT_FALSE(m->file_notes().empty());
    }
    ASSERT_NE(find_disk_maker("AMIGA"), nullptr);
    EXPECT_EQ(find_disk_maker("AMIGA")->find_format("880K-OFS")->extension, ".adf");
    EXPECT_EQ(find_disk_maker("bbc"), nullptr);
}

/// Makes an image of each format of each computer from files of the computer, and reads the files back with the core
/// readers.
TEST(DiskMaker, MakesEachFormat) {
    test::TestDir dir;
    const auto hello = pattern(3000, 1);
    const auto inner = pattern(200, 2);
    write_bytes(dir.path() / "HELLO", hello);
    std::filesystem::create_directories(dir.path() / "DIR");
    write_bytes(dir.path() / "DIR" / "INNER", inner);
    for (const auto* m : disk_makers()) {
        for (const auto& format : m->formats()) {
            const bool folders = m->folders() && format.name != "dos33";
            std::vector<std::filesystem::path> sources{dir.path() / "HELLO"};
            if (folders) {
                sources.push_back(dir.path() / "DIR");
            }
            auto files = gather_disk_files(sources, folders);
            ASSERT_TRUE(files.ok()) << files.error().message;
            DiskMakeRequest request;
            request.format = std::string(format.name);
            request.files = files.value();
            auto made = m->make(request);
            ASSERT_TRUE(made.ok()) << format.name << ": " << made.error().message;
            auto opened = open_image(m->system(), made.value());
            ASSERT_NE(opened.volume, nullptr) << format.name;
            auto& v = *opened.volume;
            std::vector<u8> got;
            if (m->system() == "c64") {
                got = read_all(v, "/HELLO.prg");
            } else if (format.name == "dos33") {
                got = read_all(v, "/HELLO");
                ASSERT_EQ(got.size(), hello.size() + 4);  // The address and the length.
                got.erase(got.begin(), got.begin() + 4);
            } else {
                got = read_all(v, "/HELLO");
            }
            if (m->system() == "cpm") {
                ASSERT_EQ(got.size(), 3072U);  // 24 records.
                got.resize(hello.size());
            }
            EXPECT_EQ(got, hello) << format.name;
            if (folders) {
                EXPECT_EQ(read_all(v, "/DIR/INNER"), inner) << format.name;
            }
        }
    }
}

/// Gives the types from the names: the RISC OS ,xxx suffix, the D64 extensions and the label with an ID, and the
/// Apple II extensions.
TEST(DiskMaker, GivesTypesFromNames) {
    DiskMakeRequest acorn;
    acorn.files = {{"Game,ff8", false, pattern(100, 3)}, {"Notes", false, pattern(10, 4)}};
    auto a = find_disk_maker("acorn")->make(acorn);
    ASSERT_TRUE(a.ok()) << a.error().message;
    fs::MemorySource as(a.value(), 1);
    auto av = fs::open_adfs(as);
    ASSERT_TRUE(av.ok());
    EXPECT_EQ(av.value().file_info(av.value().find("Game").value()).value().file_type, 0xFF8U);
    EXPECT_EQ(av.value().file_info(av.value().find("Notes").value()).value().file_type, 0xFFDU);

    DiskMakeRequest c64;
    c64.label = "games,g1";
    c64.files = {{"LOG.seq", false, pattern(30, 5)}, {"README.TXT", false, pattern(5, 6)}};
    auto c = find_disk_maker("c64")->make(c64);
    ASSERT_TRUE(c.ok()) << c.error().message;
    fs::MemorySource cs(c.value(), 1);
    auto cv = fs::open_d64(cs);
    ASSERT_TRUE(cv.ok());
    EXPECT_EQ(cv.value().info().label, "GAMES");
    EXPECT_EQ(cv.value().info().id, "G1");
    EXPECT_EQ(cv.value().file_info(cv.value().find("/LOG.seq").value()).value().type, 0x81);
    EXPECT_TRUE(cv.value().find("/README.TXT.prg").ok());

    DiskMakeRequest apple;
    apple.format = "dos33";
    apple.files = {{"hello.bas", false, pattern(50, 7)}, {"notes.txt", false, {'H', 'I', '\r'}}};
    auto p = find_disk_maker("apple2")->make(apple);
    ASSERT_TRUE(p.ok()) << p.error().message;
    fs::MemorySource ps(p.value(), 1);
    auto pv = fs::open_apple2(ps);
    ASSERT_TRUE(pv.ok());
    const auto bas = pv.value().find("HELLO.BAS").value();
    EXPECT_EQ(pv.value().file_info(bas).value().type_name, "A");
    EXPECT_EQ(bas.size, 52U);
    EXPECT_EQ(pv.value().file_info(pv.value().find("NOTES.TXT").value()).value().type_name, "T");

    apple.format = "prodos-140k";
    apple.label = "work";
    auto q = find_disk_maker("apple2")->make(apple);
    ASSERT_TRUE(q.ok()) << q.error().message;
    fs::MemorySource qs(q.value(), 1);
    auto qv = fs::open_apple2(qs);
    ASSERT_TRUE(qv.ok());
    EXPECT_EQ(qv.value().info().label, "WORK");
    EXPECT_EQ(qv.value().file_info(qv.value().find("HELLO.BAS").value()).value().type_name, "BAS");
}

/// Refuses an unknown format, folders on a computer without folders, a folder in a folder for a flat disk, and an
/// image file that is there already.
TEST(DiskMaker, Refuses) {
    DiskMakeRequest request;
    request.format = "1541";
    EXPECT_EQ(find_disk_maker("c64")->make(request).error().code, ErrorCode::not_found);
    request.format.clear();
    request.files = {{"DIR", true, {}}};
    EXPECT_EQ(find_disk_maker("cpm")->make(request).error().code, ErrorCode::invalid_argument);
    request.files = {{"DIR/FILE", false, {}}};
    EXPECT_EQ(find_disk_maker("c64")->make(request).error().code, ErrorCode::invalid_argument);

    test::TestDir dir;
    std::filesystem::create_directories(dir.path() / "TOP" / "SUB");
    write_bytes(dir.path() / "TOP" / "A", {1});
    const std::vector<std::filesystem::path> top{dir.path() / "TOP"};
    EXPECT_EQ(gather_disk_files(top, false).error().code, ErrorCode::invalid_argument);
    auto nested = gather_disk_files(top, true);
    ASSERT_TRUE(nested.ok());
    ASSERT_EQ(nested.value().size(), 3U);
    EXPECT_EQ(nested.value()[0].path, "TOP");
    EXPECT_EQ(nested.value()[1].path, "TOP/A");
    EXPECT_EQ(nested.value()[2].path, "TOP/SUB");

    const auto out = dir.path() / "disk.adf";
    request.files.clear();
    ASSERT_TRUE(make_disk_image_file(*find_disk_maker("amiga"), request, out, false).ok());
    EXPECT_EQ(std::filesystem::file_size(out), fs::kAdfDoubleDensityBytes);
    EXPECT_EQ(make_disk_image_file(*find_disk_maker("amiga"), request, out, false).error().code, ErrorCode::conflict);
    EXPECT_TRUE(make_disk_image_file(*find_disk_maker("amiga"), request, out, true).ok());
}

}  // namespace
}  // namespace dc::dub
