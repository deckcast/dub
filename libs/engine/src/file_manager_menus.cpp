// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/file_manager_menus.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/dub/user_dirs.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace dc::dub {

namespace {

/// The start of the ids of the Thunar actions and of the names of the files: "deckcast-dub-checksums" and so on.
constexpr std::string_view kIdPrefix = "deckcast-dub-";

/// The name of the cascade verb key in the registry.
constexpr std::string_view kVerb = "DeckCastDub";

/// Gives a text in single quotes for a POSIX shell.
std::string sh_quote(std::string_view text) {
    std::string out = "'";
    for (const char c : text) {
        out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    return out + "'";
}

/// Gives a program path for the Exec key of a desktop entry: in double quotes, with the escapes of the Desktop Entry
/// Specification, then with each backslash doubled, as a string value needs.
std::string desktop_quote(std::string_view text) {
    std::string quoted = "\"";
    for (const char c : text) {
        if (c == '"' || c == '`' || c == '$' || c == '\\') {
            quoted += '\\';
        }
        quoted += c;
    }
    quoted += '"';
    std::string out;
    for (const char c : quoted) {
        out += c == '\\' ? std::string("\\\\") : std::string(1, c);
    }
    return out;
}

/// Gives a text with the XML escapes.
std::string xml_escape(std::string_view text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out += c;
        }
    }
    return out;
}

/// Gives the shell script of an item for Nautilus and Caja: the selected items are the arguments.
std::string script_text(const std::filesystem::path& program, const MenuAction& action) {
    return "#!/bin/sh\n# DeckCast Dub: " + std::string(action.description) + ".\nexec " +
           sh_quote(path_to_utf8(program)) + " " + std::string(action.option) + " \"$@\"\n";
}

/// Gives the XML of the Thunar action of an item, in the submenu "DeckCast Dub".
std::string thunar_action(const std::filesystem::path& program, const MenuAction& action) {
    return "<action>\n"
           "\t<icon>deckcast-dub</icon>\n"
           "\t<name>" +
           xml_escape(action.name) +
           "</name>\n"
           "\t<submenu>" +
           xml_escape(kMenuName) +
           "</submenu>\n"
           "\t<unique-id>" +
           std::string(kIdPrefix) + std::string(action.id) +
           "</unique-id>\n"
           "\t<command>" +
           xml_escape(sh_quote(path_to_utf8(program)) + " " + std::string(action.option) + " %F") +
           "</command>\n"
           "\t<description>" +
           xml_escape(action.description) +
           "</description>\n"
           "\t<range></range>\n"
           "\t<patterns>*</patterns>\n"
           "\t<directories/>\n"
           "\t<audio-files/>\n"
           "\t<image-files/>\n"
           "\t<other-files/>\n"
           "\t<text-files/>\n"
           "\t<video-files/>\n"
           "</action>\n";
}

/// Finds the first action of Dub in a uca.xml text: the start of its "<action>" and the end after its "</action>" and
/// the line break. Gives no value when the text has no action of Dub.
std::optional<std::pair<usize, usize>> find_thunar_action(std::string_view xml) {
    const auto id = xml.find("<unique-id>" + std::string(kIdPrefix));
    if (id == std::string_view::npos) {
        return std::nullopt;
    }
    const auto begin = xml.rfind("<action>", id);
    auto end = xml.find("</action>", id);
    if (begin == std::string_view::npos || end == std::string_view::npos) {
        return std::nullopt;
    }
    end += std::string_view("</action>").size();
    if (end < xml.size() && xml[end] == '\n') {
        ++end;
    }
    usize start = begin;
    while (start > 0 && (xml[start - 1] == ' ' || xml[start - 1] == '\t')) {
        --start;
    }
    return std::pair<usize, usize>{start, end};
}

/// Reads a whole file, or gives an empty text.
std::string read_text(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

/// Writes a file and its folders, and sets the execute bits when asked.
Result<void> write_text(const std::filesystem::path& file, const std::string& text, bool executable) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out) {
            return Error{ErrorCode::io, "Cannot write " + path_to_utf8(file)};
        }
    }
    if (executable) {
        using std::filesystem::perms;
        std::filesystem::permissions(file, perms::owner_exec | perms::group_exec | perms::others_exec,
                                     std::filesystem::perm_options::add, ec);
        if (ec) {
            return Error{ErrorCode::io, "Cannot make " + path_to_utf8(file) + " executable"};
        }
    }
    return {};
}

#ifndef _WIN32
/// Gives an environment variable as a path, or an empty path.
std::filesystem::path env_path(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' ? path_from_utf8(value) : std::filesystem::path{};
}
#endif

#if !defined(_WIN32) && !defined(__APPLE__)
/// Tells if a program is in a folder of the PATH.
bool on_path(std::string_view name) {
    const char* path = std::getenv("PATH");
    if (path == nullptr) {
        return false;
    }
    std::string_view rest(path);
    while (!rest.empty()) {
        const auto colon = rest.find(':');
        const auto dir = rest.substr(0, colon);
        std::error_code ec;
        if (!dir.empty() && std::filesystem::exists(path_from_utf8(dir) / std::string(name), ec)) {
            return true;
        }
        if (colon == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(colon + 1);
    }
    return false;
}

/// Tells if a Linux file manager is there: its program is on the PATH, or its folder ("nautilus", "caja", "nemo",
/// "kio" or "kservices5") above the menu file is there.
bool manager_present(const MenuFile& f) {
    static const std::vector<std::pair<std::string_view, std::string_view>> kPrograms{
        {"GNOME Files", "nautilus"}, {"Caja", "caja"}, {"Nemo", "nemo"}, {"Dolphin", "dolphin"}};
    // Dolphin 5 gets its file only when its folder is there: Dolphin 6 reads the other folder.
    for (const auto& [manager, program] : kPrograms) {
        if (f.manager == manager && on_path(program)) {
            return true;
        }
    }
    // The folder of the file manager: "nautilus", "caja", "nemo" or "kio" above the menu file.
    for (auto dir = f.file.parent_path(); dir.has_relative_path(); dir = dir.parent_path()) {
        const auto name = dir.filename();
        if (name == "nautilus" || name == "caja" || name == "nemo" || name == "kio" || name == "kservices5") {
            std::error_code ec;
            return std::filesystem::is_directory(dir, ec);
        }
    }
    return false;
}
#endif

/// Gives the folder of the Finder Quick Action of an item.
std::filesystem::path finder_workflow(const MenuPlace& place, const MenuAction& action) {
    return place.home / "Library" / "Services" / (std::string(action.long_name) + ".workflow");
}

/// Gives the shell command of a Quick Action. For a program in an app bundle, "open" starts the app; else the
/// program starts in the background, so that the Finder does not wait.
std::string finder_command(const std::filesystem::path& program, const MenuAction& action) {
    const std::string p = path_to_utf8(program);
    const std::string args = std::string(action.option) + " \"$@\"";
    const auto at = p.find(".app/Contents/MacOS/");
    if (at != std::string::npos) {
        return "open -n -a " + sh_quote(p.substr(0, at + 4)) + " --args " + args;
    }
    return sh_quote(p) + " " + args + " >/dev/null 2>&1 &";
}

/// Gives the Info.plist of the Quick Action: a service of the Finder for files and folders.
std::string finder_info_plist(const MenuAction& action) {
    return R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>NSServices</key>
	<array>
		<dict>
			<key>NSBackgroundColorName</key>
			<string>background</string>
			<key>NSIconName</key>
			<string>NSActionTemplate</string>
			<key>NSMenuItem</key>
			<dict>
				<key>default</key>
				<string>)" +
           xml_escape(action.long_name) + R"(</string>
			</dict>
			<key>NSMessage</key>
			<string>runWorkflowAsService</string>
			<key>NSRequiredContext</key>
			<dict>
				<key>NSApplicationIdentifier</key>
				<string>com.apple.finder</string>
			</dict>
			<key>NSSendFileTypes</key>
			<array>
				<string>public.item</string>
			</array>
		</dict>
	</array>
</dict>
</plist>
)";
}

/// Gives the document.wflow of the Quick Action: one "Run Shell Script" action that takes the items as arguments.
std::string finder_document(const std::filesystem::path& program, const MenuAction& action) {
    return R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>AMApplicationBuild</key>
	<string>523</string>
	<key>AMApplicationVersion</key>
	<string>2.10</string>
	<key>AMDocumentVersion</key>
	<string>2</string>
	<key>actions</key>
	<array>
		<dict>
			<key>action</key>
			<dict>
				<key>AMAccepts</key>
				<dict>
					<key>Container</key>
					<string>List</string>
					<key>Optional</key>
					<true/>
					<key>Types</key>
					<array>
						<string>com.apple.cocoa.string</string>
					</array>
				</dict>
				<key>AMActionVersion</key>
				<string>2.0.3</string>
				<key>AMApplication</key>
				<array>
					<string>Automator</string>
				</array>
				<key>AMParameterProperties</key>
				<dict>
					<key>COMMAND_STRING</key>
					<dict/>
					<key>CheckedForUserDefaultShell</key>
					<dict/>
					<key>inputMethod</key>
					<dict/>
					<key>shell</key>
					<dict/>
					<key>source</key>
					<dict/>
				</dict>
				<key>AMProvides</key>
				<dict>
					<key>Container</key>
					<string>List</string>
					<key>Types</key>
					<array>
						<string>com.apple.cocoa.string</string>
					</array>
				</dict>
				<key>ActionBundlePath</key>
				<string>/System/Library/Automator/Run Shell Script.action</string>
				<key>ActionName</key>
				<string>Run Shell Script</string>
				<key>ActionParameters</key>
				<dict>
					<key>COMMAND_STRING</key>
					<string>)" +
           xml_escape(finder_command(program, action)) + R"(</string>
					<key>CheckedForUserDefaultShell</key>
					<true/>
					<key>inputMethod</key>
					<integer>1</integer>
					<key>shell</key>
					<string>/bin/sh</string>
					<key>source</key>
					<string></string>
				</dict>
				<key>BundleIdentifier</key>
				<string>com.apple.RunShellScript</string>
				<key>CFBundleVersion</key>
				<string>2.0.3</string>
				<key>CanShowSelectedItemsWhenRun</key>
				<false/>
				<key>CanShowWhenRun</key>
				<true/>
				<key>Category</key>
				<array>
					<string>AMCategoryUtilities</string>
				</array>
				<key>Class Name</key>
				<string>RunShellScriptAction</string>
				<key>InputUUID</key>
				<string>6A3D3B4E-1C2F-4E8A-9B7D-1D2E3F405161</string>
				<key>Keywords</key>
				<array>
					<string>Shell</string>
					<string>Script</string>
				</array>
				<key>OutputUUID</key>
				<string>6A3D3B4E-1C2F-4E8A-9B7D-1D2E3F405162</string>
				<key>UUID</key>
				<string>6A3D3B4E-1C2F-4E8A-9B7D-1D2E3F405163</string>
				<key>UnlocalizedApplications</key>
				<array>
					<string>Automator</string>
				</array>
				<key>isViewVisible</key>
				<integer>1</integer>
			</dict>
			<key>isViewVisible</key>
			<integer>1</integer>
		</dict>
	</array>
	<key>connectors</key>
	<dict/>
	<key>workflowMetaData</key>
	<dict>
		<key>serviceApplicationBundleID</key>
		<string>com.apple.finder</string>
		<key>serviceApplicationPath</key>
		<string>/System/Library/CoreServices/Finder.app</string>
		<key>serviceInputTypeIdentifier</key>
		<string>com.apple.Automator.fileSystemObject</string>
		<key>serviceOutputTypeIdentifier</key>
		<string>com.apple.Automator.nothing</string>
		<key>serviceProcessesInput</key>
		<integer>0</integer>
		<key>workflowTypeIdentifier</key>
		<string>com.apple.Automator.servicesMenu</string>
	</dict>
</dict>
</plist>
)";
}

/// Gives the registry key of the verb for a class, for example "*" or "Directory".
std::string verb_key(std::string_view cls) {
    return "Software\\Classes\\" + std::string(cls) + "\\shell\\" + std::string(kVerb);
}

/// Creates a file only when it is not there. Gives false when it is there or cannot be made.
bool create_exclusive(const std::filesystem::path& file) {
#ifdef _WIN32
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(h);
    return true;
#else
    std::FILE* f = std::fopen(file.c_str(), "wx");
    if (f == nullptr) {
        return false;
    }
    std::fclose(f);
    return true;
#endif
}

/// Gives the number of this process.
long process_id() {
#ifdef _WIN32
    return static_cast<long>(_getpid());
#else
    return static_cast<long>(getpid());
#endif
}

/// Gives the item files (".items") of the spool folder, in name order.
std::vector<std::filesystem::path> spool_files(const std::filesystem::path& spool) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(spool, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".items") {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

#ifdef _WIN32
/// Gives the UTF-16 form of a UTF-8 text.
std::wstring wide(std::string_view text) {
    return path_from_utf8(text).wstring();
}
#endif

}  // namespace

/// Compares the id with each item.
const MenuAction* find_menu_action(std::string_view id) noexcept {
    for (const auto& a : kMenuActions) {
        if (a.id == id) {
            return &a;
        }
    }
    return nullptr;
}

/// Reads the home folder, and XDG_DATA_HOME and XDG_CONFIG_HOME on POSIX systems.
MenuPlace default_menu_place() {
    MenuPlace place;
    place.home = home_dir();
#ifndef _WIN32
    place.data_home = env_path("XDG_DATA_HOME");
    place.config_home = env_path("XDG_CONFIG_HOME");
#endif
    if (place.data_home.empty()) {
        place.data_home = place.home / ".local" / "share";
    }
    if (place.config_home.empty()) {
        place.config_home = place.home / ".config";
    }
    return place;
}

/// Makes a script for each item for GNOME Files and Caja, a Nemo action for each item, and one Dolphin service menu in
/// the folders of Dolphin 6 and Dolphin 5.
std::vector<MenuFile> linux_menu_files(const std::filesystem::path& program, const MenuPlace& place) {
    const std::string menu(kMenuName);
    const std::string quoted = desktop_quote(path_to_utf8(program));
    std::vector<MenuFile> files;
    for (const auto& a : kMenuActions) {
        files.push_back({"GNOME Files", place.data_home / "nautilus" / "scripts" / menu / std::string(a.name),
                         script_text(program, a), true});
    }
    for (const auto& a : kMenuActions) {
        files.push_back({"Caja", place.config_home / "caja" / "scripts" / menu / std::string(a.name),
                         script_text(program, a), true});
    }
    for (const auto& a : kMenuActions) {
        files.push_back(
            {"Nemo",
             place.data_home / "nemo" / "actions" / (std::string(kIdPrefix) + std::string(a.id) + ".nemo_action"),
             "[Nemo Action]\nName=" + std::string(a.long_name) + "\nComment=" + std::string(a.description) +
                 "\nExec=" + quoted + " " + std::string(a.option) +
                 " %F\nIcon-Name=deckcast-dub\nSelection=notnone\nExtensions=any;\nQuote=double\n",
             false});
    }
    std::string dolphin =
        "[Desktop "
        "Entry]\nType=Service\nMimeType=all/allfiles;inode/directory;\nX-KDE-ServiceTypes=KonqPopupMenu/Plugin\n"
        "X-KDE-Submenu=" +
        menu + "\nActions=";
    for (const auto& a : kMenuActions) {
        dolphin += std::string(a.id) + ";";
    }
    dolphin += "\n";
    for (const auto& a : kMenuActions) {
        dolphin += "\n[Desktop Action " + std::string(a.id) + "]\nName=" + std::string(a.name) +
                   "\nIcon=deckcast-dub\nExec=" + quoted + " " + std::string(a.option) + " %F\n";
    }
    files.push_back({"Dolphin", place.data_home / "kio" / "servicemenus" / (std::string(kIdPrefix) + "menu.desktop"),
                     dolphin, true});
    files.push_back({"Dolphin 5",
                     place.data_home / "kservices5" / "ServiceMenus" / (std::string(kIdPrefix) + "menu.desktop"),
                     dolphin, true});
    return files;
}

/// Puts uca.xml in the Thunar folder of the configuration folder.
std::filesystem::path thunar_actions_file(const MenuPlace& place) {
    return place.config_home / "Thunar" / "uca.xml";
}

/// Removes the earlier actions of Dub, then puts the actions before "</actions>", or makes a new file.
std::string thunar_actions_with(std::string_view uca_xml, const std::filesystem::path& program) {
    std::string actions;
    for (const auto& a : kMenuActions) {
        actions += thunar_action(program, a);
    }
    std::string xml = thunar_actions_without(uca_xml);
    const auto close = xml.rfind("</actions>");
    if (close == std::string::npos) {
        return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<actions>\n" + actions + "</actions>\n";
    }
    usize line = close;
    while (line > 0 && (xml[line - 1] == ' ' || xml[line - 1] == '\t')) {
        --line;
    }
    return xml.insert(line, actions);
}

/// Cuts each action of Dub out of the text.
std::string thunar_actions_without(std::string_view uca_xml) {
    std::string xml(uca_xml);
    while (const auto at = find_thunar_action(xml)) {
        xml.erase(at->first, at->second - at->first);
    }
    return xml;
}

/// Makes the two files of the workflow bundle of each item.
std::vector<MenuFile> finder_menu_files(const std::filesystem::path& program, const MenuPlace& place) {
    std::vector<MenuFile> files;
    for (const auto& a : kMenuActions) {
        const auto contents = finder_workflow(place, a) / "Contents";
        files.push_back({"Finder", contents / "Info.plist", finder_info_plist(a), false});
        files.push_back({"Finder", contents / "document.wflow", finder_document(program, a), false});
    }
    return files;
}

/// Gives the cascade verb of each class (its name, its icon and an empty SubCommands), and a sub-verb with a command
/// for each item. A number before the id keeps the order of the items.
std::vector<RegistryValue> explorer_registry_values(const std::filesystem::path& program) {
    const std::string p = path_to_utf8(program);
    std::vector<RegistryValue> values;
    const std::array<std::pair<std::string_view, std::string_view>, 3> kClasses{
        {{"*", "%1"}, {"Directory", "%1"}, {"Directory\\Background", "%V"}}};
    for (const auto& [cls, arg] : kClasses) {
        const auto key = verb_key(cls);
        values.push_back({key, "MUIVerb", std::string(kMenuName)});
        values.push_back({key, "Icon", "\"" + p + "\",0"});
        values.push_back({key, "SubCommands", ""});
        for (usize i = 0; i < kMenuActions.size(); ++i) {
            const auto& a = kMenuActions[i];
            const auto sub = key + "\\shell\\" + std::to_string(i + 1) + std::string(a.id);
            values.push_back({sub, "MUIVerb", std::string(a.name)});
            values.push_back({sub, "MultiSelectModel", "Player"});
            values.push_back({sub + "\\command", "",
                              "\"" + p + "\" " + std::string(kGatherOption) + " " + std::string(a.id) + " \"" +
                                  std::string(arg) + "\""});
        }
    }
    return values;
}

/// Gives the three cascade verb keys.
std::vector<std::string> explorer_registry_keys() {
    return {verb_key("*"), verb_key("Directory"), verb_key("Directory\\Background")};
}

/// Writes the items of this system.
Result<std::vector<std::string>> install_file_manager_menus(const std::filesystem::path& program,
                                                            const MenuPlace& place) {
    if (program.empty()) {
        return Error{ErrorCode::not_found, "Cannot find the window program of Dub"};
    }
    std::vector<std::string> lines;
#if defined(_WIN32)
    (void)place;
    for (const auto& v : explorer_registry_values(program)) {
        const auto data = wide(v.data);
        const auto status =
            RegSetKeyValueW(HKEY_CURRENT_USER, wide(v.key).c_str(), v.name.empty() ? nullptr : wide(v.name).c_str(),
                            REG_SZ, data.c_str(), static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
        if (status != ERROR_SUCCESS) {
            return Error{ErrorCode::io, "Cannot write HKEY_CURRENT_USER\\" + v.key};
        }
    }
    for (const auto& key : explorer_registry_keys()) {
        lines.push_back("Explorer: HKEY_CURRENT_USER\\" + key);
    }
#elif defined(__APPLE__)
    for (const auto& f : finder_menu_files(program, place)) {
        if (auto ok = write_text(f.file, f.text, f.executable); !ok.ok()) {
            return ok.error();
        }
    }
    for (const auto& a : kMenuActions) {
        lines.push_back("Finder: " + path_to_utf8(finder_workflow(place, a)));
    }
#else
    for (const auto& f : linux_menu_files(program, place)) {
        if (!place.all_managers && !manager_present(f)) {
            continue;
        }
        if (auto ok = write_text(f.file, f.text, f.executable); !ok.ok()) {
            return ok.error();
        }
        lines.push_back(f.manager + ": " + path_to_utf8(f.file));
    }
    const auto uca = thunar_actions_file(place);
    std::error_code ec;
    if (place.all_managers || on_path("thunar") || std::filesystem::is_directory(uca.parent_path(), ec)) {
        if (auto ok = write_text(uca, thunar_actions_with(read_text(uca), program), false); !ok.ok()) {
            return ok.error();
        }
        lines.push_back("Thunar: " + path_to_utf8(uca));
    }
#endif
    return lines;
}

/// Deletes the items of this system that are there.
Result<std::vector<std::string>> remove_file_manager_menus(const MenuPlace& place) {
    std::vector<std::string> lines;
    std::error_code ec;
#if defined(_WIN32)
    (void)place;
    (void)ec;
    for (const auto& key : explorer_registry_keys()) {
        const auto status = RegDeleteTreeW(HKEY_CURRENT_USER, wide(key).c_str());
        if (status == ERROR_SUCCESS) {
            lines.push_back("Explorer: HKEY_CURRENT_USER\\" + key);
        } else if (status != ERROR_FILE_NOT_FOUND) {
            return Error{ErrorCode::io, "Cannot remove HKEY_CURRENT_USER\\" + key};
        }
    }
#elif defined(__APPLE__)
    for (const auto& a : kMenuActions) {
        const auto workflow = finder_workflow(place, a);
        if (std::filesystem::exists(workflow, ec)) {
            std::filesystem::remove_all(workflow, ec);
            if (ec) {
                return Error{ErrorCode::io, "Cannot remove " + path_to_utf8(workflow)};
            }
            lines.push_back("Finder: " + path_to_utf8(workflow));
        }
    }
#else
    for (const auto& f : linux_menu_files({}, place)) {
        if (std::filesystem::remove(f.file, ec)) {
            lines.push_back(f.manager + ": " + path_to_utf8(f.file));
        } else if (ec) {
            return Error{ErrorCode::io, "Cannot remove " + path_to_utf8(f.file)};
        }
    }
    const auto uca = thunar_actions_file(place);
    const auto xml = read_text(uca);
    if (find_thunar_action(xml)) {
        if (auto ok = write_text(uca, thunar_actions_without(xml), false); !ok.ok()) {
            return ok.error();
        }
        lines.push_back("Thunar: " + path_to_utf8(uca));
    }
#endif
    return lines;
}

/// Looks for each item of this system.
std::vector<std::string> installed_file_manager_menus(const MenuPlace& place) {
    std::vector<std::string> lines;
    std::error_code ec;
#if defined(_WIN32)
    (void)place;
    (void)ec;
    for (const auto& key : explorer_registry_keys()) {
        HKEY handle = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, wide(key).c_str(), 0, KEY_READ, &handle) == ERROR_SUCCESS) {
            RegCloseKey(handle);
            lines.push_back("Explorer: HKEY_CURRENT_USER\\" + key);
        }
    }
#elif defined(__APPLE__)
    for (const auto& a : kMenuActions) {
        if (std::filesystem::exists(finder_workflow(place, a), ec)) {
            lines.push_back("Finder: " + path_to_utf8(finder_workflow(place, a)));
        }
    }
#else
    for (const auto& f : linux_menu_files({}, place)) {
        if (std::filesystem::exists(f.file, ec)) {
            lines.push_back(f.manager + ": " + path_to_utf8(f.file));
        }
    }
    const auto uca = thunar_actions_file(place);
    if (find_thunar_action(read_text(uca))) {
        lines.push_back("Thunar: " + path_to_utf8(uca));
    }
#endif
    return lines;
}

/// Asks the system for the path of the program file.
std::filesystem::path current_program() {
#if defined(_WIN32)
    std::wstring buffer(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (n == 0 || n >= buffer.size()) {
        return {};
    }
    buffer.resize(n);
    return std::filesystem::path(buffer);
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        return {};
    }
    buffer.resize(std::char_traits<char>::length(buffer.c_str()));
    std::error_code ec;
    auto real = std::filesystem::canonical(buffer, ec);
    return ec ? std::filesystem::path(buffer) : real;
#else
    std::error_code ec;
    auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path{} : self;
#endif
}

/// Looks next to the program that runs now.
std::filesystem::path window_program() {
    const auto self = current_program();
    if (self.empty()) {
        return {};
    }
#ifdef _WIN32
    const auto window = self.parent_path() / "deckcast-dub.exe";
#else
    const auto window = self.parent_path() / "deckcast-dub";
#endif
    std::error_code ec;
    return std::filesystem::is_regular_file(window, ec) ? window : std::filesystem::path{};
}

/// Writes the items, then waits for the lock or takes it. See the declaration.
Result<std::optional<std::vector<std::filesystem::path>>> gather_items(const std::filesystem::path& spool,
                                                                       const std::vector<std::filesystem::path>& items,
                                                                       std::chrono::milliseconds quiet) {
    std::error_code ec;
    std::filesystem::create_directories(spool, ec);
    static std::atomic<u32> counter{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string base =
        std::to_string(stamp) + "-" + std::to_string(process_id()) + "-" + std::to_string(counter.fetch_add(1));
    const auto mine = spool / (base + ".items");
    {
        const auto temp = spool / (base + ".tmp");
        std::string text;
        for (const auto& item : items) {
            text += path_to_utf8(item) + "\n";
        }
        if (auto ok = write_text(temp, text, false); !ok.ok()) {
            return ok.error();
        }
        std::filesystem::rename(temp, mine, ec);
        if (ec) {
            return Error{ErrorCode::io, "Cannot write " + path_to_utf8(mine)};
        }
    }
    const auto lock = spool / "leader.lock";
    const auto poll = std::chrono::milliseconds(25);
    for (;;) {
        if (create_exclusive(lock)) {
            break;
        }
        // Another process collects. Wait until it lets the lock go; then stop when it took the items.
        const auto start = std::chrono::steady_clock::now();
        while (std::filesystem::exists(lock, ec)) {
            std::this_thread::sleep_for(poll);
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(30)) {
                std::filesystem::remove(lock, ec);  // A process that stopped left the lock.
            }
        }
        if (!std::filesystem::exists(mine, ec)) {
            return std::optional<std::vector<std::filesystem::path>>{};
        }
    }
    // This process collects: wait until no new item files come for the quiet time.
    usize seen = spool_files(spool).size();
    for (;;) {
        std::this_thread::sleep_for(quiet);
        const usize now = spool_files(spool).size();
        if (now == seen) {
            break;
        }
        seen = now;
    }
    std::vector<std::filesystem::path> all;
    for (const auto& f : spool_files(spool)) {
        std::istringstream text(read_text(f));
        std::filesystem::remove(f, ec);
        for (std::string line; std::getline(text, line);) {
            if (!line.empty()) {
                const auto p = path_from_utf8(line);
                if (std::find(all.begin(), all.end(), p) == all.end()) {
                    all.push_back(p);
                }
            }
        }
    }
    std::filesystem::remove(lock, ec);
    std::sort(all.begin(), all.end());
    return std::optional<std::vector<std::filesystem::path>>{std::move(all)};
}

/// Uses a folder in the temporary folder of the system, with the user id on POSIX systems.
std::filesystem::path default_gather_spool() {
    std::error_code ec;
    auto temp = std::filesystem::temp_directory_path(ec);
    std::string name = "deckcast-dub-gather";
#ifndef _WIN32
    name += "-" + std::to_string(static_cast<unsigned long>(getuid()));  // /tmp is shared by all users.
#endif
    return (ec ? std::filesystem::path(".") : temp) / name;
}

}  // namespace dc::dub
