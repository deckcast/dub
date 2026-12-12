// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dub/cdi_compile.hpp>
#include <deckcast/dub/cdi_preview.hpp>

#include <deckcast/formats/cdi_audio.hpp>
#include <deckcast/formats/os9_module.hpp>
#include <deckcast/fs/block_source.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

namespace dc::dub {
namespace {

/// Gives made-up pictures (a gradient) and audio (a sine) for any path.
class FakeAssets final : public CdiAssetSource {
public:
    /// Gives a 640 × 480 gradient (384 × 280 for "overlay.png"), or an error for "missing.png".
    Result<CdiSourcePicture> picture(const std::string& path) override {
        if (path == "missing.png") {
            return fail(ErrorCode::not_found, "missing");
        }
        const bool ov = path == "overlay.png";
        const u32 w = ov ? 384 : 640;
        const u32 h = ov ? 280 : 480;
        CdiSourcePicture p{w, h, {}};
        p.rgb.resize(static_cast<usize>(w) * h * 3);
        for (u32 y = 0; y < h; ++y) {
            for (u32 x = 0; x < w; ++x) {
                const usize at = (static_cast<usize>(y) * w + x) * 3;
                p.rgb[at] = static_cast<u8>(x * 255 / (w - 1));
                p.rgb[at + 1] = static_cast<u8>(y * 255 / (h - 1));
                p.rgb[at + 2] = ov ? (x < 100 ? u8{255} : u8{160}) : u8{64};
            }
        }
        if (ov) {
            // A flat top-left corner, so that its colour (the transparent one) is only there.
            for (u32 y = 0; y < 100; ++y) {
                for (u32 x = 0; x < 100; ++x) {
                    const usize at = (static_cast<usize>(y) * w + x) * 3;
                    p.rgb[at] = 0;
                    p.rgb[at + 1] = 0;
                    p.rgb[at + 2] = 255;
                }
            }
        }
        return p;
    }

    /// Gives seconds_ of a 440 Hz sine at the rate and channel count asked for.
    Result<formats::PcmAudio> audio(const std::string&, u32 sample_rate, u16 channels) override {
        formats::PcmAudio a;
        a.sample_rate = sample_rate;
        a.channels = channels;
        const auto frames = static_cast<usize>(seconds_ * sample_rate);
        a.samples.resize(frames * channels);
        for (usize i = 0; i < frames; ++i) {
            for (u16 c = 0; c < channels; ++c) {
                a.samples[i * channels + c] =
                    0.4F * static_cast<f32>(std::sin(2 * std::numbers::pi * 440 * static_cast<f64>(i) / sample_rate));
            }
        }
        return a;
    }

    f64 seconds_{2.0};  ///< The length of the audio.
};

/// Makes a project with a DYUV scene with audio and an RL7 scene with an overlay.
CdiProject project() {
    CdiProject p;
    p.title = "DUB_TEST";
    p.first_scene = "photo";
    CdiScene a;
    a.id = "photo";
    a.picture = "photo.png";
    a.audio = "tone.wav";
    a.on_end = {CdiActionKind::next, ""};
    a.hotspots.push_back({"go", {0, 0, 50, 50}, {CdiActionKind::go_to, "menu"}});
    CdiScene b;
    b.id = "menu";
    b.picture = "menu.png";
    b.coding = CdiPictureCoding::rl7;
    b.overlay = "overlay.png";
    b.hold_ms = 1000;
    b.on_end = {CdiActionKind::next, ""};
    b.hotspots.push_back({"back", {10, 10, 20, 20}, {CdiActionKind::previous, ""}});
    p.scenes = {a, b};
    return p;
}

/// Reads a big-endian 16-bit value.
u32 be16(const std::vector<u8>& b, usize at) {
    return (static_cast<u32>(b[at]) << 8) | b[at + 1];
}

/// Checks the scene table bytes: the header, the entries and the resolved actions.
TEST(CdiCompile, SceneTable) {
    const auto t = make_cdi_scene_table(project());
    ASSERT_EQ(t.size(), 16U + 2 * (32 + 12));
    EXPECT_EQ(std::string(t.begin(), t.begin() + 4), "DCPL");
    EXPECT_EQ(be16(t, 6), 2U);  // Scenes.
    EXPECT_EQ(be16(t, 8), 0U);  // First scene.
    // Scene 0: DYUV, no overlay, level C mono audio, end action "next" becomes go_to 1.
    EXPECT_EQ(t[18], 5);
    EXPECT_EQ(t[19], 0xFF);
    EXPECT_EQ(t[21], 0x04);
    EXPECT_EQ(t[28], static_cast<u8>(CdiActionKind::go_to));
    EXPECT_EQ(be16(t, 30), 1U);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(&t[36])), "s001.rtf");
    // Its hotspot goes to scene 1.
    EXPECT_EQ(t[48 + 8], static_cast<u8>(CdiActionKind::go_to));
    EXPECT_EQ(be16(t, 48 + 10), 1U);
    // Scene 1: RL7 with an RL7 overlay; "next" on the last scene becomes none; "previous" is 0.
    const usize s1 = 16 + 32 + 12;
    EXPECT_EQ(t[s1 + 2], 4);
    EXPECT_EQ(t[s1 + 3], 4);
    EXPECT_EQ(t[s1 + 12], static_cast<u8>(CdiActionKind::none));
    EXPECT_EQ(be16(t, s1 + 32 + 10), 0U);
}

/// Compiles a project and reads the disc back: label, files, player and record contents.
TEST(CdiCompile, CompilesAReadableDisc) {
    FakeAssets assets;
    fs::MemorySink sink(fs::kCdiRawSector);
    auto r = compile_cdi_project(project(), assets, sink);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().warnings.empty());
    EXPECT_GT(r.value().play_seconds, 1.9);

    fs::MemorySource source(sink.take(), fs::kCdiRawSector);
    auto v = fs::open_cdi(source);
    ASSERT_TRUE(v.ok()) << v.error().message;
    EXPECT_EQ(v.value().label().application, kCdiPlayerPath);

    auto player = v.value().find(std::string("/") + kCdiPlayerPath);
    ASSERT_TRUE(player.ok());
    EXPECT_NE(player.value().attributes & fs::cdi_attr::exec_all, 0);
    auto module = v.value().read(player.value());
    ASSERT_TRUE(module.ok());
    auto info = formats::read_os9_module(module.value());
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().name, "cdi_dcplay");
    // The built-in player: 68000 code that starts with "jsr player_main(pc)" at offset 0.
    EXPECT_GT(module.value().size(), 4000U);
    EXPECT_EQ(module.value()[0x48], 0x4E);
    EXPECT_EQ(module.value()[0x49], 0xBA);

    auto table = v.value().find(std::string("/") + kCdiSceneTablePath);
    ASSERT_TRUE(table.ok());
    auto table_bytes = v.value().read(table.value());
    ASSERT_TRUE(table_bytes.ok());
    EXPECT_EQ(table_bytes.value(), make_cdi_scene_table(project()));

    auto rec = v.value().find("/CDI/s001.rtf");
    ASSERT_TRUE(rec.ok());
    auto sectors = v.value().read_sectors(rec.value());
    ASSERT_TRUE(sectors.ok());
    const auto& s = sectors.value();
    ASSERT_GT(s.size(), 30U);
    // Sector 0 is the record header; audio is in sector 1 and then every 16 sectors.
    EXPECT_EQ(std::string(s[0].data.begin(), s[0].data.begin() + 4), "DCSC");
    EXPECT_NE(s[1].sub.submode & fs::cdi_submode::audio, 0);
    EXPECT_NE(s[17].sub.submode & fs::cdi_submode::audio, 0);
    EXPECT_NE(s[2].sub.submode & fs::cdi_submode::video, 0);
    EXPECT_EQ(s[2].sub.coding, 5);
    EXPECT_NE(s.back().sub.submode & fs::cdi_submode::eor, 0);

    // The audio decodes to a tone of the right size.
    formats::CdiAdpcmDecoder dec(formats::CdiAudioFormat{});
    std::vector<s16> pcm(4032);
    dec.decode(std::span<const u8, formats::kCdiAudioBlock>(s[17].data.data(), formats::kCdiAudioBlock), pcm);
    s32 peak = 0;
    for (const s16 v16 : pcm) {
        peak = std::max<s32>(peak, std::abs(static_cast<s32>(v16)));
    }
    EXPECT_GT(peak, 11000);
    EXPECT_LT(peak, 15000);
}

/// Warns when the audio level leaves too little room to load the picture in time.
TEST(CdiCompile, WarnsWhenThePictureIsLate) {
    FakeAssets assets;
    assets.seconds_ = 10;
    auto p = project();
    p.scenes[0].audio_format = {formats::CdiAudioLevel::a, true, false};  // One sector in 2.
    fs::MemorySink sink(fs::kCdiRawSector);
    CdiCompileOptions o;
    o.picture_deadline_ms = 500;
    auto r = compile_cdi_project(p, assets, sink, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_FALSE(r.value().warnings.empty());
    EXPECT_EQ(r.value().warnings[0].scene, "photo");
}

/// Refuses invalid projects, missing pictures and a player that is not a program module.
TEST(CdiCompile, Refusals) {
    FakeAssets assets;
    fs::MemorySink sink(fs::kCdiRawSector);
    auto bad = project();
    bad.first_scene = "none";
    EXPECT_FALSE(compile_cdi_project(bad, assets, sink).ok());
    auto missing = project();
    missing.scenes[1].picture = "missing.png";
    auto m = compile_cdi_project(missing, assets, sink);
    ASSERT_FALSE(m.ok());
    EXPECT_NE(m.error().message.find("menu"), std::string::npos);
    CdiCompileOptions o;
    o.player = {1, 2, 3, 4};
    EXPECT_FALSE(compile_cdi_project(project(), assets, sink, o).ok());
}

/// Gives a warning for each transition that the built-in player shows in another way.
TEST(CdiCompile, PlayerTransitionWarnings) {
    FakeAssets assets;
    fs::MemorySink sink(fs::kCdiRawSector);
    auto p = project();
    p.scenes[0].transition = CdiTransition::dissolve;
    p.scenes[1].transition = CdiTransition::wipe_down;  // RL7: the player cuts.
    auto r = compile_cdi_project(p, assets, sink);
    ASSERT_TRUE(r.ok()) << r.error().message;
    ASSERT_EQ(r.value().warnings.size(), 2U);
    EXPECT_EQ(r.value().warnings[0].scene, "photo");
    EXPECT_NE(r.value().warnings[0].message.find("fade through black"), std::string::npos);
    EXPECT_EQ(r.value().warnings[1].scene, "menu");
    EXPECT_NE(r.value().warnings[1].message.find("cuts in"), std::string::npos);
}

/// Checks the picture fit: the aspect ratio is kept and the edges are black.
TEST(CdiCompile, FitKeepsAspect) {
    CdiSourcePicture wide{200, 50, std::vector<u8>(200 * 50 * 3, 200)};
    const auto out = fit_cdi_picture(wide, 384, 280);
    ASSERT_EQ(out.size(), 384U * 280 * 3);
    EXPECT_EQ(out[0], 0);                        // Top edge: black.
    EXPECT_EQ(out[(140 * 384 + 192) * 3], 200);  // Centre: the picture.
    EXPECT_EQ(cdi_scene_record_name(11), "s012.rtf");
    EXPECT_EQ(cdi_cue_sheet("t.bin"), "FILE \"t.bin\" BINARY\n  TRACK 01 CDI/2352\n    INDEX 01 00:00:00\n");
}

/// Compiles the test project and opens it in the preview.
std::unique_ptr<CdiPreview> open_preview(std::vector<u8>& image, CdiProject p = project()) {
    FakeAssets assets;
    fs::MemorySink sink(fs::kCdiRawSector);
    auto r = compile_cdi_project(p, assets, sink);
    EXPECT_TRUE(r.ok());
    image = sink.take();
    return nullptr;
}

/// Plays the compiled disc: the picture, the audio, the end action, a hotspot and quit.
TEST(CdiPreview, PlaysTheCompiledDisc) {
    auto p = project();
    p.scenes[1].transition = CdiTransition::dissolve;
    p.scenes[1].transition_ms = 1000;
    p.scenes[1].on_end = {CdiActionKind::quit, ""};
    std::vector<u8> image;
    (void)open_preview(image, p);
    fs::MemorySource source(std::move(image), fs::kCdiRawSector);
    auto opened = CdiPreview::open(source);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto& pv = *opened.value();
    EXPECT_EQ(pv.scene(), 0U);
    EXPECT_EQ(pv.width(), 384U);
    EXPECT_EQ(pv.height(), 280U);

    // The DYUV picture is the fitted gradient: dark at the top left, red at the right, green at the bottom.
    const auto& f = pv.frame();
    ASSERT_EQ(f.size(), 384U * 280 * 3);
    const auto px = [&](u32 x, u32 y, u32 c) { return f[(static_cast<usize>(y) * 384 + x) * 3 + c]; };
    EXPECT_LT(px(2, 10, 0), 40);
    EXPECT_GT(px(370, 140, 0), 200);
    EXPECT_GT(px(192, 270, 1), 200);

    // Level C mono audio, 2 s of it.
    EXPECT_EQ(pv.audio_rate(), 18900U);
    EXPECT_EQ(pv.audio_channels(), 1);
    EXPECT_GE(pv.audio().size(), 2U * 18900);

    // A click outside the hotspot does nothing; the end of the audio goes to the next scene.
    auto miss = pv.click(200, 200);
    ASSERT_TRUE(miss.ok());
    EXPECT_FALSE(miss.value());
    ASSERT_TRUE(pv.advance(2.5).ok());
    EXPECT_EQ(pv.scene(), 1U);
    EXPECT_EQ(pv.audio_rate(), 0U);

    // The dissolve starts from the old picture and ends on the new one.
    const auto start = pv.frame();
    ASSERT_TRUE(pv.advance(0.5).ok());
    const auto middle = pv.frame();
    ASSERT_TRUE(pv.advance(0.49).ok());
    EXPECT_NE(start, middle);
    EXPECT_EQ(pv.scene(), 1U);

    // The hotspot "back" goes to the previous scene.
    auto hit = pv.click(15, 15);
    ASSERT_TRUE(hit.ok());
    EXPECT_TRUE(hit.value());
    EXPECT_EQ(pv.scene(), 0U);

    // Scene 0's hotspot goes to scene 1, whose hold ends with quit.
    ASSERT_TRUE(pv.click(5, 5).ok());
    EXPECT_EQ(pv.scene(), 1U);
    ASSERT_TRUE(pv.advance(1.0).ok());
    EXPECT_TRUE(pv.finished());
}

/// Checks the overlay: its transparent colour shows the picture, its other colour covers it.
TEST(CdiPreview, OverlayTransparency) {
    std::vector<u8> image;
    (void)open_preview(image);
    fs::MemorySource source(std::move(image), fs::kCdiRawSector);
    auto opened = CdiPreview::open(source);
    ASSERT_TRUE(opened.ok());
    auto& pv = *opened.value();
    ASSERT_TRUE(pv.go_to(1).ok());
    const auto& f = pv.frame();
    // The top-left 100 × 100 corner of the overlay has its transparent colour, so the menu
    // picture (blue 64) shows there. Elsewhere the overlay covers the picture: blue 255 at x < 100
    // and blue 160 to the right.
    const auto px = [&](u32 x, u32 y, u32 c) { return f[(static_cast<usize>(y) * 384 + x) * 3 + c]; };
    EXPECT_NEAR(px(50, 50, 2), 64, 12);
    EXPECT_NEAR(px(50, 140, 2), 255, 12);
    EXPECT_NEAR(px(300, 140, 2), 160, 16);
}

/// Checks each transition at its middle.
TEST(CdiPreview, Transitions) {
    const u32 w = 64;
    const u32 h = 32;
    const std::vector<u8> black(w * h * 3, 0);
    const std::vector<u8> white(w * h * 3, 255);
    std::vector<u8> out(w * h * 3);
    const auto at = [&](u32 x, u32 y) { return out[(static_cast<usize>(y) * w + x) * 3]; };
    cdi_transition_frame(0, 0.5, black, white, w, h, out);
    EXPECT_EQ(at(0, 0), 255);
    cdi_transition_frame(1, 0.5, black, white, w, h, out);
    EXPECT_EQ(at(10, 10), 128);
    cdi_transition_frame(2, 0.25, black, white, w, h, out);
    EXPECT_EQ(at(0, 0), 0);
    EXPECT_EQ(at(63, 0), 255);
    cdi_transition_frame(3, 0.25, black, white, w, h, out);
    EXPECT_EQ(at(0, 0), 255);
    EXPECT_EQ(at(63, 0), 0);
    cdi_transition_frame(4, 0.25, black, white, w, h, out);
    EXPECT_EQ(at(0, 31), 255);
    EXPECT_EQ(at(0, 0), 0);
    cdi_transition_frame(5, 0.25, black, white, w, h, out);
    EXPECT_EQ(at(0, 0), 255);
    EXPECT_EQ(at(0, 31), 0);
    cdi_transition_frame(6, 0.25, black, white, w, h, out);
    EXPECT_EQ(at(5, 5), 0);
    cdi_transition_frame(6, 0.75, black, white, w, h, out);
    EXPECT_EQ(at(5, 5), 255);
    cdi_transition_frame(2, 1.0, black, white, w, h, out);
    EXPECT_EQ(at(0, 0), 255);
}

/// Refuses bad scene tables.
TEST(CdiPreview, BadSceneTables) {
    auto t = make_cdi_scene_table(project());
    EXPECT_TRUE(parse_cdi_scene_table(t).ok());
    EXPECT_FALSE(parse_cdi_scene_table(std::span<const u8>(t).first(20)).ok());
    auto bad = t;
    bad[0] = 'X';
    EXPECT_FALSE(parse_cdi_scene_table(bad).ok());
    bad = t;
    bad[30] = 0;
    bad[31] = 9;  // End target of scene 0: scene 9.
    EXPECT_FALSE(parse_cdi_scene_table(bad).ok());
    bad = t;
    bad[8] = 0;
    bad[9] = 5;  // First scene 5.
    EXPECT_FALSE(parse_cdi_scene_table(bad).ok());
}

}  // namespace
}  // namespace dc::dub
