// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/dub/image_convert.hpp>
#include <deckcast/fs/alcohol.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/clonecd.hpp>
#include <deckcast/fs/discjuggler.hpp>
#include <deckcast/fs/dmg.hpp>
#include <deckcast/fs/isobuster.hpp>
#include <deckcast/fs/nero.hpp>
#include <deckcast/fs/packed_image.hpp>
#include <deckcast/fs/virtual_disk.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>

namespace dc::dub {

namespace {

struct OutputInfo;

/// Writes the main file (and its companion files) of one container.
using OutputWriter = Result<void> (*)(const OutputInfo& info, const std::filesystem::path& main, fs::DiscImage& image,
                                      const ImageConvertSettings& settings, const std::function<void(f64)>& progress,
                                      const std::atomic<bool>* cancel);

/// The facts of one container: its key, its name, its extension, its writer, and what it can hold.
struct OutputInfo {
    ImageOutput output;
    const char* key;
    const char* name;
    const char* extension;
    OutputWriter write;
    bool user_data_only{false};                 ///< It holds only the user data of one data track.
    std::array<const char*, 2> companions{};    ///< The extensions of the other files that it writes, or null.
    std::optional<fs::DmgCompression> dmg;      ///< The chunk compression of a DMG container.
    std::optional<fs::PackedFormat> packed;     ///< The format of a compressed ISO container.
    std::optional<fs::VirtualDiskFormat> disk;  ///< The format of a virtual disk container.
};

/// Calls a writer of core (or write_bin_cue()) that takes only the image, the progress and the cancel flag.
template <Result<void> (*Write)(const std::filesystem::path&, fs::DiscImage&, const std::function<void(f64)>&,
                                const std::atomic<bool>*)>
Result<void> write_plain(const OutputInfo& /*info*/, const std::filesystem::path& main, fs::DiscImage& image,
                         const ImageConvertSettings& /*settings*/, const std::function<void(f64)>& progress,
                         const std::atomic<bool>* cancel) {
    return Write(main, image, progress, cancel);
}

/// Writes an IsoBuster image (IBP and IBQ) with the default options.
Result<void> write_isobuster(const OutputInfo& /*info*/, const std::filesystem::path& main, fs::DiscImage& image,
                             const ImageConvertSettings& /*settings*/, const std::function<void(f64)>& progress,
                             const std::atomic<bool>* cancel) {
    return fs::write_ibp(main, image, {}, progress, cancel);
}

/// Writes a DMG file with the compression of the container and the password of the settings.
Result<void> write_dmg_image(const OutputInfo& info, const std::filesystem::path& main, fs::DiscImage& image,
                             const ImageConvertSettings& settings, const std::function<void(f64)>& progress,
                             const std::atomic<bool>* cancel) {
    fs::DmgOptions options;
    options.compression = *info.dmg;
    options.password = settings.output_password;
    options.key_bits = settings.output_key_bits;
    return fs::write_dmg(main, image, options, progress, cancel);
}

/// Writes a compressed ISO in the format of the container.
Result<void> write_packed(const OutputInfo& info, const std::filesystem::path& main, fs::DiscImage& image,
                          const ImageConvertSettings& /*settings*/, const std::function<void(f64)>& progress,
                          const std::atomic<bool>* cancel) {
    fs::PackOptions options;
    options.format = *info.packed;
    return fs::write_packed_image(main, image, options, progress, cancel);
}

/// Writes a virtual disk in the format of the container.
Result<void> write_disk(const OutputInfo& info, const std::filesystem::path& main, fs::DiscImage& image,
                        const ImageConvertSettings& /*settings*/, const std::function<void(f64)>& progress,
                        const std::atomic<bool>* cancel) {
    fs::VirtualDiskOptions options;
    options.format = *info.disk;
    return fs::write_virtual_disk(main, image, options, progress, cancel);
}

/// Makes the row of a container that holds all tracks.
constexpr OutputInfo all_tracks(ImageOutput output, const char* key, const char* name, const char* extension,
                                OutputWriter write, std::array<const char*, 2> companions = {}) {
    return {output, key, name, extension, write, false, companions, std::nullopt, std::nullopt, std::nullopt};
}

/// Makes the row of a container that holds the user data of one data track.
constexpr OutputInfo user_data(ImageOutput output, const char* key, const char* name, const char* extension,
                               OutputWriter write) {
    return {output, key, name, extension, write, true, {}, std::nullopt, std::nullopt, std::nullopt};
}

/// Makes the row of a DMG container with its chunk compression.
constexpr OutputInfo dmg(ImageOutput output, const char* key, const char* name, fs::DmgCompression compression) {
    OutputInfo info = user_data(output, key, name, ".dmg", write_dmg_image);
    info.dmg = compression;
    return info;
}

/// Makes the row of a compressed ISO container.
constexpr OutputInfo packed(ImageOutput output, const char* key, const char* name, const char* extension,
                            fs::PackedFormat format) {
    OutputInfo info = user_data(output, key, name, extension, write_packed);
    info.packed = format;
    return info;
}

/// Makes the row of a virtual disk container.
constexpr OutputInfo disk(ImageOutput output, const char* key, const char* name, const char* extension,
                          fs::VirtualDiskFormat format) {
    OutputInfo info = user_data(output, key, name, extension, write_disk);
    info.disk = format;
    return info;
}

/// The facts of all containers, in the order of the enumeration. Add a container here, not in a switch statement.
constexpr std::array<OutputInfo, 25> kOutputs{{
    all_tracks(ImageOutput::bin_cue, "bin-cue", "BIN/CUE (BIN and CUE)", ".cue", write_plain<write_bin_cue>,
               {".bin", nullptr}),
    all_tracks(ImageOutput::clonecd, "ccd", "CloneCD (CCD, IMG, SUB)", ".ccd", write_plain<fs::write_clonecd>,
               {".img", ".sub"}),
    all_tracks(ImageOutput::alcohol, "mds", "Alcohol 120% (MDS, MDF)", ".mds", write_plain<fs::write_alcohol>,
               {".mdf", nullptr}),
    all_tracks(ImageOutput::nero, "nrg", "Nero (NRG)", ".nrg", write_plain<fs::write_nero>),
    user_data(ImageOutput::iso, "iso", "ISO (first data track)", ".iso", write_plain<fs::write_user_data_image>),
    user_data(ImageOutput::toast, "toast", "Roxio Toast (first data track)", ".toast",
              write_plain<fs::write_user_data_image>),
    user_data(ImageOutput::cdr, "cdr", "Apple CD/DVD master (CDR)", ".cdr", write_plain<fs::write_user_data_image>),
    dmg(ImageOutput::dmg, "dmg", "Apple disk image, compressed (DMG)", fs::DmgCompression::zlib),
    dmg(ImageOutput::dmg_raw, "dmg-raw", "Apple disk image, not compressed (DMG)", fs::DmgCompression::raw),
    all_tracks(ImageOutput::discjuggler, "cdi", "DiscJuggler (CDI)", ".cdi", write_plain<fs::write_discjuggler>),
    dmg(ImageOutput::dmg_bzip2, "dmg-bzip2", "Apple disk image, bzip2 (DMG)", fs::DmgCompression::bzip2),
    dmg(ImageOutput::dmg_lzfse, "dmg-lzfse", "Apple disk image, LZFSE (DMG, macOS 10.11+)", fs::DmgCompression::lzfse),
    dmg(ImageOutput::dmg_lzma, "dmg-lzma", "Apple disk image, LZMA (DMG, macOS 10.15+)", fs::DmgCompression::lzma),
    packed(ImageOutput::cso, "cso", "Compressed ISO (CSO)", ".cso", fs::PackedFormat::cso),
    packed(ImageOutput::zso, "zso", "Compressed ISO, LZ4 (ZSO)", ".zso", fs::PackedFormat::zso),
    packed(ImageOutput::dax, "dax", "Compressed ISO (DAX)", ".dax", fs::PackedFormat::dax),
    packed(ImageOutput::gzip, "gz", "ISO in gzip (GZ)", ".gz", fs::PackedFormat::gzip),
    packed(ImageOutput::bzip2, "bz2", "ISO in bzip2 (BZ2)", ".bz2", fs::PackedFormat::bzip2),
    packed(ImageOutput::zip, "zip", "ISO in a ZIP archive (ZIP)", ".zip", fs::PackedFormat::zip),
    disk(ImageOutput::vhd, "vhd", "Virtual PC disk (VHD)", ".vhd", fs::VirtualDiskFormat::vhd),
    disk(ImageOutput::vhdx, "vhdx", "Hyper-V disk (VHDX)", ".vhdx", fs::VirtualDiskFormat::vhdx),
    disk(ImageOutput::vmdk, "vmdk", "VMware disk (VMDK)", ".vmdk", fs::VirtualDiskFormat::vmdk),
    disk(ImageOutput::vdi, "vdi", "VirtualBox disk (VDI)", ".vdi", fs::VirtualDiskFormat::vdi),
    disk(ImageOutput::qcow2, "qcow2", "QEMU disk (QCOW2)", ".qcow2", fs::VirtualDiskFormat::qcow2),
    all_tracks(ImageOutput::isobuster, "ibp", "IsoBuster (IBP, IBQ)", ".ibp", write_isobuster, {".ibq", nullptr}),
}};

/// Gives the facts of a container.
const OutputInfo& info_of(ImageOutput output) noexcept {
    return kOutputs[static_cast<usize>(output)];
}

/// Tells if a container holds only the user data of one data track.
bool user_data_only(ImageOutput output) noexcept {
    return info_of(output).user_data_only;
}

/// Gives the chunk compression of a DMG container, or nothing for another container.
std::optional<fs::DmgCompression> dmg_compression_of(ImageOutput output) noexcept {
    return info_of(output).dmg;
}

/// Gives the compressed ISO format of a container, or nothing for another container.
std::optional<fs::PackedFormat> packed_format_of(ImageOutput output) noexcept {
    return info_of(output).packed;
}

/// Gives the files that a conversion writes: the main file first, then the companion files of the container.
std::vector<std::filesystem::path> output_files(const std::filesystem::path& main, ImageOutput output) {
    std::vector<std::filesystem::path> files{main};
    for (const char* extension : info_of(output).companions) {
        if (extension != nullptr) {
            auto p = main;
            p.replace_extension(extension);
            files.push_back(std::move(p));
        }
    }
    return files;
}

/// Gives the path in a normal form, to compare it with another path.
std::filesystem::path normal(const std::filesystem::path& p) {
    std::error_code ignored;
    auto n = std::filesystem::weakly_canonical(p, ignored);
    return n.empty() ? p : n;
}

/// Gives the time of a sector count in a CUE sheet: MM:SS:FF.
std::string cue_time(s32 sectors) {
    std::array<char, 16> text{};
    std::snprintf(text.data(), text.size(), "%02d:%02d:%02d", sectors / 4500, sectors / 75 % 60, sectors % 75);
    return text.data();
}

/// Gives the TRACK type of a mode with raw sectors.
const char* cue_type(fs::TrackMode mode) noexcept {
    switch (mode) {
        case fs::TrackMode::audio: return "AUDIO";
        case fs::TrackMode::mode1: return "MODE1/2352";
        case fs::TrackMode::mode2: return "MODE2/2352";
    }
    return "AUDIO";
}

/// Gives the first sector of a track that a BIN file holds: the pregap, but not the 150 sectors at the start of the
/// pregap of the first track of a later session (a CUE reader adds them).
s32 bin_first(const fs::DiscLayout& layout, usize i) {
    const auto& t = layout.tracks[i];
    const bool session_start = i > 0 && layout.tracks[i - 1].session != t.session;
    if (session_start && t.start - t.pregap >= static_cast<s32>(fs::kSectorAddressOffset)) {
        return t.pregap + static_cast<s32>(fs::kSectorAddressOffset);
    }
    return t.pregap;
}

}  // namespace

/// Gives the key of the table.
const char* image_output_key(ImageOutput output) noexcept {
    return info_of(output).key;
}

/// Gives the name of the table.
const char* image_output_name(ImageOutput output) noexcept {
    return info_of(output).name;
}

/// Gives the extension of the table.
const char* image_output_extension(ImageOutput output) noexcept {
    return info_of(output).extension;
}

/// Gives the user-data flag of the table.
bool image_output_user_data_only(ImageOutput output) noexcept {
    return user_data_only(output);
}

/// Tells if the table gives a DMG chunk compression.
bool image_output_is_dmg(ImageOutput output) noexcept {
    return dmg_compression_of(output).has_value();
}

/// Asks core for the DMG compressions. The compressed ISOs use the same zlib and bzip2 libraries of dc_fs as DMG;
/// ZSO (LZ4 in dc_fs) and the other containers are always there.
bool image_output_available(ImageOutput output) noexcept {
    if (const auto packed = packed_format_of(output)) {
        if (*packed == fs::PackedFormat::zso) {
            return true;
        }
        return fs::dmg_compression_available(*packed == fs::PackedFormat::bzip2 ? fs::DmgCompression::bzip2
                                                                                : fs::DmgCompression::zlib);
    }
    const auto compression = dmg_compression_of(output);
    return !compression || fs::dmg_compression_available(*compression);
}

/// Compares the key with each key of the table.
Result<ImageOutput> parse_image_output(std::string_view key) {
    for (const auto& o : kOutputs) {
        if (key == o.key) {
            return o.output;
        }
    }
    return fail(ErrorCode::invalid_argument, "Unknown image format \"" + std::string(key) +
                                                 "\". Use bin-cue, ccd, mds, nrg, cdi, iso, toast, cdr, dmg, dmg-raw, "
                                                 "dmg-bzip2, dmg-lzfse, dmg-lzma, cso, zso, dax, gz, bz2, zip, vhd, "
                                                 "vhdx, vmdk, vdi or qcow2");
}

/// Compares the extension, without regard to case, with the extensions of the table. .dmg gives the compressed DMG.
std::optional<ImageOutput> image_output_from_path(const std::filesystem::path& file) {
    std::string ext = path_to_utf8(file.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    for (const auto& o : kOutputs) {
        if (ext == o.extension) {
            return o.output;
        }
    }
    return std::nullopt;
}

/// Lists the parts of the layout that the container has no place for.
std::vector<std::string> image_output_losses(const fs::DiscLayout& layout, bool subchannel, ImageOutput format) {
    std::vector<std::string> out;
    if (user_data_only(format)) {
        const auto data = std::find_if(layout.tracks.begin(), layout.tracks.end(),
                                       [](const fs::ImageTrack& t) { return t.mode != fs::TrackMode::audio; });
        if (layout.tracks.size() > 1 && data != layout.tracks.end()) {
            out.push_back("Only the 2048-byte user data of track " + std::to_string(data->number) +
                          " is kept. The other " + std::to_string(layout.tracks.size() - 1) +
                          " track(s) are not in the output.");
        }
        return out;
    }
    const bool isrc = std::any_of(layout.tracks.begin(), layout.tracks.end(),
                                  [](const fs::ImageTrack& t) { return !t.isrc.empty(); });
    const bool indexes = std::any_of(layout.tracks.begin(), layout.tracks.end(),
                                     [](const fs::ImageTrack& t) { return !t.indexes.empty(); });
    if (format == ImageOutput::bin_cue) {
        if (subchannel) {
            out.emplace_back("The sub-channel is not kept: a BIN file has no place for it.");
        }
        if (!layout.cd_text.empty()) {
            out.emplace_back("The CD-TEXT is not kept: the CUE sheet has no place for its packs.");
        }
    }
    if (format == ImageOutput::discjuggler) {
        if (subchannel) {
            out.emplace_back("The sub-channel is not kept: the CDI writer stores 2352-byte sectors.");
        }
        if (!layout.catalog.empty()) {
            out.emplace_back("The catalogue number is not kept: a CDI file has no place for it.");
        }
        if (isrc) {
            out.emplace_back("The ISRC codes are not kept: a CDI file has no place for them.");
        }
        if (indexes) {
            out.emplace_back("Index 2 and higher are not kept: a CDI file has no place for them.");
        }
        if (!layout.cd_text.empty()) {
            out.emplace_back("The CD-TEXT is not kept: the CDI writer does not write it.");
        }
    }
    if (format == ImageOutput::isobuster) {
        if (subchannel) {
            out.emplace_back("The sub-channel is not kept: the IBQ file has 2048 or 2352-byte sectors.");
        }
        if (!layout.catalog.empty()) {
            out.emplace_back("The catalogue number is not kept: an IBP file has no place for it.");
        }
        if (isrc) {
            out.emplace_back("The ISRC codes are not kept: an IBP file has no place for them.");
        }
        if (indexes) {
            out.emplace_back("Index 2 and higher are not kept: an IBP file has no place for them.");
        }
    }
    if (format == ImageOutput::alcohol) {
        if (!layout.catalog.empty()) {
            out.emplace_back("The catalogue number is not kept: an MDS file has no place for it.");
        }
        if (isrc) {
            out.emplace_back("The ISRC codes are not kept: an MDS file has no place for them.");
        }
        if (indexes) {
            out.emplace_back("Index 2 and higher are not kept: an MDS file has no place for them.");
        }
        if (!layout.cd_text.empty()) {
            out.emplace_back("The CD-TEXT is not kept: an MDS file has no place for it.");
        }
    }
    return out;
}

/// Opens the image, then finds the losses and the data track.
Result<ImageConvertPlan> plan_image_convert(const std::filesystem::path& input, ImageOutput format,
                                            std::string_view password) {
    auto image = fs::open_disc_image(input, {std::string(password)});
    if (!image.ok()) {
        return image.error();
    }
    ImageConvertPlan plan;
    plan.input_format = fs::detect_image_format(input);
    plan.layout = image.value()->layout();
    plan.subchannel = image.value()->has_subchannel();
    for (usize i = 0; i < plan.layout.tracks.size(); ++i) {
        if (plan.layout.tracks[i].mode != fs::TrackMode::audio) {
            plan.data_track = i;
            break;
        }
    }
    if (!image_output_available(format)) {
        return fail(ErrorCode::unsupported,
                    std::string(image_output_name(format)) + " is not in this build of Dub: its library is missing");
    }
    if (user_data_only(format) && !plan.data_track) {
        return fail(ErrorCode::unsupported, std::string("The image has no data track, so it cannot be written as ") +
                                                image_output_name(format));
    }
    plan.losses = image_output_losses(plan.layout, plan.subchannel, format);
    return plan;
}

/// Writes the BIN file track by track, then the CUE sheet, under temporary names.
Result<void> write_bin_cue(const std::filesystem::path& cue, fs::DiscImage& image,
                           const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const auto& layout = image.layout();
    if (!layout.valid()) {
        return fail(ErrorCode::invalid_argument, "The image has no valid layout");
    }
    if (layout.tracks.front().pregap < 0) {
        return fail(ErrorCode::invalid_argument, "The first track starts before LBA 0");
    }
    auto bin = cue;
    bin.replace_extension(".bin");
    auto bin_part = bin;
    bin_part += ".part";
    auto cue_part = cue;
    cue_part += ".part";
    const auto remove_parts = [&] {
        std::error_code ignored;
        std::filesystem::remove(bin_part, ignored);
        std::filesystem::remove(cue_part, ignored);
    };
    u64 total = 0;
    for (usize i = 0; i < layout.tracks.size(); ++i) {
        total += static_cast<u64>(layout.tracks[i].end - bin_first(layout, i));
    }
    std::ostringstream text;
    if (!layout.catalog.empty()) {
        text << "CATALOG " << layout.catalog << "\r\n";
    }
    if (layout.sessions.size() > 1) {
        text << "REM SESSION 01\r\n";
    }
    text << "FILE \"" << path_to_utf8(bin.filename()) << "\" BINARY\r\n";
    {
        std::ofstream out(bin_part, std::ios::binary | std::ios::trunc);
        if (!out) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(bin));
        }
        constexpr u32 kRun = 64;
        std::vector<u8> raw(usize{kRun} * fs::kRawSectorBytes);
        s32 position = 0;  // Sectors in the BIN file.
        u64 done = 0;
        for (usize i = 0; i < layout.tracks.size(); ++i) {
            const auto& t = layout.tracks[i];
            if (i > 0 && layout.tracks[i - 1].session != t.session) {
                std::array<char, 32> line{};
                std::snprintf(line.data(), line.size(), "REM SESSION %02d\r\n", t.session);
                text << line.data();
            }
            std::array<char, 32> line{};
            std::snprintf(line.data(), line.size(), "  TRACK %02d %s\r\n", t.number, cue_type(t.mode));
            text << line.data();
            std::string flags;
            if ((t.control & fs::kControlCopy) != 0) {
                flags += " DCP";
            }
            if ((t.control & 0x08U) != 0) {
                flags += " 4CH";
            }
            if ((t.control & fs::kControlPreEmphasis) != 0 && t.mode == fs::TrackMode::audio) {
                flags += " PRE";
            }
            if (!flags.empty()) {
                text << "    FLAGS" << flags << "\r\n";
            }
            if (!t.isrc.empty()) {
                text << "    ISRC " << t.isrc << "\r\n";
            }
            const s32 first = bin_first(layout, i);
            if (first < t.start) {
                text << "    INDEX 00 " << cue_time(position) << "\r\n";
            }
            text << "    INDEX 01 " << cue_time(position + (t.start - first)) << "\r\n";
            for (usize k = 0; k < t.indexes.size() && k < 97; ++k) {
                std::snprintf(line.data(), line.size(), "    INDEX %02d ", static_cast<int>(k) + 2);
                text << line.data() << cue_time(position + (t.indexes[k] - first)) << "\r\n";
            }
            for (s32 lba = first; lba < t.end;) {
                if (cancel != nullptr && cancel->load()) {
                    out.close();
                    remove_parts();
                    return fail(ErrorCode::conflict, "The conversion was cancelled");
                }
                const auto n = static_cast<u32>(std::min<s32>(static_cast<s32>(kRun), t.end - lba));
                if (auto r = image.read_raw(lba, n, raw); !r.ok()) {
                    out.close();
                    remove_parts();
                    return r;
                }
                out.write(reinterpret_cast<const char*>(raw.data()),
                          static_cast<std::streamsize>(usize{n} * fs::kRawSectorBytes));
                if (!out) {
                    out.close();
                    remove_parts();
                    return fail(ErrorCode::io, "Cannot write " + path_to_utf8(bin));
                }
                lba += static_cast<s32>(n);
                done += n;
                if (progress) {
                    progress(static_cast<f64>(done) / static_cast<f64>(total));
                }
            }
            position += t.end - first;
        }
    }
    {
        std::ofstream out(cue_part, std::ios::binary | std::ios::trunc);
        out << text.str();
        if (!out) {
            remove_parts();
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(cue));
        }
    }
    std::error_code error;
    std::filesystem::rename(bin_part, bin, error);
    if (!error) {
        std::filesystem::rename(cue_part, cue, error);
    }
    if (error) {
        remove_parts();
        return fail(ErrorCode::io, "Cannot rename the BIN and CUE files: " + error.message());
    }
    if (progress) {
        progress(1.0);
    }
    return {};
}

/// Checks the paths, writes the container, then calculates the digests and writes the checksum files.
Result<ImageConvertReport> convert_image(const ImageConvertSettings& settings, const ImageConvertProgress& progress,
                                         const std::atomic<bool>* cancel) {
    if (!settings.output_password.empty() && !dmg_compression_of(settings.format)) {
        return fail(ErrorCode::invalid_argument, "Only a DMG output can be encrypted");
    }
    if (!settings.output_password.empty() && settings.output_key_bits != 128 && settings.output_key_bits != 256) {
        return fail(ErrorCode::invalid_argument, "The AES key of an encrypted DMG has 128 or 256 bits");
    }
    if (!settings.output_password.empty() && !fs::dmg_encryption_available()) {
        return fail(ErrorCode::unsupported, "This build of Dub cannot encrypt a DMG image");
    }
    auto opened = fs::open_disc_image(settings.input, {settings.password});
    if (!opened.ok()) {
        return opened.error();
    }
    auto& image = *opened.value();
    auto plan = plan_image_convert(settings.input, settings.format, settings.password);
    if (!plan.ok()) {
        return plan.error();
    }
    ImageConvertReport report;
    report.plan = std::move(plan.value());
    report.files = output_files(settings.output, settings.format);
    if (dmg_compression_of(settings.format)) {
        report.files.front().replace_extension(".dmg");
    }
    for (const auto& out : report.files) {
        for (const auto& in : image.files()) {
            if (normal(out) == normal(in)) {
                return fail(ErrorCode::invalid_argument,
                            "The output file " + path_to_utf8(out) + " is a file of the input image");
            }
        }
        if (!settings.overwrite && std::filesystem::exists(out)) {
            return fail(ErrorCode::conflict, path_to_utf8(out) + " exists. Select another name, or replace it");
        }
    }
    const bool sums = settings.checksums.any();
    const f64 write_share = sums ? 0.8 : 1.0;
    const auto step = [&progress, write_share](f64 f) {
        if (progress) {
            progress("Writing", f * write_share);
        }
    };
    const auto& main = report.files.front();
    Result<void> written;
    const OutputInfo& info = info_of(settings.format);
    written = info.write(info, main, image, settings, step, cancel);
    if (!written.ok()) {
        return written.error();
    }
    if (!sums) {
        return report;
    }

    u64 total = 0;
    for (const auto& f : report.files) {
        std::error_code ignored;
        total += std::filesystem::file_size(f, ignored);
    }
    u64 before = 0;
    for (const auto& f : report.files) {
        auto d = digest_file(
            f, settings.checksums,
            [&](u64 done) {
                if (progress && total > 0) {
                    progress("Checksums", write_share + (1.0 - write_share) * static_cast<f64>(before + done) /
                                                            static_cast<f64>(total));
                }
            },
            cancel);
        if (!d.ok()) {
            return d.error();
        }
        std::error_code ignored;
        before += std::filesystem::file_size(f, ignored);
        report.digests.push_back(std::move(d.value()));
    }
    auto sum_files = write_checksum_files(main, settings.checksums, report.digests);
    if (!sum_files.ok()) {
        return sum_files.error();
    }
    report.checksum_files = std::move(sum_files).value();
    if (progress) {
        progress("Checksums", 1.0);
    }
    return report;
}

}  // namespace dc::dub
