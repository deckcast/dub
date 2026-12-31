// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/dub/image_formats.hpp>
#include <deckcast/fs/archive.hpp>

#include <algorithm>
#include <array>
#include <cctype>

namespace dc::dub {

namespace {

/// The extensions: the containers with a descriptor, the plain and raw sector files, then the containers that dc_fs
/// reads from their sectors.
constexpr std::array<const char*, 62> kExtensions{
    ".cue",   ".ccd",  ".mds", ".nrg", ".cdi",   ".gdi",   ".iso",   ".toast", ".cdr",  ".dmg",  ".img",
    ".bin",   ".tao",  ".dao", ".raw", ".2352",  ".2448",  ".b5t",   ".b5i",   ".b6t",  ".b6i",  ".pdi",
    ".gi",    ".c2d",  ".cif", ".vc4", ".p01",   ".pxi",   ".fcd",   ".gcd",   ".rmg",  ".mdf",  ".cso",
    ".zso",   ".jso",  ".dax", ".isz", ".gz",    ".bz2",   ".zip",   ".vhd",   ".vhdx", ".vmdk", ".vdi",
    ".qcow2", ".qcow", ".ibp", ".ibq", ".ibdat", ".ibadr", ".scram", ".scrap", ".scm",  ".gcm",  ".gcz",
    ".wbfs",  ".ciso", ".wux", ".wud", ".wia",   ".rvz",   ".chd",
};

}  // namespace

/// The fixed list.
std::span<const char* const> disc_image_extensions() noexcept {
    return kExtensions;
}

/// Compares the lower-case extension with the list.
bool is_disc_image_file(const std::filesystem::path& file) {
    std::string ext = lower_extension(file);
    return std::any_of(kExtensions.begin(), kExtensions.end(), [&](const char* e) { return ext == e; });
}

/// "*" before each extension.
std::vector<std::string> disc_image_patterns() {
    std::vector<std::string> patterns;
    patterns.reserve(kExtensions.size());
    for (const char* e : kExtensions) {
        patterns.push_back(std::string("*") + e);
    }
    return patterns;
}

/// Compares the end of the lower-case name with each archive extension, so ".tar.gz" matches too.
bool is_archive_file(const std::filesystem::path& file) {
    std::string name = text::ascii_lower(path_to_utf8(file.filename()));
    const auto& extensions = fs::archive_extensions();
    return std::any_of(extensions.begin(), extensions.end(),
                       [&](const std::string& e) { return name.size() > e.size() && name.ends_with(e); });
}

/// "*" before each archive extension.
std::vector<std::string> archive_patterns() {
    std::vector<std::string> patterns;
    for (const auto& e : fs::archive_extensions()) {
        patterns.push_back("*" + e);
    }
    return patterns;
}

/// The note of DiscLayout::estimated.
std::string layout_note(const fs::DiscLayout& layout) {
    return layout.estimated ? "track layout estimated from the sectors" : std::string();
}

/// Joins the facts that the disc has.
std::string describe_console(const fs::ConsoleDiscInfo& console) {
    if (!console.known()) {
        return {};
    }
    std::string text = fs::to_string(console.system);
    for (const auto* part : {&console.title, &console.product, &console.region}) {
        if (!part->empty()) {
            text += " · " + *part;
        }
    }
    return text;
}

/// Names the keys of each console.
std::string missing_keys_text(fs::ConsoleSystem system) {
    std::string keys = "the key";
    switch (system) {
        case fs::ConsoleSystem::wii: keys = "the common key of the Wii"; break;
        case fs::ConsoleSystem::wii_u: keys = "the common key of the Wii U and the key of this disc"; break;
        case fs::ConsoleSystem::playstation3: keys = "the key of this disc"; break;
        default: break;
    }
    return "Dub has no keys. To read the encrypted files, give a file with " + keys + ".";
}

}  // namespace dc::dub
