// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

#include "forensic_page.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

namespace dc::dub::app {
namespace {

/// A queue of posted functions that the test runs on its own thread, as the event loop does.
class PostQueue {
public:
    /// Gives the post function of the queue.
    Poster poster() {
        return [this](std::function<void()> fn) {
            const std::lock_guard lock(mutex_);
            queue_.push_back(std::move(fn));
        };
    }

    /// Runs the posted functions until the queue is empty.
    void drain() {
        for (;;) {
            std::function<void()> fn;
            {
                const std::lock_guard lock(mutex_);
                if (queue_.empty()) {
                    return;
                }
                fn = std::move(queue_.front());
                queue_.pop_front();
            }
            fn();
        }
    }

private:
    std::mutex mutex_;
    std::deque<std::function<void()>> queue_;
};

/// Writes an ISO file with one file of 100 kB.
void make_iso(const std::filesystem::path& file) {
    std::vector<u8> data(100000);
    for (usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(i * 7U + (i >> 9U));
    }
    fs::IsoBuilder builder;
    fs::DateTime date;
    date.year = 2026;
    date.month = 12;
    date.day = 14;
    ASSERT_TRUE(builder.add_file("/DATA.BIN", data.size(), date, fs::bytes_reader(data)).ok());
    fs::IsoBuildOptions options;
    options.header.label = "EVIDENCE";
    auto sink = fs::FileSink::create(file, 2048);
    ASSERT_TRUE(sink.ok());
    ASSERT_TRUE(builder.build(*sink.value(), options).ok());
}

/// Writes text to a file and makes its folder.
void write_text(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;

    /// Waits for the job of the page.
    void finish(ForensicPage& page) {
        page.wait_for_worker();
        posts.drain();
    }
};

/// Gives the value of a fact in the table, or an empty text.
std::string fact(const ForensicPage& page, const std::string& name) {
    const auto& model = page.facts_model();
    for (usize r = 0; r < model.row_count(); ++r) {
        if (model.cell(r, 0) == name) {
            return std::string(model.cell(r, 1));
        }
    }
    return {};
}

/// Makes an E01 image of an ISO file with the case facts, then verifies it.
TEST(ForensicPage, MakesAndVerifiesAnE01Image) {
    Fixture f;
    ForensicPage page(f.root, f.shell, f.posts.poster());
    EXPECT_FALSE(page.can_make());
    EXPECT_FALSE(page.can_verify());
    make_iso(f.dir.path() / "disc.iso");

    page.set_source(f.dir.path() / "disc.iso");
    EXPECT_EQ(page.format(), ForensicFormat::e01);
    EXPECT_EQ(page.output(), f.dir.path() / "disc.E01");
    page.set_format(ForensicFormat::ex01);
    EXPECT_EQ(page.output(), f.dir.path() / "disc.Ex01");
    page.set_format(ForensicFormat::e01);
    page.set_compression(fs::EwfCompression::best);
    EXPECT_EQ(page.compression(), fs::EwfCompression::best);
    fs::EwfCase info;
    info.case_number = "2026-12";
    info.examiner = "Dub test";
    info.notes = "From the window";
    page.set_case(info);
    EXPECT_EQ(page.case_facts().examiner, "Dub test");
    ASSERT_TRUE(page.can_make());

    page.start_make();
    f.finish(page);
    ASSERT_TRUE(page.last_make().has_value()) << page.notice_text();
    EXPECT_EQ(page.state(), ForensicPage::State::idle);
    ASSERT_EQ(page.last_make()->files.size(), 1U);
    EXPECT_EQ(page.last_make()->files.front(), f.dir.path() / "disc.E01");
    EXPECT_EQ(fact(page, "MD5"), page.last_make()->md5);
    EXPECT_NE(page.notice_text().find("E01 image written"), std::string::npos) << page.notice_text();

    // The new image is in the verify field.
    ASSERT_TRUE(page.can_verify());
    page.start_verify();
    f.finish(page);
    ASSERT_TRUE(page.last_verify().has_value()) << page.notice_text();
    EXPECT_TRUE(page.last_verify()->ok());
    EXPECT_EQ(fact(page, "Format"), "E01");
    EXPECT_EQ(fact(page, "Case number"), "2026-12");
    EXPECT_EQ(fact(page, "Examiner"), "Dub test");
    EXPECT_NE(fact(page, "MD5").find("matches"), std::string::npos) << fact(page, "MD5");
    EXPECT_NE(page.notice_text().find("Verified"), std::string::npos) << page.notice_text();
}

/// A folder selects L01; the verify finds a changed byte in the image.
TEST(ForensicPage, MakesAnL01AndFindsADamagedImage) {
    Fixture f;
    ForensicPage page(f.root, f.shell, f.posts.poster());
    write_text(f.dir.path() / "case.2026" / "notes.txt", std::string(5000, 'n'));
    write_text(f.dir.path() / "case.2026" / "sub" / "a.txt", "evidence");
    page.set_source(f.dir.path() / "case.2026");
    EXPECT_EQ(page.format(), ForensicFormat::l01);
    EXPECT_EQ(page.output(), f.dir.path() / "case.2026.L01");
    page.set_compression(fs::EwfCompression::none);
    page.start_make();
    f.finish(page);
    ASSERT_TRUE(page.last_make().has_value()) << page.notice_text();
    EXPECT_EQ(fact(page, "Files and folders"), std::to_string(page.last_make()->entries));
    const auto image = page.last_make()->files.front();

    // Change one byte of the stored file data ("nnnn..." without compression).
    std::string bytes;
    {
        std::ifstream in(image, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    const auto at = bytes.find(std::string(64, 'n'));
    ASSERT_NE(at, std::string::npos);
    bytes[at + 10] = 'X';
    {
        std::ofstream out(image, std::ios::binary | std::ios::trunc);
        out << bytes;
    }
    page.set_verify_image(image);
    page.start_verify();
    f.finish(page);
    ASSERT_TRUE(page.last_verify().has_value()) << page.notice_text();
    EXPECT_FALSE(page.last_verify()->ok());
    EXPECT_NE(page.notice_text().find("Not verified"), std::string::npos) << page.notice_text();
}

/// A missing source gives an error notice, and the page stays idle.
TEST(ForensicPage, ShowsAnErrorForAMissingSource) {
    Fixture f;
    ForensicPage page(f.root, f.shell, f.posts.poster());
    page.set_source(f.dir.path() / "missing.iso");
    page.start_make();
    f.finish(page);
    EXPECT_FALSE(page.last_make().has_value());
    EXPECT_EQ(page.state(), ForensicPage::State::idle);
    EXPECT_NE(page.notice_text().find("was not written"), std::string::npos) << page.notice_text();
}

}  // namespace
}  // namespace dc::dub::app
