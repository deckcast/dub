// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the rip engine: the WAV writer, the gap plan, the rip of an album from an emulated
// disc (the rip itself, the routing into the files and the CRCs), and the rip with the FLAC encode.
// The track table formats the time of each row on each repaint, so the formatting is measured too.
// The CD+G rip and the disc image rip are measured on one minute of an emulated disc.

#include <benchmark/benchmark.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/dsd.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/session_scan.hpp>
#include "deckcast/dub/audio_convert.hpp"
#include "deckcast/dub/cd_copy.hpp"
#include "deckcast/dub/cd_master.hpp"
#include "deckcast/dub/cd_project.hpp"
#include "deckcast/dub/checksum_files.hpp"
#include "deckcast/dub/cue_burn.hpp"
#include "deckcast/dub/dat_verify.hpp"
#include "deckcast/dub/data_build.hpp"
#include "deckcast/dub/data_burn.hpp"
#include "deckcast/dub/disc_image.hpp"
#include "deckcast/dub/disc_surface.hpp"
#include "deckcast/dub/disc_verify.hpp"
#include "deckcast/dub/dsd_input.hpp"
#include "deckcast/dub/file_erase.hpp"
#include "deckcast/dub/file_preview.hpp"
#include "deckcast/dub/gap_plan.hpp"
#include "deckcast/dub/hdcd_scan.hpp"
#include "deckcast/dub/image_browse.hpp"
#include "deckcast/dub/image_burn.hpp"
#include "deckcast/dub/image_convert.hpp"
#include "deckcast/dub/karaoke.hpp"
#include "deckcast/dub/mp3_disc.hpp"
#include "deckcast/dub/partition_plan.hpp"
#include "deckcast/dub/photo_cd_cdi.hpp"
#include "deckcast/dub/photo_cd_copy.hpp"
#include "deckcast/dub/photo_cd_make.hpp"
#include "deckcast/dub/rip_session.hpp"
#include "deckcast/dub/sacd_copy.hpp"
#include "deckcast/dub/sector_map.hpp"
#include "deckcast/dub/time_format.hpp"
#include "deckcast/dub/usb_write.hpp"
#include "deckcast/dub/vcd_cdi.hpp"
#include "deckcast/dub/wav_writer.hpp"
#include "emulated_burner.hpp"
#include "emulated_disc.hpp"
#include "hdcd_audio.hpp"
#include "raw_disc.hpp"
#include "sacd_image.hpp"

using dc::f32;
using dc::f64;
using dc::s32;
using dc::s64;
using dc::u8;
using dc::usize;

namespace {

namespace dub = dc::dub;

/// A temporary folder that is removed at the end.
class BenchDir {
public:
    /// Makes an empty folder with a name.
    explicit BenchDir(const char* name) : path_(std::filesystem::temp_directory_path() / name) {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
        std::filesystem::create_directories(path_, ec);
    }
    /// Removes the folder.
    ~BenchDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    BenchDir(const BenchDir&) = delete;
    BenchDir& operator=(const BenchDir&) = delete;
    /// Gives the folder.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

/// Formats the times of a full 99-track table.
void BM_FormatSectorTime99Tracks(benchmark::State& state) {
    for (auto _ : state) {
        for (s64 track = 0; track < 99; ++track) {
            benchmark::DoNotOptimize(dub::format_sector_time(track * 3'333 + 17));
        }
    }
    state.SetItemsProcessed(state.iterations() * 99);
}
BENCHMARK(BM_FormatSectorTime99Tracks);

/// Plans the files of a 99-track disc.
void BM_PlanTrackFiles99Tracks(benchmark::State& state) {
    dc::cd::Toc toc;
    std::vector<s32> pregaps;
    for (int i = 0; i < 99; ++i) {
        dc::cd::TocTrack t;
        t.number = i + 1;
        t.lba = i * 3000;
        toc.tracks.push_back(t);
        pregaps.push_back(i == 0 ? 0 : 150);
    }
    toc.leadout = 99 * 3000;
    for (auto _ : state) {
        benchmark::DoNotOptimize(dub::plan_track_files(toc, pregaps, dub::GapMode::append_to_next));
    }
}
BENCHMARK(BM_PlanTrackFiles99Tracks);

/// Writes 10 s of CD audio to a WAV file, in blocks of 16 sectors as the rip gives them.
void BM_WavWriter10Seconds(benchmark::State& state) {
    BenchDir dir("dub_bench_wav");
    const std::vector<u8> block(16 * 2352, 0x5A);
    const int blocks = 10 * 75 / 16;
    for (auto _ : state) {
        auto writer = dub::WavWriter::create(dir.path() / "bench.wav");
        for (int i = 0; i < blocks; ++i) {
            benchmark::DoNotOptimize(writer.value().write(block).ok());
        }
        benchmark::DoNotOptimize(writer.value().finish().ok());
    }
    state.SetBytesProcessed(state.iterations() * blocks * static_cast<s64>(block.size()));
}
BENCHMARK(BM_WavWriter10Seconds)->Unit(benchmark::kMillisecond);

/// Copies a 10-second stereo SACD image in memory to files. The argument is the output: 0 DSF, 1 DSDIFF, 2 FLAC.
void BM_SacdCopy10Seconds(benchmark::State& state) {
    dc::fs::test::SacdTestDisc d;
    d.tracks.push_back({750, "Ten seconds", "", ""});
    const auto image = dc::fs::test::build_sacd(d);
    BenchDir dir("dub_bench_sacd");
    dub::SacdCopySettings settings;
    settings.output_dir = dir.path();
    settings.output = static_cast<dub::SacdOutput>(state.range(0));
    settings.overwrite = true;
    for (auto _ : state) {
        dc::fs::MemorySource source(image, 2048);
        auto report = dub::copy_sacd(source, settings);
        if (!report.ok()) {
            state.SkipWithError(report.error().message.c_str());
            return;
        }
        benchmark::DoNotOptimize(report);
    }
    state.SetBytesProcessed(state.iterations() * 750 * 2 * 4704);
}
BENCHMARK(BM_SacdCopy10Seconds)->Arg(0)->Arg(1)->Arg(2)->Unit(benchmark::kMillisecond);

/// Masters a 10-second stereo WAV file to a CD master: decode, the mastering chain, the WAV file and the CUE sheet.
/// The argument is the encoding: 0 dither, 1 HDCD with its decoder check.
void BM_MasterCd10Seconds(benchmark::State& state) {
    BenchDir dir("dub_bench_cd_master");
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.resize(441000 * 2);
    for (usize i = 0; i < audio.samples.size(); ++i) {
        audio.samples[i] = 0.1F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.0123));
    }
    const auto input = dir.path() / "in.wav";
    if (!dc::formats::write_wav(input, audio, dc::formats::SampleFormat::int24).ok()) {
        state.SkipWithError("Cannot write the input");
        return;
    }
    dub::CdMasterSettings settings;
    settings.inputs = {input};
    settings.output_dir = dir.path() / "out";
    settings.encoding = state.range(0) == 1 ? dc::mastering::CdEncoding::hdcd : dc::mastering::CdEncoding::dither;
    settings.overwrite = true;
    for (auto _ : state) {
        auto report = dub::master_cd(settings);
        if (!report.ok()) {
            state.SkipWithError(report.error().message.c_str());
            return;
        }
        benchmark::DoNotOptimize(report);
    }
    state.SetItemsProcessed(state.iterations() * 441000);
}
BENCHMARK(BM_MasterCd10Seconds)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Opens a CD project from a 10-second WAV file and exports it as a DDP fileset: the decode, the clip check, the
/// render, the dither and the fileset.
void BM_CdProjectDdp10Seconds(benchmark::State& state) {
    BenchDir dir("dub_bench_cd_project");
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.resize(441000 * 2);
    for (usize i = 0; i < audio.samples.size(); ++i) {
        audio.samples[i] = 0.1F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.0123));
    }
    const auto input = dir.path() / "in.wav";
    if (!dc::formats::write_wav(input, audio, dc::formats::SampleFormat::int16).ok()) {
        state.SkipWithError("Cannot write the input");
        return;
    }
    for (auto _ : state) {
        dub::CdProject project;
        if (!project.append_files({input}).ok()) {
            state.SkipWithError("Cannot add the input");
            return;
        }
        auto report = project.export_ddp(dir.path() / "ddp");
        if (!report.ok()) {
            state.SkipWithError(report.error().message.c_str());
            return;
        }
        benchmark::DoNotOptimize(report);
    }
    state.SetItemsProcessed(state.iterations() * 441000);
}
BENCHMARK(BM_CdProjectDdp10Seconds)->Unit(benchmark::kMillisecond);

/// Finds HDCD in 10 seconds of CD audio with HDCD codes, in blocks of 26 sectors as the rip gives them.
void BM_HdcdScan10Seconds(benchmark::State& state) {
    const auto audio = dub::test::hdcd_bytes(10.0);
    constexpr std::size_t block = 26 * 2352;
    for (auto _ : state) {
        dub::HdcdScan scan;
        for (std::size_t p = 0; p < audio.size(); p += block) {
            scan.add(std::span<const u8>(audio).subspan(p, std::min(block, audio.size() - p)));
        }
        benchmark::DoNotOptimize(scan.report());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(audio.size()));
}
BENCHMARK(BM_HdcdScan10Seconds)->Unit(benchmark::kMillisecond);

/// Writes the decoded 24-bit WAV file of 10 seconds of CD audio with HDCD codes.
void BM_WriteHdcdWav10Seconds(benchmark::State& state) {
    BenchDir dir("dub_bench_hdcd");
    const auto cd = dir.path() / "cd.wav";
    {
        auto w = dub::WavWriter::create(cd);
        if (!w.ok() || !w.value().write(dub::test::hdcd_bytes(10.0)).ok() || !w.value().finish().ok()) {
            state.SkipWithError("Cannot write the input file");
            return;
        }
    }
    for (auto _ : state) {
        auto made = dub::write_hdcd_wav(cd, dir.path() / "out.wav");
        benchmark::DoNotOptimize(made);
    }
    state.SetBytesProcessed(state.iterations() * 441000 * 4);
}
BENCHMARK(BM_WriteHdcdWav10Seconds)->Unit(benchmark::kMillisecond);

/// Rips an album of 10 s (three tracks) from an emulated disc. Argument 0 keeps WAV files, 1 encodes FLAC.
void BM_RipAlbum10Seconds(benchmark::State& state) {
    BenchDir dir("dub_bench_rip");
    dc::cd::test::EmulatedDisc disc({0, 250, 500}, 750);
    auto info = dub::identify_disc(disc.toc, {}, std::nullopt).value();
    info.pregaps = {0, 75, 75};
    const auto album = dub::empty_album(1, 3);
    dub::RipSettings settings;
    settings.output_dir = dir.path();
    settings.overwrite = true;
    settings.write_cue = false;
    settings.write_log = false;
    settings.date = "bench";
    if (state.range(0) == 0) {
        settings.codec = std::nullopt;
    }
    for (auto _ : state) {
        dc::cd::test::EmulatedReader reader(disc, true);
        auto report = dub::rip_album(reader, info, album, settings, std::nullopt);
        benchmark::DoNotOptimize(report.ok());
    }
    state.SetBytesProcessed(state.iterations() * 750 * 2352);
}
BENCHMARK(BM_RipAlbum10Seconds)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// The sectors of one minute.
constexpr s32 kMinute = 60 * 75;

/// Makes a TOC of one minute with three audio tracks.
dc::cd::Toc minute_toc(bool audio) {
    dc::cd::Toc toc;
    for (const s32 lba : {0, 1500, 3000}) {
        dc::cd::TocTrack t;
        t.number = static_cast<int>(toc.tracks.size()) + 1;
        t.lba = lba;
        t.audio = audio;
        toc.tracks.push_back(t);
    }
    toc.leadout = kMinute;
    return toc;
}

/// Measures the .cdg files of one minute of an emulated CD+G disc: the reads, the decode and the writes.
void BM_RipCdgMinute(benchmark::State& state) {
    BenchDir dir("dub_bench_cdg");
    dub::test::RawDisc disc(kMinute);
    disc.set_subchannel(dc::cd::encode_rw(dub::test::make_cdg_packs(kMinute), dc::cd::RwLayout::swap_delay));
    const auto toc = minute_toc(true);
    const dub::CdgFormat format{dc::cd::SubchannelMode::raw, dc::cd::RwLayout::swap_delay, 0};
    const std::vector<dub::TrackFile> files{
        {0, 1, 0, 1500, 0, 0}, {1, 2, 1500, 3000, 1500, 0}, {2, 3, 3000, kMinute, 3000, 0}};
    const std::vector<std::filesystem::path> outputs{dir.path() / "1.cdg", dir.path() / "2.cdg", dir.path() / "3.cdg"};
    dub::CdgSettings settings;
    settings.overwrite = true;
    for (auto _ : state) {
        benchmark::DoNotOptimize(dub::rip_cdg(disc, toc, format, files, outputs, settings));
    }
    state.SetItemsProcessed(static_cast<s64>(state.iterations()) * kMinute);
}
BENCHMARK(BM_RipCdgMinute)->Unit(benchmark::kMillisecond);

/// Measures the .mid files of one minute of an emulated CD+MIDI disc with a dense MIDI stream (110
/// bytes in each 12 packs): the reads, the decode, the MIDI parse and the writes.
void BM_RipMidiMinute(benchmark::State& state) {
    BenchDir dir("dub_bench_midi");
    std::vector<dc::cd::MidiByte> bytes;
    const auto packs = static_cast<dc::u64>(kMinute) * 4;
    for (dc::u64 p = 0; p < packs; p += 2) {
        bytes.push_back({p, static_cast<dc::u8>(0x90 | (p % 16))});
        bytes.push_back({p, static_cast<dc::u8>(p % 128)});
        bytes.push_back({p, static_cast<dc::u8>((p / 3) % 128)});
    }
    dub::test::RawDisc disc(kMinute);
    disc.set_subchannel(dc::cd::encode_rw(dc::cd::pack_midi(bytes, packs), dc::cd::RwLayout::swap_delay));
    const auto toc = minute_toc(true);
    dub::CdgFormat format{dc::cd::SubchannelMode::raw, dc::cd::RwLayout::swap_delay, 0};
    format.midi_packs = 1;
    const std::vector<dub::TrackFile> files{
        {0, 1, 0, 1500, 0, 0}, {1, 2, 1500, 3000, 1500, 0}, {2, 3, 3000, kMinute, 3000, 0}};
    const std::vector<std::filesystem::path> outputs{dir.path() / "1.cdg", dir.path() / "2.cdg", dir.path() / "3.cdg"};
    dub::CdgSettings settings;
    settings.overwrite = true;
    for (auto _ : state) {
        benchmark::DoNotOptimize(dub::rip_cdg(disc, toc, format, files, outputs, settings));
    }
    state.SetItemsProcessed(static_cast<s64>(state.iterations()) * kMinute);
}
BENCHMARK(BM_RipMidiMinute)->Unit(benchmark::kMillisecond);

/// Measures a disc image of one minute with two reads of each sector and the SUB file.
void BM_RipImageMinute(benchmark::State& state) {
    BenchDir dir("dub_bench_image");
    dub::test::RawDisc disc(kMinute);
    dub::DiscInfo info;
    info.toc = minute_toc(false);
    dub::ImageSettings settings;
    settings.bin = dir.path() / "disc.bin";
    settings.overwrite = true;
    for (auto _ : state) {
        benchmark::DoNotOptimize(dub::rip_image(disc, info, {}, settings));
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * kMinute * 2352);
}
BENCHMARK(BM_RipImageMinute)->Unit(benchmark::kMillisecond);

/// Measures a disc image of one minute of audio with one read of each sector and the read offset correction, which
/// moves each byte of the BIN file once more.
void BM_RipImageOffsetMinute(benchmark::State& state) {
    BenchDir dir("dub_bench_image_offset");
    dub::test::RawDisc disc(kMinute);
    dub::DiscInfo info;
    info.toc = minute_toc(true);
    dub::ImageSettings settings;
    settings.bin = dir.path() / "disc.bin";
    settings.overwrite = true;
    settings.write_sub = false;
    settings.min_equal_reads = 1;
    settings.read_offset = 667;
    for (auto _ : state) {
        benchmark::DoNotOptimize(dub::rip_image(disc, info, {}, settings));
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * kMinute * 2352);
}
BENCHMARK(BM_RipImageOffsetMinute)->Unit(benchmark::kMillisecond);

/// Measures the session scan of Explore › Files on a disc of two sessions: session 1 has 400 files of 4 KiB, and
/// session 2 keeps 200 of them. The scan finds the volumes and lists the 200 files that session 2 deleted.
void BM_FindEarlierSessionFiles(benchmark::State& state) {
    namespace fs = dc::fs;
    fs::IsoBuilder first;
    for (int i = 0; i < 400; ++i) {
        (void)first.add_file("/D" + std::to_string(i / 40) + "/F" + std::to_string(i) + ".BIN", 4096, {},
                             fs::bytes_reader(std::vector<u8>(4096, static_cast<u8>(i))));
    }
    fs::MemorySink sink1(2048);
    auto r1 = first.build(sink1, {});
    std::vector<u8> disc = sink1.take();
    fs::IsoBuilder second;
    {
        fs::MemorySource old_source(disc, 2048);
        auto old = fs::open_iso9660(old_source);
        for (int i = 0; old.ok() && i < 400; i += 2) {
            const std::string path = "/D" + std::to_string(i / 40) + "/F" + std::to_string(i) + ".BIN";
            if (auto e = old.value().find(path); e.ok()) {
                (void)second.add_existing_file(path, e.value().size, {}, e.value().extents);
            }
        }
    }
    fs::IsoBuildOptions o;
    o.session_start = (r1.ok() ? r1.value().blocks : 0) + fs::kSessionGap;
    fs::MemorySink sink2(2048);
    (void)second.build(sink2, o);
    disc.resize(static_cast<usize>(o.session_start) * 2048, 0);
    const std::vector<u8> s2 = sink2.take();
    disc.insert(disc.end(), s2.begin(), s2.end());
    dub::BrowseTrack track;
    track.start = o.session_start;
    track.end = disc.size() / 2048;
    track.session_starts = std::vector<dc::u64>{0, o.session_start};
    auto browser = dub::open_source_browser(std::make_unique<fs::MemorySource>(std::move(disc), 2048), track);
    if (!browser.ok()) {
        state.SkipWithError("open_source_browser failed");
        return;
    }
    dub::RecoverScan scan;
    scan.deleted = false;
    usize files = 0;
    for (auto _ : state) {
        auto found = browser.value()->find_recoverable(scan);
        if (!found.ok()) {
            state.SkipWithError("find_recoverable failed");
            break;
        }
        files = found.value().entries.size();
        benchmark::DoNotOptimize(found);
    }
    state.counters["files"] = static_cast<double>(files);
}
BENCHMARK(BM_FindEarlierSessionFiles)->Unit(benchmark::kMillisecond);

/// Measures the text view of the preview: 64 KiB of UTF-8 text with CR LF line ends and some bad bytes.
void BM_PreviewText64K(benchmark::State& state) {
    std::vector<u8> text;
    while (text.size() < (usize{64} << 10U)) {
        for (const char c : std::string_view("Caf\xC3\xA9 line with text\r\n\xFF")) {
            text.push_back(static_cast<u8>(c));
        }
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(dub::preview_kind("notes.txt", std::span<const u8>(text).first(64)));
        benchmark::DoNotOptimize(dub::preview_text(text));
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(text.size()));
}
BENCHMARK(BM_PreviewText64K)->Unit(benchmark::kMicrosecond);

/// Encodes a 16Base Photo CD picture (3072 x 2048 RGB, 18 MiB) as a PNG file in memory. The Photo CD copy does this
/// for each picture at the largest size. The picture is a gradient with texture, as a scan has.
void BM_PhotoCdPng16Base(benchmark::State& state) {
    dc::fs::PcdRgb picture{3072, 2048, {}};
    picture.rgb.resize(std::size_t{3072} * 2048 * 3);
    for (std::size_t i = 0; i < picture.rgb.size(); ++i) {
        const std::size_t pixel = i / 3;
        const std::size_t x = pixel % 3072;
        const std::size_t y = pixel / 3072;
        picture.rgb[i] = static_cast<dc::u8>((x / 12 + y / 8 + (i % 3) * 40 + ((x ^ y) & 7)) & 0xFF);
    }
    for (auto _ : state) {
        auto png = dc::dub::encode_png(picture);
        benchmark::DoNotOptimize(png.value().data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(picture.rgb.size()));
}
BENCHMARK(BM_PhotoCdPng16Base)->Unit(benchmark::kMillisecond);

/// Makes a Photo CD disc image from two PNG pictures (1600 x 1200, one of them portrait) at Base: the picture read,
/// the fit, the encode, the temporary Image Pacs and the raw Mode 2 sectors of the disc.
void BM_PhotoCdMakeTwoPictures(benchmark::State& state) {
    BenchDir dir("dub_bench_photo_cd_make");
    dub::PhotoCdMakeSettings settings;
    for (const auto& [w, h] : {std::pair<dc::u32, dc::u32>{1600, 1200}, {1200, 1600}}) {
        dc::fs::PcdRgb picture{w, h, {}};
        picture.rgb.resize(std::size_t{w} * h * 3);
        for (std::size_t i = 0; i < picture.rgb.size(); ++i) {
            picture.rgb[i] = static_cast<dc::u8>((i / 3 % w / 7 + i / 3 / w / 5 + (i % 3) * 50) & 0xFF);
        }
        const auto file = dir.path() / ("p" + std::to_string(w) + ".png");
        const auto png = dc::dub::encode_png(picture).value();
        std::ofstream(file, std::ios::binary)
            .write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        settings.pictures.push_back(file);
    }
    settings.output = dir.path() / "DISC.BIN";
    settings.level = dc::fs::PcdLevel::base;
    settings.overwrite = true;
    settings.created = 0;
    for (auto _ : state) {
        auto report = dub::make_photo_cd(settings);
        benchmark::DoNotOptimize(report.value().sectors);
    }
    state.SetItemsProcessed(state.iterations() * 2);
}
BENCHMARK(BM_PhotoCdMakeTwoPictures)->Unit(benchmark::kMillisecond);

/// Fits a 16Base picture (3072 x 2048) into the CD-i screen and codes it as DYUV, as the make does
/// for each picture of the CD-i viewer.
void BM_PhotoCdCdiPicture(benchmark::State& state) {
    dc::fs::PcdRgb picture{3072, 2048, {}};
    picture.rgb.resize(std::size_t{3072} * 2048 * 3);
    for (std::size_t i = 0; i < picture.rgb.size(); ++i) {
        picture.rgb[i] = static_cast<dc::u8>((i / 3 % 3072 / 13 + i / 3 / 3072 / 9 + (i % 3) * 60) & 0xFF);
    }
    for (auto _ : state) {
        auto file = dub::photo_cd_cdi_picture(picture);
        benchmark::DoNotOptimize(file.value().data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_PhotoCdCdiPicture)->Unit(benchmark::kMillisecond);

/// Makes the CDI folder of a Video CD with 98 tracks, a menu that selects each track and a play
/// list for each track: the checks, the play index and the player module.
void BM_VcdCdiFolder98Tracks(benchmark::State& state) {
    dub::VcdCdiPlan plan;
    dub::VcdCdiList menu;
    menu.kind = dub::VcdCdiListKind::selection;
    menu.background = 0;
    plan.items.push_back({"SEGMENT/ITEM0001.DAT", 0, 0, 2, dub::kVcdNoChannel, true, 0});
    for (dc::u16 t = 0; t < 98; ++t) {
        const std::string name = "MPEGAV/AVSEQ" + std::to_string(t / 10) + std::to_string(t % 10) + ".DAT";
        plan.items.push_back({name, 0, 0, 1, 1, false, static_cast<dc::u16>(t + 2)});
        dub::VcdCdiList list;
        list.refs = {static_cast<dc::u16>(t + 1)};
        list.return_list = 0;
        menu.refs.push_back(static_cast<dc::u16>(t + 1));
        plan.lists.push_back(list);
    }
    plan.lists.insert(plan.lists.begin(), menu);
    plan.first_list = 0;
    for (auto _ : state) {
        auto files = dub::vcd_cdi_folder(plan);
        benchmark::DoNotOptimize(files.value().data());
    }
    state.SetItemsProcessed(state.iterations() * 98);
}
BENCHMARK(BM_VcdCdiFolder98Tracks)->Unit(benchmark::kMicrosecond);

/// Reads a DSF file of 10 s of stereo DSD64 and converts it to 44.1 kHz PCM, as a CD master does for a DSD track.
void BM_DsdFileToPcm10Seconds(benchmark::State& state) {
    BenchDir dir("dub_bench_dsd_input");
    std::vector<dc::f32> pcm(441000 * 2);
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        pcm[i] = 0.25F * static_cast<dc::f32>(std::sin(static_cast<double>(i / 2) * 0.0627));
    }
    auto modulator = dc::dsp::PcmToDsd::make(44100, dc::formats::kDsd64Rate, 2).value();
    dc::formats::DsdAudio dsd;
    dsd.channels.resize(2);
    modulator.process(pcm, dsd.channels);
    modulator.finish(dsd.channels);
    dsd.samples = dsd.channels[0].size() * 8;
    const auto file = dir.path() / "ten.dsf";
    if (!dc::formats::write_dsf(file, dsd).ok()) {
        state.SkipWithError("Cannot write the DSF file");
        return;
    }
    for (auto _ : state) {
        auto out = dub::read_dsd_as_pcm(file, 44100);
        benchmark::DoNotOptimize(out.value().audio.samples.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(dsd.channels[0].size() * 2));
}
BENCHMARK(BM_DsdFileToPcm10Seconds)->Unit(benchmark::kMillisecond);

/// Gives the audio stream of a CUE sheet with a 30 s WAV file to the writer in 26-sector parts, as a
/// burn does: the decode and the conversion to 16-bit samples.
void BM_CueBurnStream30Seconds(benchmark::State& state) {
    BenchDir dir("dub_bench_cue_burn");
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.resize(std::size_t{44100} * 30 * 2);
    for (std::size_t i = 0; i < audio.samples.size(); ++i) {
        audio.samples[i] = 0.25F * static_cast<dc::f32>(std::sin(static_cast<double>(i / 2) * 0.0627));
    }
    if (!dc::formats::write_wav(dir.path() / "a.wav", audio, dc::formats::SampleFormat::int16).ok()) {
        state.SkipWithError("Cannot write the WAV file");
        return;
    }
    std::ofstream(dir.path() / "a.cue") << "FILE a.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n";
    auto plan = dub::read_cue_burn(dir.path() / "a.cue");
    if (!plan.ok()) {
        state.SkipWithError("Cannot plan the CUE sheet");
        return;
    }
    const auto sectors = static_cast<std::size_t>(dc::cd::layout_sectors(plan.value().layout));
    std::vector<dc::u8> part(std::size_t{26} * 2352);
    for (auto _ : state) {
        auto source = dub::burn_stream(plan.value());
        for (std::size_t done = 0; done < sectors; done += 26) {
            const auto count = std::min<std::size_t>(26, sectors - done);
            auto ok = source(std::span<dc::u8>(part).first(count * 2352));
            benchmark::DoNotOptimize(ok.ok());
        }
        benchmark::DoNotOptimize(part.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(sectors * 2352));
}
BENCHMARK(BM_CueBurnStream30Seconds)->Unit(benchmark::kMillisecond);

/// Gives the audio stream and the R-W sub-channel of a CUE sheet with a 30 s CD+G BIN file (2448-byte
/// sectors), as the writer reads them: 26 sectors at a time.
void BM_CueBurnCdg30Seconds(benchmark::State& state) {
    BenchDir dir("dub_bench_cue_burn_cdg");
    constexpr std::size_t kSectors = 30 * 75;
    {
        std::vector<char> bytes(kSectors * 2448);
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            bytes[i] = static_cast<char>((i * 31U) & 0x3FU);
        }
        std::ofstream(dir.path() / "a.bin", std::ios::binary)
            .write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    std::ofstream(dir.path() / "a.cue") << "FILE a.bin BINARY\nTRACK 01 CDG\nINDEX 01 00:00:00\n";
    auto plan = dub::read_cue_burn(dir.path() / "a.cue");
    if (!plan.ok()) {
        state.SkipWithError("Cannot plan the CUE sheet");
        return;
    }
    std::vector<dc::u8> audio(std::size_t{26} * 2352);
    std::vector<dc::u8> sub(std::size_t{26} * 96);
    for (auto _ : state) {
        auto source = dub::burn_stream(plan.value());
        auto subcode = dub::burn_subcode(plan.value());
        for (std::size_t done = 0; done < kSectors; done += 26) {
            const auto count = std::min<std::size_t>(26, kSectors - done);
            benchmark::DoNotOptimize(source(std::span<dc::u8>(audio).first(count * 2352)).ok());
            benchmark::DoNotOptimize(subcode(std::span<dc::u8>(sub).first(count * 96)).ok());
        }
        benchmark::DoNotOptimize(sub.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(kSectors * 2448));
}
BENCHMARK(BM_CueBurnCdg30Seconds)->Unit(benchmark::kMillisecond);

/// Reads 10 s of a one-track emulated disc to a copy image: the layout scan, the secure read with two
/// reads of each sector, and the BIN file.
void BM_CopyImage10Seconds(benchmark::State& state) {
    BenchDir dir("dub_bench_copy_image");
    dc::cd::test::EmulatedDisc disc({0}, 750);
    dc::cd::test::EmulatedReader reader(disc, true);
    dub::CopySource source;
    source.toc = disc.toc;
    source.reader = &reader;
    source.q = [](dc::s32 lba) -> dc::Result<dc::cd::QSubchannel> {
        dc::cd::QSubchannel q;
        q.crc_ok = true;
        q.kind = dc::cd::QKind::position;
        q.track = 1;
        q.index = 1;
        q.absolute = lba;
        q.relative = lba;
        return q;
    };
    dub::CopySettings settings;
    settings.temp_dir = dir.path();
    settings.rip.defeat_cache = false;
    settings.scan.find_isrc = false;
    for (auto _ : state) {
        auto image = dub::read_copy_image(source, settings);
        benchmark::DoNotOptimize(image.value().layout.tracks.size());
    }
    state.SetBytesProcessed(state.iterations() * std::int64_t{750} * 2352);
}
BENCHMARK(BM_CopyImage10Seconds)->Unit(benchmark::kMillisecond);

/// Verifies 10 s of a one-track emulated disc against its image: the shift search, the comparison
/// of each sector, and the MD5 of the image and of the disc.
void BM_VerifyDisc10Seconds(benchmark::State& state) {
    dc::cd::test::EmulatedDisc disc({0}, 750);
    dc::cd::test::EmulatedReader reader(disc, false);
    dc::cd::DiscLayout layout;
    dc::cd::BurnTrack track;
    track.sectors = 750;
    layout.tracks.push_back(track);
    const auto audio = disc.bytes(0, std::int64_t{750} * 2352);
    for (auto _ : state) {
        std::size_t position = 0;
        const dc::cd::BurnSource source = [&](std::span<dc::u8> out) -> dc::Result<void> {
            std::copy_n(audio.begin() + static_cast<std::ptrdiff_t>(position), out.size(), out.begin());
            position += out.size();
            return {};
        };
        auto result = dub::verify_against(reader, layout, source);
        benchmark::DoNotOptimize(result.value().disc_md5.size());
    }
    state.SetBytesProcessed(state.iterations() * std::int64_t{750} * 2352);
}
BENCHMARK(BM_VerifyDisc10Seconds)->Unit(benchmark::kMillisecond);

/// Burns a 16 MiB data image file to an emulated DVD+R: the file read, the ISO check and the write.
void BM_BurnDataImage16MiB(benchmark::State& state) {
    const auto file = std::filesystem::temp_directory_path() / "dub_bench_data.iso";
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        const std::vector<char> block(1 << 20, 'd');
        for (int i = 0; i < 16; ++i) {
            out.write(block.data(), static_cast<std::streamsize>(block.size()));
        }
    }
    for (auto _ : state) {
        auto burner = std::make_shared<dc::cd::test::BurnerState>();
        burner->profile = dc::cd::profile::dvd_plus_r;
        burner->last_lead_out = 2295104;
        auto drive = dc::cd::test::make_drive(burner);
        auto result = dub::burn_data_image(drive, file, {});
        if (!result.ok()) {
            state.SkipWithError("burn_data_image failed");
            break;
        }
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
    state.SetBytesProcessed(state.iterations() * std::int64_t{16} * (1 << 20));
}
BENCHMARK(BM_BurnDataImage16MiB)->Unit(benchmark::kMillisecond);

/// Burns a CUE sheet with one Mode 1 track of 7200 raw sectors (about 16 MiB) to an emulated CD-R and verifies
/// it: the image read, the session-at-once write and the READ (10) compare of each data sector.
void BM_BurnDiscImage16MiB(benchmark::State& state) {
    const auto folder = std::filesystem::temp_directory_path() / "dub_bench_disc_image";
    std::filesystem::create_directories(folder);
    {
        std::ofstream out(folder / "data.bin", std::ios::binary | std::ios::trunc);
        std::vector<char> sector(2352, 'd');
        sector[15] = 1;
        for (int i = 0; i < 7200; ++i) {
            out.write(sector.data(), static_cast<std::streamsize>(sector.size()));
        }
    }
    std::ofstream(folder / "data.cue") << "FILE \"data.bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n";
    dub::ImageBurnSettings settings;
    settings.verify = true;
    for (auto _ : state) {
        auto burner = std::make_shared<dc::cd::test::BurnerState>();
        auto drive = dc::cd::test::make_drive(burner);
        auto result = dub::burn_image(drive, folder / "data.cue", settings);
        if (!result.ok()) {
            state.SkipWithError("burn_image failed");
            break;
        }
    }
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    state.SetBytesProcessed(state.iterations() * std::int64_t{7200} * 2352);
}
BENCHMARK(BM_BurnDiscImage16MiB)->Unit(benchmark::kMillisecond);

/// Extracts all files of a 16 MiB volume (one file of 16 MiB and 64 small files) with the image browser: from an ISO
/// file (argument 0) and from a BIN/CUE copy with raw 2352-byte sectors (argument 1).
void BM_ExtractImage16MiB(benchmark::State& state) {
    const auto folder = std::filesystem::temp_directory_path() / "dub_bench_extract";
    std::filesystem::create_directories(folder);
    const std::vector<dc::u8> big(std::size_t{16} << 20, 'x');
    const std::vector<dc::u8> small(3000, 's');
    {
        dc::fs::IsoBuilder builder;
        const dc::fs::DateTime date{2026, 12, 14, 0, 0, 0, 0};
        (void)builder.add_file("/big.bin", big.size(), date, dc::fs::bytes_reader(big));
        for (int i = 0; i < 64; ++i) {
            (void)builder.add_file("/small/file " + std::to_string(i) + ".txt", small.size(), date,
                                   dc::fs::bytes_reader(small));
        }
        auto sink = dc::fs::FileSink::create(folder / "in.iso", 2048);
        if (!sink.ok() || !builder.build(*sink.value(), {}).ok()) {
            state.SkipWithError("The ISO build failed");
            return;
        }
    }
    auto image = folder / "in.iso";
    if (state.range(0) == 1) {
        dub::ImageConvertSettings settings;
        settings.input = folder / "in.iso";
        settings.output = folder / "copy.cue";
        settings.overwrite = true;
        if (!dub::convert_image(settings).ok()) {
            state.SkipWithError("The BIN/CUE copy failed");
            return;
        }
        image = folder / "copy.cue";
    }
    for (auto _ : state) {
        auto browser = dub::open_image_browser(image);
        if (!browser.ok() || !browser.value()->extract("/", folder / "out").ok()) {
            state.SkipWithError("The extract failed");
            break;
        }
    }
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(big.size() + 64 * small.size()));
}
BENCHMARK(BM_ExtractImage16MiB)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Writes a 16 MiB image file to two drives in memory and verifies them: the file read, the writes, the
/// read back and the MD5 of each drive.
void BM_UsbWrite16MiBTwoDrives(benchmark::State& state) {
    const auto file = std::filesystem::temp_directory_path() / "dub_bench_usb.img";
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        const std::vector<char> block(1 << 20, 'u');
        for (int i = 0; i < 16; ++i) {
            out.write(block.data(), static_cast<std::streamsize>(block.size()));
        }
    }
    dc::fs::MemoryDrive first(std::uint64_t{32} << 20);
    dc::fs::MemoryDrive second(std::uint64_t{32} << 20);
    const std::vector<dub::UsbTarget> targets{{"first", &first}, {"second", &second}};
    for (auto _ : state) {
        auto result = dub::write_usb_image(file, targets);
        if (!result.ok() || !result.value().ok()) {
            state.SkipWithError("write_usb_image failed");
            break;
        }
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
    state.SetBytesProcessed(state.iterations() * std::int64_t{16} * (1 << 20));
}
BENCHMARK(BM_UsbWrite16MiBTwoDrives)->Unit(benchmark::kMillisecond);

/// Makes a drive in memory bootable with UEFI from a 16 MiB ISO of 200 files and verifies it: the ISO walk and
/// reads, the FAT32 volume, and the read back of each file. Argument 0 reads the files from ISO 9660 and Joliet;
/// argument 1 reads them from UDF, as for a Windows ISO; argument 2 also makes the NTFS partition with all the
/// files (the layout of an ISO with a file of 4 GiB or more).
void BM_UsbUefi16MiB(benchmark::State& state) {
    const auto root = std::filesystem::temp_directory_path() / "dub_bench_uefi";
    std::filesystem::create_directories(root / "tree" / "EFI" / "BOOT");
    const std::vector<char> block(80 << 10, 'e');
    for (int i = 0; i < 200; ++i) {
        std::ofstream(root / "tree" / ("file " + std::to_string(i) + ".bin"), std::ios::binary)
            .write(block.data(), static_cast<std::streamsize>(block.size()));
    }
    std::ofstream(root / "tree" / "EFI" / "BOOT" / "BOOTX64.EFI") << "efi";
    dub::DataBuildSettings build;
    build.sources = {root / "tree"};
    build.output = root / "live.iso";
    build.systems = state.range(0) == 0 ? dub::FileSystems::iso9660_joliet : dub::FileSystems::udf;
    if (!dub::build_data_image(build).ok()) {
        state.SkipWithError("build_data_image failed");
        return;
    }
    dc::fs::MemoryDrive drive(std::uint64_t{128} << 20);
    dub::UsbWriteSettings settings;
    settings.mode = dub::UsbWriteMode::uefi;
    settings.ntfs = state.range(0) == 2;
    for (auto _ : state) {
        auto result = dub::write_usb_image(build.output, {{"drive", &drive}}, settings);
        if (!result.ok() || !result.value().ok()) {
            state.SkipWithError("write_usb_image failed");
            break;
        }
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    state.SetBytesProcessed(state.iterations() * std::int64_t{200} * (80 << 10));
}
BENCHMARK(BM_UsbUefi16MiB)->Arg(0)->Arg(1)->Arg(2)->Unit(benchmark::kMillisecond);

/// Converts a 16 MiB ISO file (8192 sectors) to BIN/CUE: each sector is encoded as a raw Mode 1 sector. With
/// argument 1 it also writes the MD5, SHA-1 and SHA-256 checksum files.
void BM_ConvertImage16MiB(benchmark::State& state) {
    const auto folder = std::filesystem::temp_directory_path() / "dub_bench_convert";
    std::filesystem::create_directories(folder);
    {
        std::vector<dc::u8> iso(std::size_t{8192} * 2048);
        for (std::size_t i = 0; i < iso.size(); ++i) {
            iso[i] = static_cast<dc::u8>(i * 31 + (i >> 11));
        }
        std::ofstream out(folder / "in.iso", std::ios::binary);
        out.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    dub::ImageConvertSettings settings;
    settings.input = folder / "in.iso";
    settings.output = folder / "out.cue";
    settings.overwrite = true;
    if (state.range(0) != 0) {
        settings.checksums = dub::ChecksumKinds{}
                                 .with(dub::ChecksumKind::md5)
                                 .with(dub::ChecksumKind::sha1)
                                 .with(dub::ChecksumKind::sha256);
    }
    for (auto _ : state) {
        auto report = dub::convert_image(settings);
        if (!report.ok()) {
            state.SkipWithError("The conversion failed");
            break;
        }
        benchmark::DoNotOptimize(report.value().files.size());
    }
    state.SetBytesProcessed(state.iterations() * std::int64_t{8192} * 2352);
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_ConvertImage16MiB)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Converts 10 s of 24-bit 44.1 kHz stereo WAV: argument 0 to 16-bit FLAC with shaped dither, argument 1 to 24-bit
/// WAV at 48 kHz (the FFmpeg resampler), argument 2 to DSD64 in a DSF file (the modulator of core).
void BM_ConvertAudio10s(benchmark::State& state) {
    const auto folder = std::filesystem::temp_directory_path() / "dub_bench_audio";
    std::filesystem::create_directories(folder);
    constexpr std::size_t kFrames = 441'000;
    {
        dc::formats::PcmAudio audio;
        audio.sample_rate = 44'100;
        audio.channels = 2;
        audio.samples.resize(kFrames * 2);
        for (std::size_t i = 0; i < audio.samples.size(); ++i) {
            audio.samples[i] = static_cast<float>(0.5 * std::sin(static_cast<double>(i) * 0.031));
        }
        (void)dc::formats::write_wav(folder / "in.wav", audio, dc::formats::SampleFormat::int24);
    }
    dub::AudioConvertSettings settings;
    settings.inputs = {folder / "in.wav"};
    settings.output_dir = folder / "out";
    settings.overwrite = true;
    settings.keep_tags = false;
    switch (state.range(0)) {
        case 0:
            settings.format = dub::AudioOutput::flac;
            settings.bits = 16;
            settings.dither = dub::AudioDither::shaped;
            break;
        case 1:
            settings.format = dub::AudioOutput::wav;
            settings.sample_rate = 48'000;
            break;
        default: settings.format = dub::AudioOutput::dsf; break;
    }
    for (auto _ : state) {
        auto report = dub::convert_audio(settings);
        if (!report.ok() || report.value().failed() != 0) {
            state.SkipWithError("The conversion failed");
            break;
        }
        benchmark::DoNotOptimize(report.value().files.size());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(kFrames * 2 * 3));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_ConvertAudio10s)->Arg(0)->Arg(1)->Arg(2)->Unit(benchmark::kMillisecond);

/// Calculates all twenty digests of a 16 MiB file in one read: the cost of "--checksums" for each output file.
void BM_AllChecksums16MiB(benchmark::State& state) {
    const auto file = std::filesystem::temp_directory_path() / "dub_bench_checksums.bin";
    {
        std::vector<char> bytes(std::size_t{16} << 20);
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            bytes[i] = static_cast<char>(i * 131 + (i >> 9));
        }
        std::ofstream(file, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    for (auto _ : state) {
        auto d = dub::digest_file(file, dub::ChecksumKinds::all());
        if (!d.ok()) {
            state.SkipWithError("The checksum failed");
            break;
        }
        benchmark::DoNotOptimize(d.value().hex.size());
    }
    state.SetBytesProcessed(state.iterations() * (std::int64_t{16} << 20));
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
}
BENCHMARK(BM_AllChecksums16MiB)->Unit(benchmark::kMillisecond);

/// Writes the SHA-256 and SFV files of a folder of 64 files of 256 KiB (16 MiB), then checks the SHA-256 file: the
/// work of the "Create checksums" and "Check checksums" menu items of the file manager. Argument 0 writes, argument 1
/// checks.
void BM_ChecksumFolder16MiB(benchmark::State& state) {
    const auto folder = std::filesystem::temp_directory_path() / "dub_bench_checksum_folder";
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    std::filesystem::create_directories(folder / "sub");
    std::vector<char> bytes(std::size_t{256} << 10);
    for (int f = 0; f < 64; ++f) {
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            bytes[i] = static_cast<char>(i * 131 + (i >> 9) + static_cast<std::size_t>(f));
        }
        const auto file = (f % 2 == 0 ? folder : folder / "sub") / ("file" + std::to_string(f) + ".bin");
        std::ofstream(file, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    dub::ChecksumKinds kinds;
    kinds.set(dub::ChecksumKind::sha256);
    kinds.set(dub::ChecksumKind::crc32);
    auto plan = dub::plan_checksums({folder});
    if (!plan.ok() || !dub::make_checksums(plan.value(), kinds).ok()) {
        state.SkipWithError("The checksum files were not written");
        return;
    }
    const bool check = state.range(0) == 1;
    for (auto _ : state) {
        if (check) {
            auto c = dub::check_checksum_file(plan.value().main.string() + ".sha256");
            if (!c.ok() || !c.value().all_ok()) {
                state.SkipWithError("The check failed");
                break;
            }
            benchmark::DoNotOptimize(c.value().entries.size());
        } else {
            auto p = dub::plan_checksums({folder});
            auto run = p.ok() ? dub::make_checksums(p.value(), kinds) : dc::Result<dub::ChecksumRun>(p.error());
            if (!run.ok()) {
                state.SkipWithError("The checksum files were not written");
                break;
            }
            benchmark::DoNotOptimize(run.value().written.size());
        }
    }
    state.SetBytesProcessed(state.iterations() * (std::int64_t{16} << 20));
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_ChecksumFolder16MiB)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Checks a BIN/CUE image of two audio tracks (about 16 MiB) against a DAT of 10,000 games: the CRC-32, MD5, SHA-1
/// and SHA-256 of each track, and the look-up of the tracks.
void BM_CheckImage16MiB(benchmark::State& state) {
    const auto folder = std::filesystem::temp_directory_path() / "dub_bench_check";
    std::filesystem::create_directories(folder);
    constexpr std::size_t kSectors = 7134;
    {
        std::vector<char> bin(kSectors * 2352);
        for (std::size_t i = 0; i < bin.size(); ++i) {
            bin[i] = static_cast<char>(i * 131 + (i >> 9));
        }
        std::ofstream(folder / "disc.bin", std::ios::binary)
            .write(bin.data(), static_cast<std::streamsize>(bin.size()));
        std::ofstream(folder / "disc.cue") << "FILE \"disc.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
                                              "  TRACK 02 AUDIO\n    INDEX 01 00:40:00\n";
    }
    dub::Dat dat;
    dat.name = "Bench";
    for (int g = 0; g < 10'000; ++g) {
        dub::DatGame game;
        game.name = "Game " + std::to_string(g);
        game.roms.push_back({"Track 1.bin", 1000, "00000000", "", std::to_string(g), ""});
        dat.games.push_back(std::move(game));
    }
    const dub::DatIndex index({std::move(dat)});
    for (auto _ : state) {
        auto check = dub::check_disc_image(folder / "disc.cue", {}, index);
        if (!check.ok()) {
            state.SkipWithError("The check failed");
            break;
        }
        benchmark::DoNotOptimize(check.value().items.size());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(kSectors * 2352));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_CheckImage16MiB)->Unit(benchmark::kMillisecond);

/// Checks 250 MP3 files of 64 KiB each (CBR frames without a tag, the slowest scan), as the plan of an MP3 disc
/// does each time the list changes.
void BM_CheckMp3Disc250Files(benchmark::State& state) {
    const BenchDir dir("dub_bench_mp3_disc");
    std::vector<dc::u8> frames;
    while (frames.size() + 417 <= 64 * 1024) {
        const usize at = frames.size();
        frames.resize(at + 417, 0x55);
        frames[at] = 0xFF;
        frames[at + 1] = 0xFB;
        frames[at + 2] = 0x90;
        frames[at + 3] = 0x40;
    }
    std::vector<std::string> folders;
    std::vector<std::pair<std::string, std::filesystem::path>> files;
    for (int i = 0; i < 250; ++i) {
        const std::string folder = "/Album " + std::to_string(i / 12);
        if (i % 12 == 0) {
            folders.push_back(folder);
        }
        const auto disk = dir.path() / ("song" + std::to_string(i) + ".mp3");
        std::ofstream(disk, std::ios::binary)
            .write(reinterpret_cast<const char*>(frames.data()), static_cast<std::streamsize>(frames.size()));
        files.emplace_back(folder + "/" + dub::numbered_name("Song.mp3", static_cast<usize>(i % 12), 12), disk);
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(dub::check_mp3_disc(folders, files));
    }
    state.SetItemsProcessed(state.iterations() * 250);
}
BENCHMARK(BM_CheckMp3Disc250Files)->Unit(benchmark::kMillisecond);

/// Sorts 1000 file names in natural order and gives each its play number.
void BM_NumberMp3Names1000(benchmark::State& state) {
    std::vector<std::string> names;
    for (int i = 0; i < 1000; ++i) {
        names.push_back("Artist - Track " + std::to_string((i * 7919) % 1000) + ".mp3");
    }
    for (auto _ : state) {
        auto sorted = names;
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return dub::natural_less(a, b); });
        for (usize i = 0; i < sorted.size(); ++i) {
            benchmark::DoNotOptimize(dub::numbered_name(sorted[i], i, sorted.size()));
        }
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_NumberMp3Names1000);

/// Moves 64 MiB up by 1 MiB on a memory drive: the overlap makes copy_sectors() copy from the end.
void BM_CopySectors64MiB(benchmark::State& state) {
    dc::fs::MemoryDrive drive(std::uint64_t{80} << 20);
    for (auto _ : state) {
        benchmark::DoNotOptimize(dub::copy_sectors(drive, 2048, 4096, (std::uint64_t{64} << 20) / 512));
    }
    state.SetBytesProcessed(state.iterations() * (std::int64_t{64} << 20));
}
BENCHMARK(BM_CopySectors64MiB)->Unit(benchmark::kMillisecond);

/// Erases 64 MiB of a memory drive: argument 0 with zeros and the check, 1 with random bytes (the xoshiro256** fill).
void BM_EraseSectors64MiB(benchmark::State& state) {
    dc::fs::MemoryDrive drive(std::uint64_t{64} << 20);
    const auto mode = state.range(0) == 0 ? dub::EraseMode::zeros : dub::EraseMode::random;
    for (auto _ : state) {
        benchmark::DoNotOptimize(dub::erase_sectors(drive, 0, (std::uint64_t{64} << 20) / 512, mode));
    }
    state.SetBytesProcessed(state.iterations() * (std::int64_t{64} << 20));
}
BENCHMARK(BM_EraseSectors64MiB)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Writes a fragmented erase plan to a memory drive of 64 MiB: 4096 ranges of 4 KiB every 8 KiB (32 MiB of the drive,
/// 16 MiB written over) with random bytes, and 2048 record patches of 32 bytes in 64 sectors. It measures the sector
/// runs, the passes over many short ranges and the grouping of the patches by sector.
void BM_WriteErasePlanFragmented(benchmark::State& state) {
    dc::fs::MemoryDrive drive(std::uint64_t{64} << 20);
    dc::fs::ErasePlan plan;
    for (std::uint64_t i = 0; i < 4096; ++i) {
        plan.data.push_back({(std::uint64_t{1} << 20) + i * 8192, 4096});
    }
    for (std::uint64_t i = 0; i < 2048; ++i) {
        plan.remove.push_back({std::uint64_t{512} * 64 + i * 16, std::vector<dc::u8>(32, 0xE5)});
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(dub::write_erase_plan(drive, plan, dub::EraseMode::random));
    }
    state.SetBytesProcessed(state.iterations() * (std::int64_t{16} << 20));
}
BENCHMARK(BM_WriteErasePlanFragmented)->Unit(benchmark::kMillisecond);

/// Queues a new GPT, 32 partitions, a change of each and an undo of each change: the queue of the Partitions page.
void BM_PartitionPlan32(benchmark::State& state) {
    for (auto _ : state) {
        dub::PartitionPlan plan(std::nullopt, std::uint64_t{1} << 30, 512);
        (void)plan.push(dub::PartitionOp::new_table(dc::fs::PartitionScheme::gpt));
        for (int i = 0; i < 32; ++i) {
            dc::fs::LayoutEntry entry;
            entry.sectors = 2048;
            entry.mbr_type = 0x83;
            (void)plan.push(dub::PartitionOp::create(entry));
        }
        for (dc::u32 n = 1; n <= 32; ++n) {
            auto fields = *plan.preview()->find(n);
            fields.name = "part";
            (void)plan.push(dub::PartitionOp::change(n, fields));
        }
        for (int i = 0; i < 32; ++i) {
            plan.undo();
        }
        auto entries = plan.preview()->entries().size();
        benchmark::DoNotOptimize(entries);
    }
}
BENCHMARK(BM_PartitionPlan32)->Unit(benchmark::kMillisecond);

/// Classifies 1024 raw sectors of a CD image for the sector map: the sync check, the EDC of each Mode 1 sector and
/// the check of the user data for zeros. Arg 1 checks the EDC (a raw BIN image); arg 0 has only the user data (an ISO
/// image). This is the hot path of map_disc_image() after the read.
void BM_ClassifyRawSectors(benchmark::State& state) {
    const bool raw = state.range(0) != 0;
    std::vector<dc::u8> sectors(std::size_t{1024} * dc::fs::kRawSectorBytes);
    std::vector<dc::u8> user(dc::fs::kUserSectorBytes);
    for (std::size_t n = 0; n < 1024; ++n) {
        for (std::size_t i = 0; i < user.size(); ++i) {
            user[i] = static_cast<dc::u8>(i * 13 + n);
        }
        dc::fs::encode_mode1_sector(static_cast<dc::u32>(n), std::span<const dc::u8, dc::fs::kUserSectorBytes>(user),
                                    std::span<dc::u8, dc::fs::kRawSectorBytes>(
                                        sectors.data() + n * dc::fs::kRawSectorBytes, dc::fs::kRawSectorBytes));
    }
    for (auto _ : state) {
        std::size_t data = 0;
        for (std::size_t n = 0; n < 1024; ++n) {
            const auto c =
                dc::dub::classify_raw_sector(std::span<const dc::u8, dc::fs::kRawSectorBytes>(
                                                 sectors.data() + n * dc::fs::kRawSectorBytes, dc::fs::kRawSectorBytes),
                                             dc::fs::TrackMode::mode1, raw);
            data += c == dc::dub::SectorClass::mode1 ? 1U : 0U;
        }
        benchmark::DoNotOptimize(data);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 1024 * dc::fs::kRawSectorBytes);
}
BENCHMARK(BM_ClassifyRawSectors)->Arg(0)->Arg(1);

/// Gives the worst class of each cell of a grid of 4096 cells over the linear map of a single-layer DVD (2.3 million
/// sectors): the work of one layout of the sector map view.
void BM_LinearMapCells(benchmark::State& state) {
    dc::dub::LinearMap map("Sectors", 0, 2048);
    constexpr std::size_t kBlocks = 2295104;
    std::vector<dc::dub::SectorClass> classes(kBlocks, dc::dub::SectorClass::mode1);
    for (std::size_t i = 0; i < kBlocks; i += 997) {
        classes[i] = dc::dub::SectorClass::empty;
    }
    map.append(classes);
    constexpr std::size_t kCells = 4096;
    const std::size_t per_cell = (kBlocks + kCells - 1) / kCells;
    for (auto _ : state) {
        std::size_t worst = 0;
        for (std::size_t c = 0; c < kCells; ++c) {
            worst += static_cast<std::size_t>(map.worst(c * per_cell, per_cell));
        }
        benchmark::DoNotOptimize(worst);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(kBlocks));
}
BENCHMARK(BM_LinearMapCells)->Unit(benchmark::kMillisecond);

/// Finds the file of the first sector of each of 4096 cells of a single-layer DVD with 20 000 files: the work of the
/// file layer of the sector map view at each layout.
void BM_MapFileAt(benchmark::State& state) {
    dc::dub::LinearMap map("Sectors", 0, 2048);
    constexpr std::size_t kBlocks = 2295104;
    constexpr std::size_t kFiles = 20000;
    map.append(dc::dub::SectorClass::mode1, kBlocks);
    std::vector<dc::dub::SectorClass> usage(kBlocks, dc::dub::SectorClass::file);
    std::vector<dc::dub::MapFile> files;
    files.reserve(kFiles);
    const std::size_t each = kBlocks / kFiles;
    for (std::size_t i = 0; i < kFiles; ++i) {
        files.push_back({"/FILE" + std::to_string(i), i * each, each - (i % 3), false});
    }
    map.set_files(std::move(usage), std::move(files), "UDF");
    constexpr std::size_t kCells = 4096;
    const std::size_t per_cell = (kBlocks + kCells - 1) / kCells;
    for (auto _ : state) {
        std::size_t found = 0;
        for (std::size_t c = 0; c < kCells; ++c) {
            found += map.file_at(c * per_cell) != nullptr ? 1U : 0U;
        }
        benchmark::DoNotOptimize(found);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(kCells));
}
BENCHMARK(BM_MapFileAt)->Unit(benchmark::kMicrosecond);

/// Puts each sector of a full single-layer DVD into the polar grid of the disc view (110 rings × 360 angles): the work
/// of the disc view at each layout.
void BM_RasterDisc(benchmark::State& state) {
    dc::dub::LinearMap map("Sectors", 0, 2048);
    constexpr std::size_t kBlocks = 2295104;
    map.append(dc::dub::SectorClass::mode1, kBlocks);
    map.set_disc("DVD, single layer", kBlocks);
    std::vector<dc::dub::SectorClass> classes(kBlocks, dc::dub::SectorClass::mode1);
    for (std::size_t b = 0; b < kBlocks; b += 997) {
        classes[b] = dc::dub::SectorClass::edc_error;
    }
    const auto spiral = dc::dub::disc_spiral(map);
    for (auto _ : state) {
        auto raster = dc::dub::raster_disc(spiral, classes, 110, 360);
        benchmark::DoNotOptimize(raster.blocks.data());
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(kBlocks));
}
BENCHMARK(BM_RasterDisc)->Unit(benchmark::kMillisecond);

/// Puts each sector of a full 74-minute CD with measured angles (2000 DPM entries) into the polar grid of the disc
/// view: the work of the disc view with the "Measured (DPM)" angle.
void BM_RasterDiscDpm(benchmark::State& state) {
    dc::dub::LinearMap map("Sectors", 0, 2352);
    constexpr std::size_t kBlocks = 333000;
    map.append(dc::dub::SectorClass::mode1, kBlocks);
    map.set_disc("CD, 74 min", kBlocks);
    dc::formats::DpmData dpm{0, 166, {}};
    for (std::uint32_t i = 1; i <= 2000; ++i) {
        dpm.entries.push_back(
            static_cast<std::uint32_t>(256.0 * (std::sqrt(625.0 + i * 166.0 * 0.008225) - 25.0) / 0.00155));
    }
    map.set_dpm(std::move(dpm));
    const std::vector<dc::dub::SectorClass> classes(kBlocks, dc::dub::SectorClass::mode1);
    const auto spiral = dc::dub::disc_spiral(map);
    for (auto _ : state) {
        auto raster = dc::dub::raster_disc(spiral, classes, 110, 360);
        benchmark::DoNotOptimize(raster.blocks.data());
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(kBlocks));
}
BENCHMARK(BM_RasterDiscDpm)->Unit(benchmark::kMillisecond);

}  // namespace
