// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/raw_capture.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/dub/capture_copy.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>

namespace dc::dub {

namespace {

/// Gives a number with one digit after the point.
std::string one_digit(f64 value) {
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.1f", value);
    return text.data();
}

}  // namespace

/// Adds the extensions of plain samples and FLAC files to those of analog::is_rf_file().
bool is_raw_capture(const std::filesystem::path& file) {
    constexpr std::array<std::string_view, 5> kShared{".flac", ".s16", ".u16", ".s8", ".u8"};
    return analog::is_rf_file(file) ||
           std::find(kShared.begin(), kShared.end(), lower_extension(file)) != kShared.end();
}

/// The length comes from the number of samples in the header or from the size of the file.
Result<RawCaptureInfo> examine_raw_capture(const std::filesystem::path& file, f64 rate) {
    auto source = analog::open_rf_source(file, rate);
    if (!source.ok()) {
        return source.error();
    }
    auto facts = analog::examine_rf(*source.value());
    if (!facts.ok()) {
        return facts.error();
    }
    const f64 used = source.value()->sample_rate();
    return RawCaptureInfo{facts.value(), used, static_cast<f64>(source.value()->samples()) / used};
}

/// The decoder does the work. This function gives its report as text.
Result<RawDecodeReport> decode_raw_capture(const std::filesystem::path& file, const RawDecodeSettings& settings,
                                           const JobControl& control) {
    if (lower_extension(settings.video) != ".tbc") {
        return fail(ErrorCode::invalid_argument, "The output file of a decode needs the extension .tbc");
    }
    auto source = analog::open_rf_source(file, settings.rate);
    if (!source.ok()) {
        return source.error();
    }
    analog::RfDecodeOptions options = settings.disc;
    options.decoder = "DeckCast Dub";
    std::filesystem::path base = settings.video;
    auto decoded = analog::RfDecode(*source.value(), base.replace_extension(), std::move(options)).run(control);
    if (!decoded.ok()) {
        return decoded.error();
    }
    const analog::RfDecodeReport& set = decoded.value();
    RawDecodeReport out;
    out.video = set.video;
    out.summary = std::string(analog::to_string(set.medium)) + " " + analog::to_string(set.system) + ", " +
                  std::to_string(set.fields / 2) + " frames, " + (set.digital ? "digital track, " : "") + "noise " +
                  one_digit(set.noise_db) + " dB, " + std::to_string(set.dropouts) +
                  (set.dropouts == 1 ? " dropout" : " dropouts");
    if (set.lost_fields > 0) {
        out.warnings.push_back("Fields without a readable start: " + std::to_string(set.lost_fields) +
                               ". Their pictures can be in the wrong place.");
    }
    return out;
}

/// Gives the same names as describe_capture() where the fact is the same.
std::vector<std::pair<std::string, std::string>> describe_raw_capture(const RawCaptureInfo& info) {
    std::vector<std::pair<std::string, std::string>> out;
    out.emplace_back("Source", info.decodable() ? std::string(analog::to_string(info.facts.medium)) + ", raw capture"
                                                : "Raw capture without a known signal");
    if (info.decodable()) {
        out.emplace_back("System", analog::to_string(info.facts.system));
    }
    if (info.seconds > 0.0) {
        out.emplace_back("Length", capture_time(info.seconds));
    }
    out.emplace_back("Sample rate", one_digit(info.rate / 1.0e6) + " MHz");
    if (info.decodable() && info.facts.medium == analog::RfMedium::laserdisc) {
        out.emplace_back("Digital track", info.facts.digital ? "Yes" : "No signal");
    }
    return out;
}

}  // namespace dc::dub
