// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/emu_samples.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/dub/image_browse.hpp>
#include <deckcast/formats/emu_bank.hpp>
#include <deckcast/formats/wav.hpp>

#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>

namespace dc::dub {

namespace {

/// Reads all bytes of a file, or fails with io.
Result<std::vector<u8>> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot open " + path_to_utf8(file));
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    return bytes;
}

/// Decodes a sample item and writes it as a WAV file with its loop.
Result<std::filesystem::path> write_sample(std::span<const u8> bytes, const formats::EmuBankItem& item,
                                           const std::filesystem::path& folder, bool overwrite) {
    auto info = formats::emu_sample_info(bytes, item);
    if (!info.ok()) {
        return info.error();
    }
    auto audio = formats::decode_emu_sample(bytes, item);
    if (!audio.ok()) {
        return audio.error();
    }
    auto wav = formats::encode_wav(audio.value(), formats::SampleFormat::int16);
    if (!wav.ok()) {
        return wav.error();
    }
    const auto* p = reinterpret_cast<const u8*>(wav.value().data());
    std::vector<u8> out(p, p + wav.value().size());
    const auto& i = info.value();
    if (i.loop) {
        add_wav_loop(out, i.sample_rate, static_cast<u32>(i.loop_start), static_cast<u32>(i.loop_end));
    }
    char number[16];
    std::snprintf(number, sizeof number, "%03u ", item.number);
    const auto file =
        folder / path_from_utf8(number + safe_file_name(item.name.empty() ? "Sample" : item.name) + ".wav");
    std::error_code ec;
    if (!overwrite && std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::conflict, path_to_utf8(file) + " is there already");
    }
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    f.close();
    if (!f) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    return file;
}

}  // namespace

/// Joins the SamplePool folder and the name made from the bank name and the number.
std::filesystem::path emulator_x_sample_file(const std::filesystem::path& bank, u32 number) {
    char tail[16];
    std::snprintf(tail, sizeof tail, "SL%03u.ebl", number);
    return bank.parent_path() / "SamplePool" / path_from_utf8(path_to_utf8(bank.stem()) + tail);
}

/// Writes the samples of the file, and for an Emulator X bank the samples of its sample files.
Result<EmuSampleReport> save_emu_samples(const std::filesystem::path& file, const std::filesystem::path& folder,
                                         bool overwrite) {
    auto bytes = read_file(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    auto bank = formats::read_emu_bank(bytes.value());
    if (!bank.ok()) {
        return bank.error();
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    EmuSampleReport report;
    for (const auto& item : bank.value().items) {
        const auto kind = formats::emu_item_kind(item.type);
        if (kind == formats::EmuItemKind::sample) {
            auto written = write_sample(bytes.value(), item, folder, overwrite);
            if (!written.ok()) {
                return written.error();
            }
            report.written.push_back(written.value());
        } else if (kind == formats::EmuItemKind::sample_link) {
            const auto sample_file = emulator_x_sample_file(file, item.number);
            if (!std::filesystem::exists(sample_file, ec)) {
                report.missing.push_back(path_to_utf8(sample_file));
                continue;
            }
            auto sample_bytes = read_file(sample_file);
            if (!sample_bytes.ok()) {
                return sample_bytes.error();
            }
            auto sample_bank = formats::read_emu_bank(sample_bytes.value());
            if (!sample_bank.ok()) {
                return fail(sample_bank.error().code, path_to_utf8(sample_file) + ": " + sample_bank.error().message);
            }
            for (const auto& s : sample_bank.value().items) {
                if (formats::emu_item_kind(s.type) == formats::EmuItemKind::sample) {
                    // The number of the link names the WAV file, as the bank uses it.
                    auto named = s;
                    named.number = item.number;
                    auto written = write_sample(sample_bytes.value(), named, folder, overwrite);
                    if (!written.ok()) {
                        return written.error();
                    }
                    report.written.push_back(written.value());
                }
            }
        }
    }
    return report;
}

/// Appends the 36 bytes of the smpl header and one loop of 24 bytes (Microsoft RIFF "smpl" chunk).
void add_wav_loop(std::vector<u8>& wav, u32 sample_rate, u32 loop_start, u32 loop_end) {
    if (wav.size() < 12 || sample_rate == 0) {
        return;
    }
    // Make the chunk in a fixed array, then append it in one step.
    std::array<u8, 8 + 36 + 24> chunk{'s', 'm', 'p', 'l'};
    const std::array<u32, 16> fields{
        36 + 24,                                        // chunk size
        0,                                              // manufacturer
        0,                                              // product
        static_cast<u32>(1000000000ULL / sample_rate),  // sample period in nanoseconds
        60,                                             // MIDI unity note
        0,                                              // pitch fraction
        0,                                              // SMPTE format
        0,                                              // SMPTE offset
        1,                                              // loops
        0,                                              // sampler data
        0,                                              // cue point ID
        0,                                              // type: forward
        loop_start,
        loop_end,
        0,  // fraction
        0,  // play count: forever
    };
    for (usize f = 0; f < fields.size(); ++f) {
        for (usize i = 0; i < 4; ++i) {
            chunk[4 + 4 * f + i] = static_cast<u8>(fields[f] >> (8 * i));
        }
    }
    const usize at = wav.size();
    wav.resize(at + chunk.size());
    std::memcpy(wav.data() + at, chunk.data(), chunk.size());
    const auto riff = static_cast<u32>(wav.size() - 8);
    for (int i = 0; i < 4; ++i) {
        wav[4 + static_cast<usize>(i)] = static_cast<u8>(riff >> (8 * i));
    }
}

}  // namespace dc::dub
