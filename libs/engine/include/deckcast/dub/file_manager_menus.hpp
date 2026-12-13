// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The "DeckCast Dub" items in the right-click menus of the file managers: Windows Explorer, the macOS Finder, and on
/// Linux and BSD GNOME Files (Nautilus), Nemo, Caja, Dolphin and Thunar. Each item (see kMenuActions) opens the window
/// program with its option and the selected files and folders. Where the file manager has submenus (Explorer, GNOME
/// Files, Caja, Dolphin and Thunar), the items are in the submenu "DeckCast Dub".
///
/// The items are for the user only. They need no administrator rights. The module writes only its own files, and in
/// the Thunar file "uca.xml" only its own action.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The name of the submenu.
inline constexpr std::string_view kMenuName = "DeckCast Dub";

/// One item of the menu.
struct MenuAction {
    std::string_view id;           ///< The name in file names and in the registry, for example "checksums".
    std::string_view option;       ///< The option of the window program, for example "--checksums".
    std::string_view name;         ///< The text in the submenu, for example "Checksums".
    std::string_view long_name;    ///< The text where there is no submenu, for example "Checksums with DeckCast Dub".
    std::string_view description;  ///< What the item does.
};

/// The items of the menu: Checksums (Explore › Checksums) and Convert (Convert › Disc image or Audio files).
inline constexpr std::array<MenuAction, 2> kMenuActions{{
    {"checksums", "--checksums", "Checksums", "Checksums with DeckCast Dub",
     "Write checksum files, or check the files of checksum files"},
    {"convert", "--convert", "Convert", "Convert with DeckCast Dub",
     "Convert a disc image, or audio files, to another format"},
}};

/// The window option that collects the items of more than one process (see gather_items()), followed by the id of an
/// item and the paths. Windows Explorer starts one process for each selected item.
inline constexpr std::string_view kGatherOption = "--gather";

/// Gives the item with an id, or nullptr.
[[nodiscard]] const MenuAction* find_menu_action(std::string_view id) noexcept;

/// The folders where the menu files go. default_menu_place() gives the folders of the user; the tests use others.
struct MenuPlace {
    std::filesystem::path home;         ///< The home folder.
    std::filesystem::path data_home;    ///< $XDG_DATA_HOME, or ~/.local/share.
    std::filesystem::path config_home;  ///< $XDG_CONFIG_HOME, or ~/.config.
    /// False: install_file_manager_menus() writes the items of a Linux file manager only when its program is on the
    /// PATH or its folder is there. True: it writes the items of all of them (the tests use it).
    bool all_managers{false};
};

/// Gives the folders of the user.
[[nodiscard]] MenuPlace default_menu_place();

/// One file of a menu item.
struct MenuFile {
    std::string manager;         ///< The file manager, for example "Dolphin".
    std::filesystem::path file;  ///< The file.
    std::string text;            ///< The content.
    bool executable{false};      ///< The file must be executable (a script, or a Dolphin service menu).
};

/// Gives the menu files for GNOME Files (Nautilus) and Caja (a script for each item in the folder "DeckCast Dub" of
/// the scripts), Nemo (an action for each item) and Dolphin (one service menu with all items, in the folders of Dolphin
/// 6 and Dolphin 5). Thunar keeps its actions in one file: see thunar_actions_with().
[[nodiscard]] std::vector<MenuFile> linux_menu_files(const std::filesystem::path& program, const MenuPlace& place);

/// Gives the file of the Thunar custom actions: $XDG_CONFIG_HOME/Thunar/uca.xml.
[[nodiscard]] std::filesystem::path thunar_actions_file(const MenuPlace& place);

/// Gives the text of a Thunar "uca.xml" file with an action for each item, in the submenu "DeckCast Dub", from the text
/// of the file now (empty when the file is not there). Earlier actions of Dub are replaced; the other actions stay.
[[nodiscard]] std::string thunar_actions_with(std::string_view uca_xml, const std::filesystem::path& program);

/// Gives the text of a Thunar "uca.xml" file without the actions of Dub. The other actions stay.
[[nodiscard]] std::string thunar_actions_without(std::string_view uca_xml);

/// Gives the files of the Finder Quick Actions: one bundle for each item, for example
/// "~/Library/Services/Checksums with DeckCast Dub.workflow", with Contents/Info.plist and Contents/document.wflow. The
/// action runs a shell script. For a program in an app bundle, the script opens the bundle with "open -n -a ...
/// --args"; else it starts the program.
[[nodiscard]] std::vector<MenuFile> finder_menu_files(const std::filesystem::path& program, const MenuPlace& place);

/// One value in the registry of the user (HKEY_CURRENT_USER).
struct RegistryValue {
    std::string key;   ///< The key, for example "Software\Classes\*\shell\DeckCastDub.Checksums".
    std::string name;  ///< The name of the value. Empty is the default value.
    std::string data;  ///< The text (REG_SZ).
};

/// Gives the registry values of the Explorer submenu "DeckCast Dub", for all files ("*"), for folders ("Directory")
/// and for the background of a folder ("Directory\Background"): a cascade verb with one sub-verb for each item. The
/// commands use kGatherOption.
[[nodiscard]] std::vector<RegistryValue> explorer_registry_values(const std::filesystem::path& program);

/// Gives the registry keys that remove_file_manager_menus() deletes on Windows: the three cascade verbs.
[[nodiscard]] std::vector<std::string> explorer_registry_keys();

/// Adds the menu items of this system for a program. On Windows it writes the registry values; on macOS the Finder
/// Quick Action; on other systems the files of each file manager and the Thunar action. Gives one line for each item,
/// for example "Dolphin: /home/a/.local/share/kio/servicemenus/deckcast-dub-checksums.desktop". It fails with io when
/// a file or a value cannot be written.
[[nodiscard]] Result<std::vector<std::string>> install_file_manager_menus(const std::filesystem::path& program,
                                                                          const MenuPlace& place);

/// Removes the menu items of this system. Gives one line for each item that it removed.
[[nodiscard]] Result<std::vector<std::string>> remove_file_manager_menus(const MenuPlace& place);

/// Gives one line for each menu item of this system that is installed now.
[[nodiscard]] std::vector<std::string> installed_file_manager_menus(const MenuPlace& place);

/// Gives the path of the program that runs now, or an empty path.
[[nodiscard]] std::filesystem::path current_program();

/// Gives the window program for the menus: "deckcast-dub" (".exe" on Windows) in the folder of the program that runs
/// now. Gives an empty path when it is not there.
[[nodiscard]] std::filesystem::path window_program();

/// Collects the items of processes that start at almost the same time, as Windows Explorer starts one process for
/// each selected item. Each process writes its items into the folder spool. The first process that takes the lock
/// waits until no new items come for the quiet time, then gives all items in name order. The other processes give
/// no value and must stop. It fails with io when the folder cannot be written.
[[nodiscard]] Result<std::optional<std::vector<std::filesystem::path>>> gather_items(
    const std::filesystem::path& spool, const std::vector<std::filesystem::path>& items,
    std::chrono::milliseconds quiet = std::chrono::milliseconds(400));

/// Gives the spool folder of gather_items() in the temporary folder.
[[nodiscard]] std::filesystem::path default_gather_spool();

}  // namespace dc::dub
