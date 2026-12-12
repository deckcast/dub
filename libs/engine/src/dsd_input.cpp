// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/dsd_input.hpp"

#include <deckcast/dsp/dsd.hpp>
#include <deckcast/dsp/dst.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/media/decoder.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <span>

namespace dc::dub {

namespace {

/// The bytes of each channel that one conversion step takes, so that a cancel stops quickly.
constexpr usize kStepBytes = 64 * 1024;

/// Reads a whole file. It fails with not_found when the file does not open.
Result<std::vector<std::byte>> read_bytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + file.string());
    }
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return fail(ErrorCode::io, "Cannot read " + file.string());
    }
    std::vector<std::byte> bytes(raw.size());
    std::transform(raw.begin(), raw.end(), bytes.begin(), [](char c) { return static_cast<std::byte>(c); });
    return bytes;
}

/// Decodes the DST frames of a DSDIFF file to plain DSD, one vector for each channel. A frame
/// that does not decode becomes DSD silence and is counted.
Result<formats::DsdAudio> decode_dst_file(std::span<const std::byte> bytes, const formats::DsdInfo& info,
                                          u32& bad_frames, const std::atomic<bool>* cancel) {
    auto frames = formats::read_dst_frames(bytes);
    if (!frames.ok()) {
        return frames.error();
    }
    const u32 frame_bytes = static_cast<u32>(formats::sacd_frame_samples(info.sample_rate) / 8);
    dsp::DstDecoder decoder(info.channels, frame_bytes);
    formats::DsdAudio audio;
    audio.sample_rate = info.sample_rate;
    audio.channels.resize(info.channels);
    for (auto& channel : audio.channels) {
        channel.reserve(usize{frame_bytes} * frames.value().size());
    }
    std::vector<u8> frame;
    std::vector<u8> out(decoder.output_bytes());
    for (const auto& coded : frames.value()) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The DSD conversion was cancelled");
        }
        frame.resize(coded.size());
        std::transform(coded.begin(), coded.end(), frame.begin(), [](std::byte b) { return std::to_integer<u8>(b); });
        if (!decoder.decode(frame, out).ok()) {
            ++bad_frames;  // decode() fills the frame with DSD silence.
        }
        for (usize k = 0; k < frame_bytes; ++k) {
            for (usize c = 0; c < info.channels; ++c) {
                audio.channels[c].push_back(out[k * info.channels + c]);
            }
        }
    }
    audio.samples = u64{frame_bytes} * 8 * frames.value().size();
    return audio;
}

/// Gives the tags that the decoder of core finds in the file, or none.
std::vector<std::pair<std::string, std::string>> media_tags(const std::filesystem::path& file) {
    auto decoder = media::Decoder::open(file);
    if (!decoder.ok()) {
        return {};
    }
    return decoder.value()->info().tags;
}

}  // namespace

/// Compares the extension in lower case.
bool is_dsd_file(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".dsf" || ext == ".dff" || ext == ".dsdiff";
}

/// Reads the file, gets plain DSD (from the file or through the DST decoder), and converts it in
/// steps of kStepBytes for each channel.
Result<DsdPcm> read_dsd_as_pcm(const std::filesystem::path& file, u32 pcm_rate, const std::atomic<bool>* cancel) {
    auto bytes = read_bytes(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    auto info = formats::probe_dsd(bytes.value());
    if (!info.ok()) {
        return fail(info.error().code, file.string() + ": " + info.error().message);
    }
    if (info.value().channels == 0 || info.value().channels > 2) {
        return fail(ErrorCode::unsupported,
                    file.string() + " has " + std::to_string(info.value().channels) +
                        " channels. Use a stereo or mono DSD file, for example the stereo area of an SACD");
    }
    DsdPcm out;
    out.dsd_rate = info.value().sample_rate;
    out.dst = info.value().compression != formats::DsdCompression::none;
    Result<formats::DsdAudio> dsd = out.dst ? decode_dst_file(bytes.value(), info.value(), out.bad_frames, cancel)
                                    : info.value().dsdiff ? formats::decode_dsdiff(bytes.value())
                                                          : formats::decode_dsf(bytes.value());
    if (!dsd.ok()) {
        return fail(dsd.error().code, file.string() + ": " + dsd.error().message);
    }
    if (info.value().dsdiff) {
        if (auto meta = formats::read_dsdiff_metadata(bytes.value()); meta.ok()) {
            if (!meta.value().title.empty()) {
                out.tags.emplace_back("album", meta.value().title);
            }
            if (!meta.value().artist.empty()) {
                out.tags.emplace_back("artist", meta.value().artist);
            }
        }
    }
    bytes.value().clear();
    bytes.value().shrink_to_fit();
    if (out.tags.empty()) {
        out.tags = media_tags(file);
    }

    const usize channels = dsd.value().channels.size();
    auto converter = dsp::DsdToPcm::make(dsd.value().sample_rate, pcm_rate, channels);
    if (!converter.ok()) {
        return fail(converter.error().code, file.string() + ": " + converter.error().message);
    }
    const usize total = dsd.value().channels.front().size();
    std::vector<f32> pcm;
    pcm.reserve(total * 8 / converter.value().ratio() * channels + 64);
    std::vector<std::span<const u8>> step(channels);
    for (usize at = 0; at < total; at += kStepBytes) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The DSD conversion was cancelled");
        }
        const usize n = std::min(kStepBytes, total - at);
        for (usize c = 0; c < channels; ++c) {
            step[c] = std::span<const u8>(dsd.value().channels[c]).subspan(at, n);
        }
        converter.value().process(step, pcm);
    }
    converter.value().finish(pcm);

    out.audio.sample_rate = pcm_rate;
    out.audio.channels = 2;
    if (channels == 2) {
        out.audio.samples = std::move(pcm);
    } else {
        out.audio.samples.resize(pcm.size() * 2);
        for (usize i = 0; i < pcm.size(); ++i) {
            out.audio.samples[2 * i] = pcm[i];
            out.audio.samples[2 * i + 1] = pcm[i];
        }
    }
    return out;
}

}  // namespace dc::dub
