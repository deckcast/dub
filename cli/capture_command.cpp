// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "capture_command.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/capture_copy.hpp>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <optional>
#include <string_view>
#include <utility>

namespace dc::dub::cli {
namespace {

/// The arguments of the command.
struct CaptureArgs {
    std::string action;              ///< info, chapters or export.
    std::filesystem::path capture;   ///< The capture.
    CaptureExportSettings settings;  ///< The settings of the export.
    std::optional<u32> picture;      ///< --picture: the picture number of the first frame.
    bool digital{false};             ///< --digital: the digital sound, and not an analogue sound.
    bool quiet{false};               ///< --quiet: no progress.
};

/// Prints a message on the error stream. Gives the exit code of a failure.
int failed(const std::string& text) {
    std::fprintf(stderr, "deckcast-dub-cli: %s\n", text.c_str());
    return 1;
}

/// Reads a whole number from text, or gives no value.
template <typename T>
std::optional<T> to_number(std::string_view text) {
    T n = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (ec != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return n;
}

/// Reads the options after the files.
/// @param args  The arguments.
/// @param at    The index of the first option.
/// @param out   Gets the options.
Result<void> read_options(const std::vector<std::string>& args, usize at, CaptureArgs& out) {
    CaptureExportSettings& settings = out.settings;
    for (; at < args.size(); ++at) {
        const std::string& a = args[at];
        if (a == "--overwrite") {
            settings.overwrite = true;
        } else if (a == "--quiet") {
            out.quiet = true;
        } else if (a == "--no-colour" || a == "--no-color") {
            settings.colour = false;
        } else if (a == "--no-sound") {
            settings.sound = false;
        } else if (a == "--digital") {
            out.digital = true;
        } else if (a == "--first" || a == "--count" || a == "--picture" || a == "--sound") {
            const auto n = at + 1 < args.size() ? to_number<u64>(args[at + 1]) : std::nullopt;
            if (!n || ((a == "--count" || a == "--first") && *n == 0) || (a == "--sound" && (*n == 0 || *n > 64)) ||
                (a == "--picture" && *n > 99'999)) {
                return fail(ErrorCode::invalid_argument, a + " needs a number");
            }
            ++at;
            if (a == "--first") {
                settings.range.first = *n - 1;  // The user counts from 1.
            } else if (a == "--count") {
                settings.range.count = *n;
            } else if (a == "--picture") {
                out.picture = static_cast<u32>(*n);
            } else {
                settings.sound_index = static_cast<usize>(*n - 1);
            }
        } else {
            return fail(ErrorCode::invalid_argument, "capture does not know the option " + a);
        }
    }
    return {};
}

/// Reads all the arguments and selects the output from the extension of the file.
Result<CaptureArgs> read_args(const std::vector<std::string>& args) {
    CaptureArgs out;
    if (args.empty() || (args[0] != "info" && args[0] != "chapters" && args[0] != "export")) {
        return fail(ErrorCode::invalid_argument, "capture takes info, chapters or export");
    }
    out.action = args[0];
    const usize files = out.action == "export" ? 2 : 1;
    if (args.size() < 1 + files || args[1].starts_with("-") || args[files].starts_with("-")) {
        return fail(
            ErrorCode::invalid_argument,
            "capture " + out.action + (files == 2 ? " needs the capture and the output file" : " needs the capture"));
    }
    out.capture = path_from_utf8(args[1]);
    if (auto read = read_options(args, 1 + files, out); !read.ok()) {
        return read.error();
    }
    if (files == 2) {
        out.settings.file = path_from_utf8(args[2]);
        const auto outputs = capture_outputs(out.settings.file);
        if (outputs.empty()) {
            return fail(ErrorCode::invalid_argument,
                        "The output file needs the extension .mkv, .mov, .png, .tiff, .wav, .flac or .cue");
        }
        out.settings.output = out.digital ? outputs.back() : outputs.front();
        if (out.digital && out.settings.output != CaptureOutput::digital_sound) {
            return fail(ErrorCode::invalid_argument, "--digital needs a .wav or .flac file");
        }
    }
    return out;
}

/// Prints the facts of a capture, with the codes of its first frame.
int show_info(CaptureViewer& capture) {
    for (const auto& [name, text] : describe_capture(capture)) {
        std::printf("%-18s %s\n", (name + ":").c_str(), text.c_str());
    }
    auto frame = capture.frame(0);
    if (!frame.ok()) {
        return failed(frame.error().message);
    }
    const std::string codes = describe_disc_codes(frame.value().codes);
    std::printf("%-18s %s%s%s\n", "First frame:", frame.value().colour.colour ? "colour" : "grey",
                codes.empty() ? "" : ", ", codes.c_str());
    return 0;
}

/// Prints the first frame of each chapter.
int show_chapters(CaptureViewer& capture, const JobControl& control) {
    auto chapters = capture.chapters(control);
    if (!chapters.ok()) {
        return failed(chapters.error().message);
    }
    if (chapters.value().empty()) {
        std::printf("The capture has no chapters\n");
    }
    const f64 rate = static_cast<f64>(capture.info().frames) / std::max(capture.seconds(), 1.0e-9);
    for (const CaptureChapter& chapter : chapters.value()) {
        std::printf("Chapter %2u  frame %llu  %s\n", chapter.number, static_cast<unsigned long long>(chapter.frame + 1),
                    capture_time(static_cast<f64>(chapter.frame) / rate).c_str());
    }
    return 0;
}

}  // namespace

/// Reads the arguments, then runs the action.
int run_capture(const std::vector<std::string>& args, const std::atomic<bool>* cancel) {
    auto read = read_args(args);
    if (!read.ok()) {
        return failed(read.error().message);
    }
    CaptureArgs a = std::move(read).value();
    if (a.action != "export" || a.picture) {
        auto viewer = CaptureViewer::open(a.capture);
        if (!viewer.ok()) {
            return failed(viewer.error().message);
        }
        const JobControl control({}, cancel);
        if (a.action == "info") {
            return show_info(*viewer.value());
        }
        if (a.action == "chapters") {
            return show_chapters(*viewer.value(), control);
        }
        auto found = viewer.value()->find_picture(*a.picture, control);
        if (!found.ok()) {
            return failed(found.error().message);
        }
        a.settings.range.first = found.value();
    }
    JobControl::Listener progress;
    if (!a.quiet) {
        /// Prints the part done on one line of the error stream.
        progress = [last = -1](std::string_view, f64 fraction) mutable {
            const int percent = static_cast<int>(fraction * 100.0);
            if (percent != last) {
                last = percent;
                std::fprintf(stderr, "\r%3d%%", percent);
            }
        };
    }
    auto report = export_capture(a.capture, a.settings, JobControl(progress, cancel));
    if (!a.quiet) {
        std::fprintf(stderr, "\n");
    }
    if (!report.ok()) {
        return failed(report.error().message);
    }
    std::printf("%s\n%s\n", path_to_utf8(a.settings.file).c_str(), report.value().summary.c_str());
    for (const std::string& warning : report.value().warnings) {
        std::fprintf(stderr, "warning: %s\n", warning.c_str());
    }
    return report.value().warnings.empty() ? 0 : 2;
}

}  // namespace dc::dub::cli
