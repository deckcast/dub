// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dub/cdi_compile.hpp>
#include <deckcast/dub/cdi_preview.hpp>
#include <deckcast/fs/block_source.hpp>

#include <benchmark/benchmark.h>

#include <cmath>

namespace {

using dc::f32;
using dc::u16;
using dc::u32;
using dc::u8;
using dc::usize;

/// Gives a 640 × 480 noise picture and 5 s of a sine for every scene.
class BenchAssets final : public dc::dub::CdiAssetSource {
public:
    /// Gives the picture.
    dc::Result<dc::dub::CdiSourcePicture> picture(const std::string&) override {
        dc::dub::CdiSourcePicture p{640, 480, std::vector<u8>(640 * 480 * 3)};
        u32 x = 1;
        for (auto& v : p.rgb) {
            x = x * 1664525U + 1013904223U;
            v = static_cast<u8>(x >> 24);
        }
        return p;
    }
    /// Gives the audio.
    dc::Result<dc::formats::PcmAudio> audio(const std::string&, u32 rate, u16 channels) override {
        dc::formats::PcmAudio a;
        a.sample_rate = rate;
        a.channels = channels;
        a.samples.resize(static_cast<usize>(rate) * 5 * channels);
        for (usize i = 0; i < a.samples.size(); ++i) {
            a.samples[i] = 0.3F * static_cast<f32>(std::sin(static_cast<double>(i) * 0.05));
        }
        return a;
    }
};

/// Measures the compile of a project with 4 DYUV scenes of 5 s level C mono audio.
void BM_CdiCompileProject(benchmark::State& state) {
    dc::dub::CdiProject p;
    p.title = "BENCH";
    p.first_scene = "s0";
    for (int i = 0; i < 4; ++i) {
        dc::dub::CdiScene s;
        s.id = "s" + std::to_string(i);
        s.picture = "p.png";
        s.audio = "a.wav";
        p.scenes.push_back(s);
    }
    BenchAssets assets;
    for (auto _ : state) {
        dc::fs::MemorySink sink(dc::fs::kCdiRawSector);
        auto r = dc::dub::compile_cdi_project(p, assets, sink);
        benchmark::DoNotOptimize(r.ok());
    }
}
BENCHMARK(BM_CdiCompileProject)->Unit(benchmark::kMillisecond);

/// Measures the fit of a 1920 × 1080 picture to the PAL screen.
void BM_CdiFitPicture(benchmark::State& state) {
    dc::dub::CdiSourcePicture p{1920, 1080, std::vector<u8>(1920 * 1080 * 3, 100)};
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::dub::fit_cdi_picture(p, 384, 280).data());
    }
}
BENCHMARK(BM_CdiFitPicture)->Unit(benchmark::kMillisecond);

/// Measures one preview frame of a transition on the PAL screen. The argument is the transition.
void BM_CdiTransitionFrame(benchmark::State& state) {
    const std::vector<u8> a(384 * 280 * 3, 10);
    const std::vector<u8> b(384 * 280 * 3, 240);
    std::vector<u8> out(a.size());
    const auto kind = static_cast<u8>(state.range(0));
    for (auto _ : state) {
        dc::dub::cdi_transition_frame(kind, 0.3, a, b, 384, 280, out);
        benchmark::DoNotOptimize(out.data());
    }
}
BENCHMARK(BM_CdiTransitionFrame)->Arg(1)->Arg(2)->Arg(6);

/// Measures the preview's load of a scene from a compiled disc: read the record, decode the
/// DYUV picture and 5 s of audio.
void BM_CdiPreviewLoadScene(benchmark::State& state) {
    dc::dub::CdiProject p;
    p.title = "BENCH";
    p.first_scene = "s0";
    dc::dub::CdiScene s;
    s.id = "s0";
    s.picture = "p.png";
    s.audio = "a.wav";
    p.scenes.push_back(s);
    BenchAssets assets;
    dc::fs::MemorySink sink(dc::fs::kCdiRawSector);
    if (!dc::dub::compile_cdi_project(p, assets, sink).ok()) {
        state.SkipWithError("compile failed");
        return;
    }
    dc::fs::MemorySource source(sink.take(), dc::fs::kCdiRawSector);
    auto preview = dc::dub::CdiPreview::open(source);
    if (!preview.ok()) {
        state.SkipWithError("open failed");
        return;
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(preview.value()->go_to(0).ok());
    }
}
BENCHMARK(BM_CdiPreviewLoadScene)->Unit(benchmark::kMillisecond);

}  // namespace
