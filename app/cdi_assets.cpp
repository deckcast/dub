// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "cdi_assets.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/ui/image.hpp>

#include <fstream>
#include <iterator>
#include <vector>

namespace dc::dub::app {

/// Joins a relative path to the project folder. An absolute path stays as it is.
std::filesystem::path FileCdiAssets::resolve(const std::string& path) const {
    const auto p = path_from_utf8(path);
    return p.is_absolute() || folder_.empty() ? p : folder_ / p;
}

/// Reads the file, decodes it with the image decoder and keeps the red, green and blue values.
/// A transparent pixel becomes black.
Result<CdiSourcePicture> FileCdiAssets::picture(const std::string& path) {
    std::ifstream in(resolve(path), std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "The picture " + path + " does not open.");
    }
    std::vector<std::byte> bytes;
    for (auto it = std::istreambuf_iterator<char>(in); it != std::istreambuf_iterator<char>(); ++it) {
        bytes.push_back(static_cast<std::byte>(*it));
    }
    auto image = ui::decode_image(bytes);
    if (!image) {
        return fail(image.error().code, "The picture " + path + ": " + image.error().message);
    }
    const auto& img = image.value();
    CdiSourcePicture out{static_cast<u32>(img.width), static_cast<u32>(img.height), {}};
    out.rgb.resize(img.pixels.size() * 3);
    for (usize i = 0; i < img.pixels.size(); ++i) {
        const auto& c = img.pixels[i];
        out.rgb[i * 3] = static_cast<u8>(c.r * c.a / 255);
        out.rgb[i * 3 + 1] = static_cast<u8>(c.g * c.a / 255);
        out.rgb[i * 3 + 2] = static_cast<u8>(c.b * c.a / 255);
    }
    return out;
}

/// Decodes the whole file with the media decoder, which resamples and mixes the channels.
Result<formats::PcmAudio> FileCdiAssets::audio(const std::string& path, u32 sample_rate, u16 channels) {
    media::DecoderOptions options;
    options.sample_rate = sample_rate;
    options.channels = channels;
    auto audio = media::decode_file(resolve(path), options);
    if (!audio) {
        return fail(audio.error().code, "The audio " + path + ": " + audio.error().message);
    }
    return audio;
}

}  // namespace dc::dub::app
