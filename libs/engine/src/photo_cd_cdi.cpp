// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/photo_cd_cdi.hpp"

#include <deckcast/formats/cdi_image.hpp>
#include <deckcast/formats/os9_module.hpp>
#include <deckcast/fs/photo_cd_writer.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <utility>

namespace dc::dub {

namespace {

/// The machine code of the viewer, made by player/photocd/build.py.
// NOLINTNEXTLINE(*-avoid-c-arrays): the size comes from the include file.
constexpr u8 kViewerCode[] = {
#include "photo_cd_viewer_code.inc"
};

}  // namespace

/// Gives the bytes of the include file.
std::span<const u8> photo_cd_viewer_code() noexcept {
    return kViewerCode;
}

/// Puts the code into a program module with an empty data area and a 4 KiB stack. The viewer
/// gets its memory with F$SRqMem.
Result<std::vector<u8>> photo_cd_viewer_module() {
    formats::Os9ProgramSpec spec;
    spec.name = std::string(kPhotoCdViewerModule);
    spec.code.assign(std::begin(kViewerCode), std::end(kViewerCode));
    spec.entry = 0;
    spec.data_size = 0;
    spec.stack_size = 4096;
    return formats::make_os9_program(spec);
}

/// Writes the 16 bytes of the index, big-endian.
std::vector<u8> photo_cd_cdi_index(u16 count, u16 hold_seconds) {
    std::vector<u8> out{'D', 'C', 'P', 'V', 0, 1};
    out.push_back(static_cast<u8>(count >> 8));
    out.push_back(static_cast<u8>(count & 0xFF));
    out.push_back(static_cast<u8>(hold_seconds >> 8));
    out.push_back(static_cast<u8>(hold_seconds & 0xFF));
    out.resize(16, 0);
    return out;
}

/// Formats "Pnnnn.DYV" with four digits.
std::string photo_cd_cdi_picture_name(usize number) {
    std::array<char, 16> name{};
    std::snprintf(name.data(), name.size(), "P%04u.DYV", static_cast<unsigned>(number % 10000));
    return name.data();
}

/// Scales the picture to the largest size with the same shape that fits 384 x 240 (an even
/// width), puts it in the middle of a black 384 x 280 picture, and codes the result.
Result<std::vector<u8>> photo_cd_cdi_picture(const fs::PcdRgb& upright) {
    if (upright.width == 0 || upright.height == 0 || upright.rgb.size() != u64{upright.width} * upright.height * 3) {
        return fail(ErrorCode::invalid_argument, "The picture for the CD-i is empty");
    }
    // CD-i pixels at 384 x 280 are close to square on a 4:3 screen, so the shape is kept as it is.
    u32 w = kCdiPictureWidth;
    u32 h = static_cast<u32>((u64{upright.height} * w + upright.width / 2) / upright.width);
    if (h > kCdiSafeHeight) {
        h = kCdiSafeHeight;
        w = static_cast<u32>((u64{upright.width} * h + upright.height / 2) / upright.height);
    }
    w = std::clamp<u32>(w & ~1U, 2, kCdiPictureWidth);
    h = std::clamp<u32>(h, 1, kCdiSafeHeight);
    const fs::PcdRgb small = fs::resize_rgb(upright, w, h);
    std::vector<u8> canvas(usize{kCdiPictureWidth} * kCdiPictureHeight * 3, 0);
    const u32 left = ((kCdiPictureWidth - w) / 2) & ~1U;
    const u32 top = (kCdiPictureHeight - h) / 2;
    for (u32 y = 0; y < h; ++y) {
        std::copy_n(small.rgb.begin() + static_cast<std::ptrdiff_t>(usize{y} * w * 3), usize{w} * 3,
                    canvas.begin() + static_cast<std::ptrdiff_t>((usize{top + y} * kCdiPictureWidth + left) * 3));
    }
    auto dyuv = formats::encode_dyuv(canvas, kCdiPictureWidth, kCdiPictureHeight);
    if (!dyuv.ok()) {
        return dyuv.error();
    }
    std::vector<u8> out = std::move(dyuv.value().pixels);
    out.reserve(kCdiPictureBytes);
    for (const auto& start : dyuv.value().starts) {
        out.insert(out.end(), start.begin(), start.end());
    }
    if (out.size() != kCdiPictureBytes) {
        return fail(ErrorCode::internal, "The DYUV picture has a bad size");
    }
    return out;
}

}  // namespace dc::dub
