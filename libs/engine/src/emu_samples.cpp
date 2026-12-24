// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/dub/emu_samples.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/dub/fs_jobs.hpp>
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

using dc::read_whole_file;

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
    auto wav = sample_wav_bytes(audio.value(), info.value());
    if (!wav.ok()) {
        return wav.error();
    }
    const auto& out = wav.value();
    const auto file = folder / path_from_utf8(sample_file_name(item.number, item.name));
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
    auto bytes = read_whole_file(file);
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
            auto sample_bytes = read_whole_file(sample_file);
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

}  // namespace dc::dub
