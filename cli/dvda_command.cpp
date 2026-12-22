// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dvda_command.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/dvd_audio.hpp>

#include <charconv>
#include <cstdio>
#include <optional>
#include <string_view>

namespace dc::dub::cli {
namespace {

/// Prints a message on the error stream.
void say(const std::string& text) {
    std::fprintf(stderr, "deckcast-dub-cli: %s\n", text.c_str());
}

/// Reads a whole number from text, or gives no value.
std::optional<u32> to_number(std::string_view text) {
    u32 n = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (ec != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return n;
}

/// One group of the command line: its files and the format fields that the options set.
struct GroupArgs {
    std::vector<std::filesystem::path> files;  ///< The files.
    std::optional<u32> rate;                   ///< --rate.
    std::optional<u32> bits;                   ///< --bits.
    std::optional<u32> channels;               ///< --channels.
};

}  // namespace

/// Reads the folder, the groups and the options, fills the format of each group from its first file, then makes the
/// disc and prints the files and the image.
int run_dvda(const std::vector<std::string>& args) {
    if (args.empty() || args.front().starts_with("-")) {
        say("dvda needs the output folder");
        return 1;
    }
    DvdAudioSettings settings;
    settings.output_dir = path_from_utf8(args.front());
    std::vector<GroupArgs> groups(1);
    for (usize i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        const bool has_value = i + 1 < args.size();
        if (a == "--group") {
            groups.emplace_back();
        } else if (a == "--overwrite") {
            settings.overwrite = true;
        } else if ((a == "--iso" || a == "--label" || a == "--rate" || a == "--bits" || a == "--channels") &&
                   !has_value) {
            say(a + " needs a value");
            return 1;
        } else if (a == "--iso") {
            settings.iso = path_from_utf8(args[++i]);
        } else if (a == "--label") {
            settings.label = args[++i];
        } else if (a == "--rate" || a == "--bits" || a == "--channels") {
            const auto n = to_number(args[++i]);
            if (!n) {
                say(a + " needs a number");
                return 1;
            }
            (a == "--rate" ? groups.back().rate : a == "--bits" ? groups.back().bits : groups.back().channels) = *n;
        } else if (a.starts_with("-")) {
            say("dvda does not know the option " + a);
            return 1;
        } else {
            groups.back().files.push_back(path_from_utf8(a));
        }
    }
    std::vector<DvdAudioGroupInput> inputs;
    for (const auto& g : groups) {
        if (g.files.empty()) {
            say("each group of dvda needs at least one file");
            return 1;
        }
        auto format = suggest_dvd_audio_format(g.files.front());
        if (!format.ok()) {
            say(path_to_utf8(g.files.front()) + ": " + format.error().message);
            return 1;
        }
        DvdAudioGroupInput input{format.value(), {}};
        input.format.sample_rate = g.rate.value_or(input.format.sample_rate);
        input.format.bits = g.bits.value_or(input.format.bits);
        input.format.channels = g.channels.value_or(input.format.channels);
        for (const auto& f : g.files) {
            input.tracks.push_back({f, path_to_utf8(f.stem())});
        }
        inputs.push_back(std::move(input));
    }
    auto made = make_dvd_audio(inputs, settings);
    if (!made.ok()) {
        say(made.error().message);
        return 1;
    }
    const auto& r = made.value();
    for (usize g = 0; g < inputs.size(); ++g) {
        const auto& f = inputs[g].format;
        std::printf("Group %zu: %u Hz, %u bits, %u channel(s), %zu track(s)\n", g + 1, f.sample_rate, f.bits,
                    f.channels, inputs[g].tracks.size());
    }
    for (const auto& f : r.folder.files) {
        std::printf("%s  %llu sectors\n", f.name.c_str(), static_cast<unsigned long long>(f.sectors));
    }
    if (r.clipped > 0) {
        std::printf("Clipped samples: %llu\n", static_cast<unsigned long long>(r.clipped));
    }
    if (r.iso) {
        std::printf("Image: %s (%llu sectors)\n", path_to_utf8(*r.iso).c_str(),
                    static_cast<unsigned long long>(r.iso_sectors));
    }
    return 0;
}

}  // namespace dc::dub::cli
