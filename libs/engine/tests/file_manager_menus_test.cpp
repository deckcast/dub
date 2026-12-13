// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/file_manager_menus.hpp>

#include <gtest/gtest.h>

#include "test_dir.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace dc::dub {
namespace {

using test::TestDir;

#if !defined(_WIN32) && !defined(__APPLE__)
/// Reads a text file.
std::string read_text(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
#endif

/// Gives a menu place in a test folder, with all file managers.
MenuPlace test_place(const std::filesystem::path& root) {
    MenuPlace place;
    place.home = root;
    place.data_home = root / ".local" / "share";
    place.config_home = root / ".config";
    place.all_managers = true;
    return place;
}

/// Checks the content of the Linux menu files, with quotes for a path with a space and a quote.
TEST(FileManagerMenus, LinuxFiles) {
    const auto place = test_place("/home/a");
    const auto files = linux_menu_files("/opt/Deck Cast/it's/deckcast-dub", place);
    ASSERT_EQ(files.size(), 8U);
    EXPECT_EQ(files[0].manager, "GNOME Files");
    EXPECT_EQ(files[0].file, std::filesystem::path("/home/a/.local/share/nautilus/scripts/DeckCast Dub/Checksums"));
    EXPECT_TRUE(files[0].executable);
    EXPECT_NE(files[0].text.find("exec '/opt/Deck Cast/it'\\''s/deckcast-dub' --checksums \"$@\""), std::string::npos)
        << files[0].text;
    EXPECT_EQ(files[1].file, std::filesystem::path("/home/a/.local/share/nautilus/scripts/DeckCast Dub/Convert"));
    EXPECT_NE(files[1].text.find("--convert \"$@\""), std::string::npos);
    EXPECT_EQ(files[2].file, std::filesystem::path("/home/a/.config/caja/scripts/DeckCast Dub/Checksums"));
    EXPECT_EQ(files[4].file,
              std::filesystem::path("/home/a/.local/share/nemo/actions/deckcast-dub-checksums.nemo_action"));
    EXPECT_NE(files[4].text.find("Exec=\"/opt/Deck Cast/it's/deckcast-dub\" --checksums %F"), std::string::npos)
        << files[4].text;
    EXPECT_NE(files[4].text.find("Name=Checksums with DeckCast Dub"), std::string::npos);
    EXPECT_NE(files[4].text.find("Selection=notnone"), std::string::npos);
    const auto& dolphin = files[6];
    EXPECT_EQ(dolphin.file, std::filesystem::path("/home/a/.local/share/kio/servicemenus/deckcast-dub-menu.desktop"));
    EXPECT_TRUE(dolphin.executable);
    EXPECT_NE(dolphin.text.find("MimeType=all/allfiles;inode/directory;"), std::string::npos);
    EXPECT_NE(dolphin.text.find("X-KDE-Submenu=DeckCast Dub"), std::string::npos);
    EXPECT_NE(dolphin.text.find("Actions=checksums;convert;"), std::string::npos);
    EXPECT_NE(dolphin.text.find("[Desktop Action convert]\nName=Convert\n"), std::string::npos) << dolphin.text;
    EXPECT_EQ(files[7].file,
              std::filesystem::path("/home/a/.local/share/kservices5/ServiceMenus/deckcast-dub-menu.desktop"));
    EXPECT_EQ(files[7].text, dolphin.text);
    const auto dollar = linux_menu_files("/opt/a$b", place);
    EXPECT_NE(dollar[6].text.find("Exec=\"/opt/a\\\\$b\" --checksums %F"), std::string::npos) << dollar[6].text;
    ASSERT_NE(find_menu_action("convert"), nullptr);
    EXPECT_EQ(find_menu_action("convert")->option, "--convert");
    EXPECT_EQ(find_menu_action("nope"), nullptr);
}

/// Adds the Thunar actions to a new file and to a file with other actions, replaces them, and removes them.
TEST(FileManagerMenus, ThunarActions) {
    const std::string fresh = thunar_actions_with("", "/usr/bin/deckcast-dub");
    EXPECT_EQ(fresh.rfind("<?xml", 0), 0U);
    EXPECT_NE(fresh.find("<unique-id>deckcast-dub-checksums</unique-id>"), std::string::npos);
    EXPECT_NE(fresh.find("<unique-id>deckcast-dub-convert</unique-id>"), std::string::npos);
    EXPECT_NE(fresh.find("<submenu>DeckCast Dub</submenu>"), std::string::npos);
    EXPECT_NE(fresh.find("<command>&apos;/usr/bin/deckcast-dub&apos; --checksums %F</command>"), std::string::npos)
        << fresh;

    const std::string other =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<actions>\n<action>\n\t<name>Open Terminal Here</name>\n"
        "\t<unique-id>1-1</unique-id>\n\t<command>exo-open %f</command>\n</action>\n</actions>\n";
    const std::string added = thunar_actions_with(other, "/a/dub");
    EXPECT_NE(added.find("Open Terminal Here"), std::string::npos);
    EXPECT_LT(added.find("deckcast-dub-convert"), added.find("</actions>"));
    const std::string replaced = thunar_actions_with(added, "/b/dub");
    EXPECT_EQ(replaced.find("/a/dub"), std::string::npos);
    EXPECT_NE(replaced.find("/b/dub"), std::string::npos);
    EXPECT_EQ(replaced.find("deckcast-dub-checksums"), replaced.rfind("deckcast-dub-checksums"));
    EXPECT_EQ(thunar_actions_without(replaced), other);
    EXPECT_EQ(thunar_actions_without(other), other);
}

/// Checks the Finder Quick Actions for a program in an app bundle and for a plain program.
TEST(FileManagerMenus, FinderQuickActions) {
    const auto place = test_place("/Users/a");
    const auto files = finder_menu_files("/Applications/DeckCast Dub.app/Contents/MacOS/deckcast-dub", place);
    ASSERT_EQ(files.size(), 4U);
    EXPECT_EQ(files[0].file, std::filesystem::path(
                                 "/Users/a/Library/Services/Checksums with DeckCast Dub.workflow/Contents/Info.plist"));
    EXPECT_NE(files[0].text.find("<string>runWorkflowAsService</string>"), std::string::npos);
    EXPECT_NE(files[0].text.find("<string>public.item</string>"), std::string::npos);
    EXPECT_NE(files[1].text.find("open -n -a &apos;/Applications/DeckCast Dub.app&apos; --args --checksums "
                                 "&quot;$@&quot;"),
              std::string::npos)
        << files[1].text;
    EXPECT_NE(files[1].text.find("com.apple.Automator.servicesMenu"), std::string::npos);
    EXPECT_NE(files[2].text.find("<string>Convert with DeckCast Dub</string>"), std::string::npos);
    EXPECT_NE(files[3].text.find("--args --convert"), std::string::npos);
    const auto plain = finder_menu_files("/usr/local/bin/deckcast-dub", place);
    EXPECT_NE(plain[1].text.find("&apos;/usr/local/bin/deckcast-dub&apos; --checksums &quot;$@&quot; &gt;/dev/null"),
              std::string::npos);
#ifdef __APPLE__
    // The system checks the property lists.
    const TestDir dir;
    for (usize i = 0; i < files.size(); ++i) {
        const auto file = dir.path() / (std::to_string(i) + ".plist");
        std::ofstream(file, std::ios::binary) << files[i].text;
        EXPECT_EQ(std::system(("plutil -lint -s '" + file.string() + "'").c_str()), 0) << files[i].file;
    }
#endif
}

/// Checks the registry values of the Explorer submenu for the three classes.
TEST(FileManagerMenus, ExplorerRegistry) {
    const auto values = explorer_registry_values("C:\\Program Files\\DeckCast Dub\\deckcast-dub.exe");
    ASSERT_EQ(values.size(), 27U);
    EXPECT_EQ(values[0].key, "Software\\Classes\\*\\shell\\DeckCastDub");
    EXPECT_EQ(values[0].name, "MUIVerb");
    EXPECT_EQ(values[0].data, "DeckCast Dub");
    EXPECT_EQ(values[2].name, "SubCommands");
    EXPECT_EQ(values[2].data, "");
    EXPECT_EQ(values[3].key, "Software\\Classes\\*\\shell\\DeckCastDub\\shell\\1checksums");
    EXPECT_EQ(values[3].data, "Checksums");
    EXPECT_EQ(values[4].data, "Player");
    EXPECT_EQ(values[5].key, "Software\\Classes\\*\\shell\\DeckCastDub\\shell\\1checksums\\command");
    EXPECT_EQ(values[5].name, "");
    EXPECT_EQ(values[5].data, "\"C:\\Program Files\\DeckCast Dub\\deckcast-dub.exe\" --gather checksums \"%1\"");
    EXPECT_EQ(values[8].data, "\"C:\\Program Files\\DeckCast Dub\\deckcast-dub.exe\" --gather convert \"%1\"");
    EXPECT_EQ(values[26].key, "Software\\Classes\\Directory\\Background\\shell\\DeckCastDub\\shell\\2convert\\command");
    EXPECT_NE(values[26].data.find("\"%V\""), std::string::npos);
    EXPECT_EQ(explorer_registry_keys().size(), 3U);
}

#if !defined(_WIN32) && !defined(__APPLE__)
/// Installs the Linux items in a test home folder, keeps another Thunar action, and removes the items.
TEST(FileManagerMenus, InstallsAndRemovesOnLinux) {
    const TestDir dir;
    const auto place = test_place(dir.path());
    std::filesystem::create_directories(place.config_home / "Thunar");
    std::ofstream(thunar_actions_file(place), std::ios::binary)
        << "<?xml version=\"1.0\"?>\n<actions>\n<action>\n\t<unique-id>1-1</unique-id>\n</action>\n</actions>\n";
    EXPECT_TRUE(installed_file_manager_menus(place).empty());
    auto lines = install_file_manager_menus("/usr/bin/deckcast-dub", place);
    ASSERT_TRUE(lines.ok()) << lines.error().message;
    EXPECT_EQ(lines.value().size(), 9U);
    EXPECT_EQ(installed_file_manager_menus(place).size(), 9U);
    const auto script = place.data_home / "nautilus" / "scripts" / "DeckCast Dub" / "Checksums";
    using std::filesystem::perms;
    EXPECT_NE(std::filesystem::status(script).permissions() & perms::owner_exec, perms::none);
    ASSERT_TRUE(install_file_manager_menus("/usr/bin/deckcast-dub", place).ok());
    const auto uca = read_text(thunar_actions_file(place));
    EXPECT_EQ(uca.find("deckcast-dub-checksums"), uca.rfind("deckcast-dub-checksums"));

    auto removed = remove_file_manager_menus(place);
    ASSERT_TRUE(removed.ok()) << removed.error().message;
    EXPECT_EQ(removed.value().size(), 9U);
    EXPECT_TRUE(installed_file_manager_menus(place).empty());
    EXPECT_FALSE(std::filesystem::exists(script));
    EXPECT_NE(read_text(thunar_actions_file(place)).find("<unique-id>1-1</unique-id>"), std::string::npos);
    EXPECT_TRUE(remove_file_manager_menus(place).value().empty());
    EXPECT_FALSE(install_file_manager_menus({}, place).ok());
}
#endif

/// Starts five "processes" at almost the same time, as Explorer does for five items: one gets all items.
TEST(FileManagerMenus, GathersItems) {
    const TestDir dir;
    const auto spool = dir.path() / "spool";
    std::vector<std::optional<std::vector<std::filesystem::path>>> results(5);
    std::vector<std::thread> threads;
    for (usize i = 0; i < results.size(); ++i) {
        threads.emplace_back([&, i] {
            auto r = gather_items(spool, {dir.path() / ("item" + std::to_string(i))}, std::chrono::milliseconds(150));
            ASSERT_TRUE(r.ok()) << r.error().message;
            results[i] = std::move(r).value();
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    usize leaders = 0;
    usize items = 0;
    for (const auto& r : results) {
        if (r) {
            ++leaders;
            items += r->size();
        }
    }
    EXPECT_GE(leaders, 1U);
    EXPECT_EQ(items, 5U);
    EXPECT_FALSE(std::filesystem::exists(spool / "leader.lock"));

    // One process alone gets its own items.
    auto alone = gather_items(spool, {"b", "a", "b"}, std::chrono::milliseconds(10));
    ASSERT_TRUE(alone.ok());
    ASSERT_TRUE(alone.value().has_value());
    EXPECT_EQ(alone.value()->size(), 2U);
    EXPECT_EQ(alone.value()->front(), "a");
    EXPECT_FALSE(default_gather_spool().empty());
}

}  // namespace
}  // namespace dc::dub
