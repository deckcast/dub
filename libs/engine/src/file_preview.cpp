// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/file_preview.hpp"

#include <deckcast/formats/emu_bank.hpp>
#include <deckcast/formats/synth_sysex.hpp>
#include <deckcast/formats/sysex.hpp>
#include <deckcast/formats/wav.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace dc::dub {

namespace {

/// The bytes that preview_kind() looks at.
constexpr usize kHeadBytes = 64;

/// The replacement character U+FFFD in UTF-8.
constexpr std::string_view kReplacement = "\xEF\xBF\xBD";

/// Tells if the bytes start with a text.
bool starts_with(std::span<const u8> bytes, std::string_view text, usize at = 0) {
    return bytes.size() >= at + text.size() && std::memcmp(bytes.data() + at, text.data(), text.size()) == 0;
}

/// Gives the extension of a name in lower case, without the dot, or an empty text.
std::string extension(std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || name.find('/', dot) != std::string_view::npos) {
        return {};
    }
    std::string ext(name.substr(dot + 1));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    return ext;
}

/// Gives the length of the UTF-8 sequence at the start of the bytes, or 0 when it is not valid.
usize utf8_length(std::span<const u8> b) {
    const u8 c = b[0];
    usize n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
    if (n == 0 || n > b.size() || (n == 2 && c < 0xC2) || (n == 4 && c > 0xF4)) {
        return 0;
    }
    for (usize i = 1; i < n; ++i) {
        if ((b[i] & 0xC0) != 0x80) {
            return 0;
        }
    }
    // No overlong 3- and 4-byte forms, no surrogates and nothing above U+10FFFF.
    if ((n == 3 && c == 0xE0 && b[1] < 0xA0) || (n == 3 && c == 0xED && b[1] >= 0xA0) ||
        (n == 4 && c == 0xF0 && b[1] < 0x90) || (n == 4 && c == 0xF4 && b[1] >= 0x90)) {
        return 0;
    }
    return n;
}

/// Tells if the bytes look like text: valid UTF-8 (a cut sequence at the end counts), and no NUL or other control
/// characters than tab, LF, CR and form feed.
bool looks_like_text(std::span<const u8> bytes) {
    if (bytes.empty()) {
        return false;
    }
    for (usize i = 0; i < bytes.size();) {
        const u8 c = bytes[i];
        if (c < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != '\f') {
            return false;
        }
        const usize n = utf8_length(bytes.subspan(i));
        if (n == 0) {
            return bytes.size() - i < 4 && c >= 0xC2;  // A sequence that the read cut.
        }
        i += n;
    }
    return true;
}

/// Tells if the bytes start with an MPEG audio frame header: 11 sync bits, a valid version, layer, bit rate and rate.
bool mpeg_audio_frame(std::span<const u8> b) {
    return b.size() >= 4 && b[0] == 0xFF && (b[1] & 0xE0) == 0xE0 && ((b[1] >> 3U) & 3U) != 1 &&
           ((b[1] >> 1U) & 3U) != 0 && (b[2] >> 4U) != 0x0F && ((b[2] >> 2U) & 3U) != 3;
}

}  // namespace

/// Names the kind for the window.
const char* to_string(PreviewKind kind) noexcept {
    switch (kind) {
        case PreviewKind::audio: return "Audio";
        case PreviewKind::picture: return "Picture";
        case PreviewKind::text: return "Text";
        case PreviewKind::presets: return "Presets";
        case PreviewKind::bank: return "Bank";
        case PreviewKind::bytes: break;
    }
    return "Bytes";
}

/// Checks the magic numbers of the picture and audio formats, then the extension, then the text test.
PreviewKind preview_kind(std::string_view name, std::span<const u8> head) {
    // An E-mu preset dump (F0h, the E-mu ID 18h, the product, the device and the command 01h), a Roland, Korg or
    // Yamaha message, or a Sample Dump Standard message (7Eh).
    if (head.size() >= 5 && head[0] == 0xF0 &&
        ((head[1] == 0x18 && head[4] == 0x01) || head[1] == 0x41 || head[1] == 0x42 || head[1] == 0x43 ||
         head[1] == 0x7E)) {
        return PreviewKind::presets;
    }
    // Any other SysEx file, by its extension.
    if (head.size() >= 2 && head[0] == 0xF0 && head[1] < 0x80 &&
        (extension(name) == "syx" || extension(name) == "emu")) {
        return PreviewKind::presets;
    }
    // An E4 bank, or an Emulator X bank or sample file: an IFF FORM of type "E4B0" or "E5B0".
    if (starts_with(head, "FORM") && (starts_with(head, "E4B0", 8) || starts_with(head, "E5B0", 8))) {
        return PreviewKind::bank;
    }
    if (starts_with(head, "\xFF\xD8\xFF") || starts_with(head, "\x89PNG\r\n\x1A\n")) {
        return PreviewKind::picture;
    }
    if ((starts_with(head, "RIFF") && starts_with(head, "WAVE", 8)) || starts_with(head, "RF64") ||
        (starts_with(head, "FORM") && (starts_with(head, "AIFF", 8) || starts_with(head, "AIFC", 8))) ||
        starts_with(head, "fLaC") || starts_with(head, "OggS") || starts_with(head, "ID3") ||
        starts_with(head, "MAC ") || starts_with(head, "wvpk") || starts_with(head, ".snd") ||
        (starts_with(head, "ftyp", 4) && (starts_with(head, "M4A ", 8) || starts_with(head, "M4B ", 8))) ||
        mpeg_audio_frame(head)) {
        return PreviewKind::audio;
    }
    static constexpr std::array<std::string_view, 12> kAudio{"wav", "aif",  "aiff", "flac", "mp3", "mp2",
                                                             "ogg", "opus", "m4a",  "wma",  "ape", "wv"};
    const std::string ext = extension(name);
    if (std::find(kAudio.begin(), kAudio.end(), ext) != kAudio.end() && !looks_like_text(head)) {
        return PreviewKind::audio;
    }
    return looks_like_text(head) ? PreviewKind::text : PreviewKind::bytes;
}

/// Reads the head, finds the kind and reads the rest that the kind needs.
Result<PreviewData> read_preview(std::string_view name, u64 size, const PreviewReader& read,
                                 const PreviewLimits& limits) {
    PreviewData out;
    out.size = size;
    /// Reads count bytes from the start of the file into out.bytes; a short file gives fewer.
    const auto read_start = [&](u64 count) -> Result<void> {
        out.bytes.resize(static_cast<usize>(std::min(count, size)));
        usize done = 0;
        while (done < out.bytes.size()) {
            auto n = read(done, std::span<u8>(out.bytes).subspan(done));
            if (!n.ok()) {
                return n.error();
            }
            if (n.value() == 0) {
                break;
            }
            done += n.value();
        }
        out.bytes.resize(done);
        return {};
    };
    if (auto r = read_start(kHeadBytes); !r.ok()) {
        return r.error();
    }
    out.kind = preview_kind(name, out.bytes);
    u64 limit = limits.dump_bytes;
    if (out.kind == PreviewKind::audio || out.kind == PreviewKind::picture) {
        limit = out.kind == PreviewKind::audio ? limits.audio_bytes : limits.picture_bytes;
        if (size > limit) {
            out.kind = PreviewKind::bytes;
            limit = limits.dump_bytes;
        }
    } else if (out.kind == PreviewKind::text) {
        limit = limits.text_bytes;
    } else if (out.kind == PreviewKind::presets) {
        limit = limits.presets_bytes;
        if (size > limit) {
            out.kind = PreviewKind::bytes;
            limit = limits.dump_bytes;
        }
    } else if (out.kind == PreviewKind::bank) {
        limit = limits.bank_bytes;
    }
    if (auto r = read_start(limit); !r.ok()) {
        return r.error();
    }
    out.truncated = out.bytes.size() < size;
    return out;
}

/// Reads the TOC, writes a line for each preset and sample, and makes a WAV file of the first sample in the bytes.
Result<BankList> preview_bank(std::span<const u8> bytes) {
    auto bank = formats::read_emu_bank(bytes);
    if (!bank.ok()) {
        return bank.error();
    }
    BankList out;
    for (const auto& item : bank.value().items) {
        const auto kind = formats::emu_item_kind(item.type);
        const bool preset = kind == formats::EmuItemKind::preset;
        if (kind == formats::EmuItemKind::other) {
            continue;
        }
        char line[200];
        std::snprintf(line, sizeof line, "%s %03u  %s", preset ? "Preset" : "Sample", item.number, item.name.c_str());
        out.text += line;
        if (preset) {
            ++out.presets;
        } else if (kind == formats::EmuItemKind::sample_link) {
            // The sample of an Emulator X bank is a file of the SamplePool folder.
            ++out.samples;
            out.text += "  · in SamplePool";
        } else {
            ++out.samples;
            if (auto info = formats::emu_sample_info(bytes, item); info.ok()) {
                const auto& v = info.value();
                const double seconds = v.sample_rate > 0 ? static_cast<double>(v.frames) / v.sample_rate : 0.0;
                std::snprintf(line, sizeof line, "  · %.1f kHz · %s · %.2f s%s", v.sample_rate / 1000.0,
                              v.channels == 2 ? "stereo" : "mono", seconds, v.loop ? " · loop" : "");
                out.text += line;
                if (out.first_sample_wav.empty()) {
                    auto audio = formats::decode_emu_sample(bytes, item);
                    auto wav = audio.ok() ? formats::encode_wav(audio.value(), formats::SampleFormat::int16)
                                          : Result<std::vector<std::byte>>(audio.error());
                    if (wav.ok()) {
                        const auto* p = reinterpret_cast<const u8*>(wav.value().data());
                        out.first_sample_wav.assign(p, p + wav.value().size());
                        out.first_sample_name = item.name;
                    }
                }
            }
        }
        out.text += '\n';
    }
    return out;
}

/// Reads the items of the SysEx file and writes a line for each one; decodes the first sample dump for the play button.
Result<PresetList> preview_presets(std::span<const u8> bytes) {
    auto items = formats::read_sysex_items(bytes);
    if (!items.ok()) {
        return items.error();
    }
    auto samples = formats::read_sds_samples(bytes);
    PresetList out;
    out.count = items.value().size();
    out.product = "SysEx";
    if (!items.value().empty()) {
        const auto& first = items.value().front();
        out.product = first.model.empty() ? first.maker : first.maker + " " + first.model;
        out.unit = first.kind == "preset"        ? "presets"
                   : first.kind == "voice"       ? "voices"
                   : first.kind == "program"     ? "programs"
                   : first.kind == "combination" ? "combinations"
                   : first.kind == "sample"      ? "samples"
                                                 : "messages";
    }
    usize sample_index = 0;
    for (const auto& item : items.value()) {
        char line[160];
        if (item.kind == "sample" && samples.ok() && sample_index < samples.value().size()) {
            const auto& s = samples.value()[sample_index++];
            const double seconds = s.sample_rate() > 0 ? static_cast<double>(s.frames) / s.sample_rate() : 0.0;
            std::snprintf(line, sizeof line, "Sample %03u  · %.1f kHz · %u-bit · %.2f s%s%s", s.number,
                          s.sample_rate() / 1000.0, s.bits, seconds, s.loop_type == 0x7F ? "" : " · loop",
                          s.bad_packets > 0 ? " · bad packets" : "");
            out.text += line;
            if (out.first_sample_wav.empty() && s.frames > 0) {
                auto wav = formats::encode_wav(s.audio, formats::SampleFormat::int16);
                if (wav.ok()) {
                    const auto* p = reinterpret_cast<const u8*>(wav.value().data());
                    out.first_sample_wav.assign(p, p + wav.value().size());
                    out.first_sample_name = "Sample " + std::to_string(s.number);
                }
            }
        } else if (!item.name.empty() && (item.kind == "voice" || item.kind == "preset" || item.kind == "program" ||
                                          item.kind == "combination")) {
            std::snprintf(line, sizeof line, "%03u  ", item.number);
            out.text += line;
            out.text += item.name;
        } else {
            out.text += item.maker;
            if (!item.model.empty()) {
                out.text += " " + item.model;
            }
            out.text += " · " + item.kind;
            if (item.address != 0) {
                std::snprintf(line, sizeof line, " · address %06Xh", item.address);
                out.text += line;
            }
            if (!item.name.empty()) {
                out.text += " · " + item.name;
            }
        }
        if (!item.checksum_ok) {
            out.text += "  (bad checksum)";
            ++out.bad_checksums;
        }
        out.text += '\n';
    }
    return out;
}

/// Copies valid UTF-8 and puts U+FFFD for each bad byte.
std::string preview_text(std::span<const u8> bytes) {
    std::string out;
    out.reserve(bytes.size());
    usize i = bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF ? 3 : 0;
    while (i < bytes.size()) {
        const u8 c = bytes[i];
        if (c == '\r') {
            out += '\n';
            i += i + 1 < bytes.size() && bytes[i + 1] == '\n' ? usize{2} : usize{1};
            continue;
        }
        if ((c < 0x20 && c != '\t' && c != '\n') || c == 0x7F) {
            out += kReplacement;
            ++i;
            continue;
        }
        const usize n = utf8_length(bytes.subspan(i));
        if (n == 0) {
            out += kReplacement;
            ++i;
            continue;
        }
        out.append(reinterpret_cast<const char*>(bytes.data() + i), n);
        i += n;
    }
    return out;
}

}  // namespace dc::dub
