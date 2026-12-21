// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

#include "scratch_dir.hpp"

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace dc::dub::test {

/// A new empty folder for one test, named after the running test. The folder and its files are removed at the end.
class TestDir : public ScratchDir {
public:
    /// Makes the folder in the temporary folder, named after the running test.
    TestDir() : ScratchDir(test_name()) {}

private:
    /// Gives the name of the folder: "dub_test_", the test suite and the test.
    static std::string test_name() {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        return "dub_test_" + std::string(info->test_suite_name()) + "_" + info->name();
    }
};

/// Reads all bytes of a file.
inline std::vector<u8> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Writes bytes to a file, and makes its folders first.
inline void write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Writes text to a file, and makes its folders first.
inline void write_text(const std::filesystem::path& file, std::string_view text) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

/// Writes a 24-bit BMP file of one colour.
inline void write_bmp(const std::filesystem::path& file, u32 width, u32 height, u8 r, u8 g, u8 b) {
    const u32 row = (width * 3 + 3) & ~3U;
    const u32 size = 54 + row * height;
    std::vector<u8> bytes(size, 0);
    /// Stores a little-endian value of n bytes.
    auto put = [&bytes](usize at, u32 value, int n) {
        for (int i = 0; i < n; ++i) {
            bytes[at + static_cast<usize>(i)] = static_cast<u8>(value >> (8 * i));
        }
    };
    bytes[0] = 'B';
    bytes[1] = 'M';
    put(2, size, 4);
    put(10, 54, 4);
    put(14, 40, 4);
    put(18, width, 4);
    put(22, height, 4);
    put(26, 1, 2);
    put(28, 24, 2);
    put(34, row * height, 4);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u8* p = &bytes[54 + static_cast<usize>(y) * row + x * 3];
            p[0] = b;
            p[1] = g;
            p[2] = r;
        }
    }
    write_file(file, bytes);
}

}  // namespace dc::dub::test
