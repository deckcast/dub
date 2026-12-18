// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/sample_bank_volume.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/dub/emu_samples.hpp>
#include <deckcast/dub/image_browse.hpp>
#include <deckcast/formats/wav.hpp>

#include <algorithm>
#include <cstdio>

namespace dc::dub {
namespace {

/// The bytes of the RIFF, fmt and data headers of a 16-bit PCM WAV file.
constexpr u64 kWavHeader = 44;
/// The bytes that add_wav_loop adds: the "smpl" chunk with one loop.
constexpr u64 kLoopChunk = 8 + 36 + 24;

}  // namespace

/// Puts the number before the safe name.
std::string sample_file_name(u32 number, const std::string& name) {
    char prefix[16];
    std::snprintf(prefix, sizeof prefix, "%03u ", number);
    return prefix + safe_file_name(name.empty() ? "Sample" : name) + ".wav";
}

/// Encodes 16-bit PCM and adds the loop.
Result<std::vector<u8>> sample_wav_bytes(const formats::PcmAudio& audio, const formats::SampleInfo& info) {
    auto wav = formats::encode_wav(audio, formats::SampleFormat::int16);
    if (!wav.ok()) {
        return wav.error();
    }
    const auto* p = reinterpret_cast<const u8*>(wav.value().data());
    std::vector<u8> out(p, p + wav.value().size());
    if (info.loop) {
        add_wav_loop(out, info.sample_rate, static_cast<u32>(info.loop_start), static_cast<u32>(info.loop_end));
    }
    return out;
}

/// Makes the root folder and one entry for each sample, with the size that the WAV file will have.
SampleBankVolume::SampleBankVolume(std::unique_ptr<formats::SampleBank> bank) : bank_(std::move(bank)) {
    root_.name = "/";
    root_.folder = true;
    root_.id = 0;
    const auto samples = bank_->samples();
    for (usize i = 0; i < samples.size(); ++i) {
        const auto& s = samples[i];
        fs::Entry e;
        e.name = sample_file_name(s.number, s.name);
        e.size = kWavHeader + s.info.frames * s.info.channels * 2 + (s.info.loop ? kLoopChunk : 0);
        e.id = i + 1;
        files_.push_back(std::move(e));
    }
}

/// Gives the files of the root.
Result<std::vector<fs::Entry>> SampleBankVolume::list(const fs::Entry& folder) {
    if (!folder.folder || folder.id != 0) {
        return fail(ErrorCode::invalid_argument, "A sample bank has only its root folder");
    }
    return files_;
}

/// Encodes the sample when another file was in the cache, then copies the bytes.
Result<usize> SampleBankVolume::read(const fs::Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder || file.id == 0 || file.id > files_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a sample of this bank");
    }
    if (cached_id_ != file.id) {
        const auto index = static_cast<usize>(file.id - 1);
        auto audio = bank_->decode(index);
        if (!audio.ok()) {
            return audio.error();
        }
        auto wav = sample_wav_bytes(audio.value(), bank_->samples()[index].info);
        if (!wav.ok()) {
            return wav.error();
        }
        cache_ = std::move(wav.value());
        cached_id_ = file.id;
    }
    if (offset >= cache_.size()) {
        return usize{0};
    }
    const usize n = std::min<usize>(out.size(), cache_.size() - static_cast<usize>(offset));
    std::copy_n(cache_.begin() + static_cast<std::ptrdiff_t>(offset), n, out.begin());
    return n;
}

}  // namespace dc::dub
