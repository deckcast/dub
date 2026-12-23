// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dvda_command.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/dvd_audio.hpp>
#include <deckcast/dvd/dvd_audio_channels.hpp>

#include <array>
#include <charconv>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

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
    std::vector<std::filesystem::path> files;       ///< The files.
    std::optional<u32> rate;                        ///< --rate.
    std::optional<u32> bits;                        ///< --bits.
    std::optional<u32> channels;                    ///< --channels.
    std::optional<u8> layout;                       ///< --layout, as a channel assignment code.
    std::optional<u32> rate2;                       ///< --rate2.
    std::optional<u32> bits2;                       ///< --bits2.
    std::optional<dvd::DvdAudioSampleOrder> order;  ///< --order.
};

/// Reads a --layout value: a channel assignment code (0 to 20) or a name (mono, stereo, 2.1, 3.0, quad, 4.1, 5.0,
/// 5.1), or gives no value.
std::optional<u8> to_layout(std::string_view text) {
    constexpr std::array<std::pair<std::string_view, u32>, 8> kNames{
        {{"mono", 0}, {"stereo", 1}, {"2.1", 4}, {"3.0", 7}, {"quad", 3}, {"4.1", 6}, {"5.0", 14}, {"5.1", 17}}};
    for (const auto& [name, code] : kNames) {
        if (text == name) {
            return static_cast<u8>(code);
        }
    }
    const auto n = to_number(text);
    if (!n || *n >= dvd::channel_assignments().size()) {
        return std::nullopt;
    }
    return static_cast<u8>(*n);
}

/// Gives the speakers of a format as text, for example "L R C | LFE Ls Rs".
std::string layout_text(const dvd::DvdAudioFormat& f) {
    if (!f.assignment) {
        return f.channels == 1 ? "C" : "L R";
    }
    const auto a = dvd::channel_assignment(*f.assignment);
    std::string out;
    for (const auto s : a->group1) {
        out += std::string(out.empty() ? "" : " ") + dvd::speaker_name(s);
    }
    out += " |";
    for (const auto s : a->group2) {
        out += std::string(" ") + dvd::speaker_name(s);
    }
    return out;
}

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
        } else if ((a == "--iso" || a == "--label" || a == "--rate" || a == "--bits" || a == "--channels" ||
                    a == "--layout" || a == "--rate2" || a == "--bits2" || a == "--order") &&
                   !has_value) {
            say(a + " needs a value");
            return 1;
        } else if (a == "--iso") {
            settings.iso = path_from_utf8(args[++i]);
        } else if (a == "--label") {
            settings.label = args[++i];
        } else if (a == "--order") {
            const std::string& v = args[++i];
            if (v != "dvda-author" && v != "groups") {
                say("--order needs dvda-author or groups");
                return 1;
            }
            groups.back().order =
                v == "groups" ? dvd::DvdAudioSampleOrder::channel_groups : dvd::DvdAudioSampleOrder::dvda_author;
        } else if (a == "--layout") {
            const auto code = to_layout(args[++i]);
            if (!code) {
                say("--layout needs a code from 0 to 20 or mono, stereo, 2.1, 3.0, quad, 4.1, 5.0 or 5.1");
                return 1;
            }
            groups.back().layout = code;
        } else if (a == "--rate" || a == "--bits" || a == "--channels" || a == "--rate2" || a == "--bits2") {
            const auto n = to_number(args[++i]);
            if (!n) {
                say(a + " needs a number");
                return 1;
            }
            auto& g = groups.back();
            (a == "--rate"       ? g.rate
             : a == "--bits"     ? g.bits
             : a == "--channels" ? g.channels
             : a == "--rate2"    ? g.rate2
                                 : g.bits2) = *n;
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
        if (g.channels) {
            input.format = {input.format.sample_rate, input.format.bits, *g.channels};
        }
        if (g.layout) {
            const auto a = dvd::channel_assignment(*g.layout);
            input.format.channels = static_cast<u32>(a->group1.size() + a->group2.size());
            input.format.assignment = *g.layout <= 1 ? std::nullopt : std::optional<u8>(*g.layout);
            if (input.format.assignment != format.value().assignment) {
                input.format.sample_rate2 = 0;
                input.format.bits2 = 0;
            }
        }
        if (g.rate || g.bits) {
            // A new rate or size for group 1: group 2 follows it unless --rate2 or --bits2 says otherwise.
            input.format.sample_rate2 = 0;
            input.format.bits2 = 0;
        }
        input.format.sample_rate2 = g.rate2.value_or(input.format.sample_rate2);
        input.format.bits2 = g.bits2.value_or(input.format.bits2);
        input.format.sample_order = g.order.value_or(input.format.sample_order);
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
        std::printf("Group %zu: %u Hz, %u bits, %u channel(s) (%s), %zu track(s)\n", g + 1, f.sample_rate, f.bits,
                    f.channels, layout_text(f).c_str(), inputs[g].tracks.size());
        if (f.sample_rate2 != 0 || f.bits2 != 0) {
            std::printf("  Channel group 2: %u Hz, %u bits\n", f.sample_rate2 != 0 ? f.sample_rate2 : f.sample_rate,
                        f.bits2 != 0 ? f.bits2 : f.bits);
        }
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
