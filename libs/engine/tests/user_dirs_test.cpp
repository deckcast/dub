// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>

#include <deckcast/base/types.hpp>
#include "deckcast/dub/user_dirs.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// The environment variable that holds the base of the settings folders on this system.
#if defined(_WIN32)
constexpr const char* kBaseVariable = "APPDATA";
#elif defined(__APPLE__)
constexpr const char* kBaseVariable = "HOME";
#else
constexpr const char* kBaseVariable = "XDG_CONFIG_HOME";
#endif

/// Sets an environment variable, or removes it when the value is empty.
void set_env(const char* name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    if (value.empty()) {
        unsetenv(name);
    } else {
        setenv(name, value.c_str(), 1);
    }
#endif
}

/// Gives an environment variable, or nothing when it is not set.
std::optional<std::string> get_env(const char* name) {
#ifdef _WIN32
    char* buffer = nullptr;
    usize size = 0;
    if (_dupenv_s(&buffer, &size, name) != 0 || buffer == nullptr) {
        return std::nullopt;
    }
    std::string value(buffer);
    std::free(buffer);
    return value;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::optional<std::string>(value) : std::nullopt;
#endif
}

/// Points the settings base to an empty temporary folder for one test, and sets it back after the test.
class UserDirsTest : public ::testing::Test {
protected:
    /// Makes the empty folder and sets the variable.
    void SetUp() override {
        old_value_ = get_env(kBaseVariable);
        base_ = std::filesystem::temp_directory_path() / "dub_test_user_dirs";
        std::error_code ec;
        std::filesystem::remove_all(base_, ec);
        std::filesystem::create_directories(base_);
        set_env(kBaseVariable, base_.string());
    }

    /// Sets the variable back and removes the folder.
    void TearDown() override {
        set_env(kBaseVariable, old_value_.value_or(""));
        std::error_code ec;
        std::filesystem::remove_all(base_, ec);
    }

    std::filesystem::path base_;            ///< The temporary settings base.
    std::optional<std::string> old_value_;  ///< The value of the variable before the test.
};

/// Checks that without a Ripper folder, config_dir() gives the Dub folder and makes nothing.
TEST_F(UserDirsTest, GivesTheDubFolder) {
    const auto dir = config_dir();
    EXPECT_EQ(dir, settings_dir("DeckCast Dub", "deckcast-dub"));
    EXPECT_FALSE(std::filesystem::exists(dir));
}

/// Checks that config_dir() moves the settings folder of Ripper to the Dub name, with its files.
TEST_F(UserDirsTest, MovesTheRipperFolder) {
    const auto legacy = settings_dir("DeckCast Ripper", "deckcast-ripper");
    std::filesystem::create_directories(legacy);
    std::ofstream(legacy / "ctdb-user-id") << "0123456789abcdef0123456789abcdef\n";

    const auto dir = config_dir();
    EXPECT_EQ(dir, settings_dir("DeckCast Dub", "deckcast-dub"));
    EXPECT_FALSE(std::filesystem::exists(legacy));
    EXPECT_EQ(ctdb_user_id(dir / "ctdb-user-id"), "0123456789abcdef0123456789abcdef");
}

/// Checks that config_dir() keeps a Dub folder that is there and does not touch the Ripper folder.
TEST_F(UserDirsTest, KeepsAnExistingDubFolder) {
    const auto legacy = settings_dir("DeckCast Ripper", "deckcast-ripper");
    const auto dub = settings_dir("DeckCast Dub", "deckcast-dub");
    std::filesystem::create_directories(legacy);
    std::filesystem::create_directories(dub);

    EXPECT_EQ(config_dir(), dub);
    EXPECT_TRUE(std::filesystem::exists(legacy));
}

/// Checks that the CTDB identifier is made once and then read from its file.
TEST(UserDirs, CtdbUserId) {
    test::TestDir dir;
    const auto file = dir.path() / "sub" / "ctdb-user-id";
    const auto id = ctdb_user_id(file);
    EXPECT_EQ(id.size(), 32U);
    EXPECT_EQ(ctdb_user_id(file), id);
    EXPECT_EQ(drive_offsets_file().filename(), "DriveOffsets.bin");
    EXPECT_EQ(drive_offsets_file().parent_path(), config_dir());
}

}  // namespace
}  // namespace dc::dub
