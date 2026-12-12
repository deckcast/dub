// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
//
// dub_cdi_demo_disc: writes a small CD-i title (a .bin and a .cue) made from drawn pictures and
// tones. Use it to try the player program in an emulator or on a player. It needs no files.
#include <deckcast/dub/cdi_compile.hpp>

#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/cdi.hpp>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <numbers>
#include <string>

namespace {

using namespace dc;
using namespace dc::dub;

/// Fills a rectangle of an RGB picture with one colour.
void fill(CdiSourcePicture& p, u32 x0, u32 y0, u32 w, u32 h, u8 r, u8 g, u8 b) {
    for (u32 y = y0; y < y0 + h && y < p.height; ++y) {
        for (u32 x = x0; x < x0 + w && x < p.width; ++x) {
            const usize at = (static_cast<usize>(y) * p.width + x) * 3;
            p.rgb[at] = r;
            p.rgb[at + 1] = g;
            p.rgb[at + 2] = b;
        }
    }
}

/// Gives the drawn pictures and the tones of the demo title.
class DemoAssets final : public CdiAssetSource {
public:
    /// Draws the picture with the given name.
    Result<CdiSourcePicture> picture(const std::string& path) override {
        CdiSourcePicture p{384, 280, {}};
        p.rgb.assign(static_cast<usize>(p.width) * p.height * 3, 0);
        if (path == "bars") {
            // Eight colour bars, then a grey ramp.
            static constexpr u8 kBars[8][3] = {{235, 235, 235}, {235, 235, 16}, {16, 235, 235}, {16, 235, 16},
                                               {235, 16, 235},  {235, 16, 16},  {16, 16, 235},  {16, 16, 16}};
            for (u32 i = 0; i < 8; ++i) {
                fill(p, i * 48, 0, 48, 200, kBars[i][0], kBars[i][1], kBars[i][2]);
            }
            for (u32 x = 0; x < 384; ++x) {
                const auto v = static_cast<u8>(16 + x * 219 / 383);
                fill(p, x, 200, 1, 80, v, v, v);
            }
        } else if (path == "sky") {
            // A sky gradient over green ground with a sun.
            for (u32 y = 0; y < 280; ++y) {
                for (u32 x = 0; x < 384; ++x) {
                    const usize at = (static_cast<usize>(y) * 384 + x) * 3;
                    const bool ground = y > 190;
                    const f64 dx = static_cast<f64>(x) - 290.0;
                    const f64 dy = static_cast<f64>(y) - 80.0;
                    if (!ground && dx * dx + dy * dy < 900) {
                        p.rgb[at] = 250;
                        p.rgb[at + 1] = 220;
                        p.rgb[at + 2] = 60;
                    } else if (ground) {
                        p.rgb[at] = 40;
                        p.rgb[at + 1] = static_cast<u8>(120 + (y - 190) / 2);
                        p.rgb[at + 2] = 40;
                    } else {
                        p.rgb[at] = static_cast<u8>(60 + y / 2);
                        p.rgb[at + 1] = static_cast<u8>(110 + y / 2);
                        p.rgb[at + 2] = 230;
                    }
                }
            }
        } else if (path == "buttons") {
            // The overlay: transparent black with two buttons at the bottom.
            fill(p, 0, 0, 384, 280, 0, 0, 0);
            fill(p, 24, 220, 150, 40, 200, 40, 40);
            fill(p, 210, 220, 150, 40, 40, 40, 200);
            fill(p, 30, 226, 138, 28, 240, 120, 120);
            fill(p, 216, 226, 138, 28, 120, 120, 240);
        } else {
            return fail(ErrorCode::not_found, "unknown demo picture");
        }
        return p;
    }

    /// Makes two seconds of a tone. The tone file name is its frequency in Hz.
    Result<formats::PcmAudio> audio(const std::string& path, u32 sample_rate, u16 channels) override {
        const f64 hz = std::stod(path);
        formats::PcmAudio a;
        a.sample_rate = sample_rate;
        a.channels = channels;
        const usize frames = 2 * static_cast<usize>(sample_rate);
        a.samples.resize(frames * channels);
        for (usize i = 0; i < frames; ++i) {
            for (u16 c = 0; c < channels; ++c) {
                a.samples[i * channels + c] =
                    0.3F * static_cast<f32>(std::sin(2 * std::numbers::pi * hz * static_cast<f64>(i) / sample_rate));
            }
        }
        return a;
    }
};

/// Makes the demo project: colour bars with a tone, then a landscape with two buttons.
CdiProject demo_project() {
    CdiProject p;
    p.title = "DUB_DEMO";
    p.publisher = "DeckCast";
    p.first_scene = "bars";

    CdiScene bars;
    bars.id = "bars";
    bars.picture = "bars";
    bars.audio = "440";
    bars.on_end = {CdiActionKind::go_to, "sky"};

    CdiScene sky;
    sky.id = "sky";
    sky.picture = "sky";
    sky.overlay = "buttons";
    sky.overlay_coding = CdiPictureCoding::clut7;
    sky.transition = CdiTransition::wipe_down;
    sky.transition_ms = 1000;
    sky.hotspots.push_back({"again", {24, 220, 150, 40}, {CdiActionKind::go_to, "ramp"}});
    sky.hotspots.push_back({"quit", {210, 220, 150, 40}, {CdiActionKind::quit, ""}});

    CdiScene ramp;
    ramp.id = "ramp";
    ramp.picture = "bars";
    ramp.coding = CdiPictureCoding::clut7;
    ramp.hold_ms = 3000;
    ramp.transition = CdiTransition::dissolve;
    ramp.transition_ms = 800;
    ramp.on_end = {CdiActionKind::go_to, "bars"};

    p.scenes = {bars, sky, ramp};
    return p;
}

}  // namespace

/// Writes demo.bin and demo.cue into the folder given as the first argument.
int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: dub_cdi_demo_disc <output folder>\n");
        return 2;
    }
    const std::string dir = argv[1];
    auto sink = fs::FileSink::create(dir + "/demo.bin", fs::kCdiRawSector);
    if (!sink.ok()) {
        std::fprintf(stderr, "%s\n", sink.error().message.c_str());
        return 1;
    }
    DemoAssets assets;
    auto disc = compile_cdi_project(demo_project(), assets, *sink.value());
    if (!disc.ok()) {
        std::fprintf(stderr, "%s\n", disc.error().message.c_str());
        return 1;
    }
    for (const auto& w : disc.value().warnings) {
        std::fprintf(stderr, "warning: %s: %s\n", w.scene.c_str(), w.message.c_str());
    }
    std::ofstream(dir + "/demo.cue") << cdi_cue_sheet("demo.bin");
    std::printf("Wrote %s/demo.bin and demo.cue (%.1f s of records)\n", dir.c_str(), disc.value().play_seconds);
    return 0;
}
