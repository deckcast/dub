// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "sampler_disk_makers.hpp"

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/dub/fs_jobs.hpp>
#include <deckcast/formats/akai_sample.hpp>
#include <deckcast/formats/akai_text.hpp>
#include <deckcast/formats/cmi_voice.hpp>
#include <deckcast/formats/emu_bank.hpp>
#include <deckcast/formats/ensoniq_instrument.hpp>
#include <deckcast/fs/akai.hpp>
#include <deckcast/fs/ensoniq.hpp>
#include <deckcast/fs/qdos.hpp>
#include <deckcast/media/decoder.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <set>
#include <system_error>
#include <utility>

namespace dc::dub::detail {
namespace {

using Files = std::vector<DiskMakerFile>;

/// The most sounds that one request can hold. No sampler disk has room for more, and a CD-ROM can hold thousands.
constexpr usize kMaxSounds = 512;
/// The deepest folder that the search for sounds enters.
constexpr int kMaxDepth = 16;
/// The most seconds of a sound. It limits the memory: the largest disk holds 1.6 MB.
constexpr u64 kMaxSeconds = 600;
/// The audio files that the makers find in folders and disk images.
constexpr std::array<std::string_view, 10> kAudioExtensions{".wav", ".aif", ".aiff", ".aifc", ".flac",
                                                            ".mp3", ".ogg", ".m4a",  ".au",   ".wma"};
/// The files of E-mu banks and samples.
constexpr std::array<std::string_view, 3> kEmuExtensions{".e4b", ".exb", ".ebl"};

/// Gives the extension of a name in lower case, with the dot.
std::string lower_extension(std::string_view name) {
    const auto dot = name.rfind('.');
    return dot == std::string_view::npos ? std::string{} : text::ascii_lower(name.substr(dot));
}

/// Tells if a list has the extension of a name.
bool has_extension(std::string_view name, std::span<const std::string_view> list) {
    return std::find(list.begin(), list.end(), lower_extension(name)) != list.end();
}

/// Adds a sound, or fails when there are too many.
Result<void> add_sound(Files& out, std::string name, std::vector<u8> data) {
    if (out.size() >= kMaxSounds) {
        return fail(ErrorCode::invalid_argument, "There are more than " + std::to_string(kMaxSounds) +
                                                     " sounds. Extract the sounds that you want first");
    }
    out.push_back({std::move(name), false, std::move(data)});
    return {};
}

/// Removes what the names of the sounds of a sampler disk have more than the sound itself: the number at the start of
/// a sound of a bank ("001 PIANO.wav") and the suffix of a Fairlight voice ("PIANO.VC.wav").
std::string sound_name(std::string_view file) {
    const auto slash = file.rfind('/');
    std::string_view name = slash == std::string_view::npos ? file : file.substr(slash + 1);
    if (const auto dot = name.rfind('.'); dot != std::string_view::npos && dot > 0) {
        name = name.substr(0, dot);
    }
    if (name.size() > 3 && lower_extension(name) == ".vc") {
        name.remove_suffix(3);
    }
    const auto digit = [](char c) {
        /// Tells if a character is a digit.
        return c >= '0' && c <= '9';
    };
    if (name.size() > 4 && std::all_of(name.begin(), name.begin() + 3, digit) && name[3] == ' ') {
        name.remove_prefix(4);
    }
    return std::string(name);
}

/// Adds the audio files of a folder of an open image, and of the folders in it. A sampler disk shows its sounds as WAV
/// files.
/// @param folder The path of the folder, without a "/" at the end: empty for the root.
Result<void> add_image_sounds(ImageBrowser& image, const std::string& folder, int depth, Files& out) {
    auto entries = image.list(folder.empty() ? "/" : folder);
    if (!entries.ok()) {
        return entries.error();
    }
    for (const auto& e : entries.value()) {
        const std::string path = folder + "/" + e.name;
        if (e.folder) {
            if (depth < kMaxDepth) {
                if (auto r = add_image_sounds(image, path, depth + 1, out); !r.ok()) {
                    return r;
                }
            }
            continue;
        }
        if (!has_extension(e.name, kAudioExtensions)) {
            continue;
        }
        if (e.size > ReadFileOptions{}.max_bytes) {
            return fail(ErrorCode::unsupported, path + " is too large for a sampler");
        }
        std::vector<u8> data(static_cast<usize>(e.size));
        auto got = image.read(path, 0, data);
        if (!got.ok()) {
            return got.error();
        }
        data.resize(got.value());
        if (auto r = add_sound(out, e.name, std::move(data)); !r.ok()) {
            return r;
        }
    }
    return {};
}

/// Adds each sample of an E-mu bank as a WAV file.
Result<void> add_bank_sounds(const std::filesystem::path& file, Files& out) {
    auto bytes = read_whole_file(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    auto bank = formats::open_emu_sample_bank(std::move(bytes).value());
    if (!bank.ok()) {
        return bank.error();
    }
    const auto samples = bank.value().samples();
    for (usize i = 0; i < samples.size(); ++i) {
        auto audio = bank.value().decode(i);
        if (!audio.ok()) {
            return audio.error();
        }
        auto wav = sample_wav_bytes(audio.value(), samples[i].info);
        if (!wav.ok()) {
            return wav.error();
        }
        if (auto r = add_sound(out, samples[i].name + ".wav", std::move(wav).value()); !r.ok()) {
            return r;
        }
    }
    return {};
}

/// Adds the sounds of one file: the audio file itself, or each sound of an E-mu bank or a disk image.
Result<void> add_file_sounds(const std::filesystem::path& file, Files& out) {
    const std::string name = path_to_utf8(file.filename());
    if (has_extension(name, kAudioExtensions)) {
        auto bytes = read_whole_file(file);
        return bytes.ok() ? add_sound(out, name, std::move(bytes).value()) : Result<void>(bytes.error());
    }
    if (has_extension(name, kEmuExtensions)) {
        return add_bank_sounds(file, out);
    }
    auto image = open_image_browser(file);
    if (!image.ok()) {
        return fail(ErrorCode::unsupported, name + " is not an audio file or a disk image with sounds");
    }
    const usize before = out.size();
    if (auto r = add_image_sounds(*image.value(), {}, 0, out); !r.ok()) {
        return r;
    }
    return out.size() > before ? Result<void>{} : fail(ErrorCode::not_found, name + " has no sounds");
}

/// Adds the sounds of a folder of the computer and of the folders in it. Files that are not audio files or E-mu banks
/// are left out, because a folder often holds other files too.
Result<void> add_folder_sounds(const std::filesystem::path& folder, int depth, Files& out) {
    auto entries = sorted_entries(folder);
    if (!entries.ok()) {
        return entries.error();
    }
    for (const auto& entry : entries.value()) {
        std::error_code ec;
        const std::string name = path_to_utf8(entry.filename());
        Result<void> added;
        if (std::filesystem::is_directory(entry, ec)) {
            added = depth < kMaxDepth ? add_folder_sounds(entry, depth + 1, out) : Result<void>{};
        } else if (has_extension(name, kAudioExtensions) || has_extension(name, kEmuExtensions)) {
            added = add_file_sounds(entry, out);
        }
        if (!added.ok()) {
            return added;
        }
    }
    return {};
}

/// A sound that is ready for the encoder of a sampler.
struct SamplerSound {
    formats::PcmAudio audio;     ///< Mono audio at a rate that the sampler has.
    formats::BankSample sample;  ///< The name, the root key and the loop.
};

/// What a sampler can hold.
struct SamplerLimits {
    usize name_chars{12};  ///< The most characters of a name.
    /// Changes a name to the characters that the sampler has. It can stay too long.
    std::string (*clean_name)(std::string_view name){nullptr};
    u32 max_rate{44100};  ///< The highest sample rate. A sound with a higher rate is resampled.
    u32 fixed_rate{0};    ///< The one sample rate, or 0 when each sound can have its own.
    usize max_frames{0};  ///< The most samples of a sound, or 0 for no limit but the disk.
};

/// Gives seconds with two decimals, for example "1.16 s".
std::string seconds_text(usize frames, u32 rate) {
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.2f s", static_cast<f64>(frames) / rate);
    return text.data();
}

/// Mixes the channels to one: the mean of the samples of each frame.
void mix_to_mono(formats::PcmAudio& audio) {
    const usize channels = audio.channels;
    if (channels <= 1) {
        return;
    }
    const usize frames = audio.frames();
    const f32 gain = 1.0F / static_cast<f32>(channels);
    for (usize i = 0; i < frames; ++i) {
        f32 sum = 0.0F;
        for (usize c = 0; c < channels; ++c) {
            sum += audio.samples[i * channels + c];
        }
        audio.samples[i] = sum * gain;
    }
    audio.samples.resize(frames);
    audio.channels = 1;
}

/// A decoded file, and the sample rate of the file itself.
struct DecodedSound {
    formats::PcmAudio audio;
    u32 source_rate{0};
};

/// Decodes a whole audio file in memory.
/// @param rate The sample rate of the result, or 0 for the rate of the file.
Result<DecodedSound> decode_sound(const SharedBytes& bytes, const std::string& name, u32 rate) {
    auto decoder = media::Decoder::open_memory(bytes, name, {rate, 0, 0});
    if (!decoder.ok()) {
        return decoder.error();
    }
    auto& d = *decoder.value();
    DecodedSound sound;
    sound.source_rate = d.info().sample_rate;
    auto& audio = sound.audio;
    audio.sample_rate = d.sample_rate();
    audio.channels = d.channels();
    std::vector<f32> block(usize{16384} * d.channels());
    for (;;) {
        auto frames = d.read(block);
        if (!frames.ok()) {
            return frames.error();
        }
        if (frames.value() == 0) {
            return sound;
        }
        audio.samples.insert(audio.samples.end(), block.begin(),
                             block.begin() + static_cast<std::ptrdiff_t>(frames.value() * d.channels()));
        if (audio.frames() > kMaxSeconds * audio.sample_rate) {
            return fail(ErrorCode::invalid_argument, name + " is too long for a sampler");
        }
    }
}

/// Moves the loop of a sound to another sample rate, and turns it off when it is not inside the audio.
/// @param from The rate of the loop points.
void fit_loop(SamplerSound& sound, u32 from) {
    auto& info = sound.sample.info;
    if (!info.loop) {
        return;
    }
    const auto move = [&](u64 frame) {
        /// Gives the frame at the new rate, rounded.
        return (frame * sound.audio.sample_rate + from / 2) / from;
    };
    info.loop_start = move(info.loop_start);
    // The end is in the loop, so the limit after it moves.
    info.loop_end = std::max<u64>(move(info.loop_end + 1), 1) - 1;
    const u64 frames = sound.audio.frames();
    // The rounding can put the end one frame after the audio.
    if (info.loop_end == frames) {
        --info.loop_end;
    }
    if (info.loop_end >= frames || info.loop_start >= info.loop_end) {
        info.loop = false;
    }
}

/// Decodes a file and fits it to a sampler: one channel, a rate that the sampler has, and the length. The root key and
/// the loop come from the "smpl" chunk of a WAV file. A change that a person must know gets a line in notes.
Result<SamplerSound> make_sound(const DiskMakerFile& file, const SamplerLimits& limits,
                                std::vector<std::string>* notes) {
    SamplerSound sound;
    sound.sample.name = sound_name(file.path);
    // Other files than WAV files have no such chunk. They keep the root key 60 and no loop.
    static_cast<void>(read_wav_sampler_chunk(file.data, sound.sample.info));
    const auto bytes = std::make_shared<const std::vector<u8>>(file.data);
    auto decoded = decode_sound(bytes, file.path, limits.fixed_rate);
    if (decoded.ok() && limits.fixed_rate == 0 && decoded.value().source_rate > limits.max_rate) {
        decoded = decode_sound(bytes, file.path, limits.max_rate);
    }
    if (!decoded.ok()) {
        return fail(decoded.error().code, file.path + ": " + decoded.error().message);
    }
    sound.audio = std::move(decoded.value().audio);
    mix_to_mono(sound.audio);
    if (sound.audio.samples.empty()) {
        return fail(ErrorCode::invalid_argument, file.path + " has no audio");
    }
    const usize frames = sound.audio.frames();
    const bool cut = limits.max_frames != 0 && frames > limits.max_frames;
    if (cut) {
        sound.audio.samples.resize(limits.max_frames);
    }
    const bool looped = sound.sample.info.loop;
    fit_loop(sound, decoded.value().source_rate);
    if (notes != nullptr && cut) {
        notes->push_back(sound.sample.name + " was cut from " + seconds_text(frames, sound.audio.sample_rate) + " to " +
                         seconds_text(limits.max_frames, sound.audio.sample_rate) +
                         ", the longest sound of this sampler");
    }
    if (notes != nullptr && looped && !sound.sample.info.loop) {
        notes->push_back(sound.sample.name + " lost its loop, because the loop is not inside the sound");
    }
    return sound;
}

/// Keeps the printable characters, and makes the letters capitals.
std::string printable_name(std::string_view name) {
    std::string out = text::ascii_upper(name);
    std::erase_if(out, [](char c) {
        /// Tells if a character is not printable ASCII.
        return c < ' ' || c > '~';
    });
    return out;
}

/// Keeps the letters and digits from the first letter on, and makes the letters capitals.
std::string plain_name(std::string_view name) {
    std::string out;
    for (const char c : text::ascii_upper(name)) {
        const bool letter = c >= 'A' && c <= 'Z';
        const bool digit = c >= '0' && c <= '9';
        if (letter || (digit && !out.empty())) {
            out += c;
        }
    }
    return out;
}

/// Goes through the Akai code, so that the name has only the characters of the sampler.
std::string akai_name(std::string_view name) {
    return formats::akai_text(formats::akai_code(name));
}

/// Gives a name that the sampler takes and that no other sound has. Two sounds with the same start get a number at the
/// end of the name.
/// @param used The names so far. The function adds the new one.
std::string unique_name(std::string_view name, const SamplerLimits& limits, std::set<std::string>& used) {
    std::string clean = limits.clean_name(name).substr(0, limits.name_chars);
    clean.resize(clean.find_last_not_of(' ') + 1);
    if (clean.empty()) {
        clean = "SOUND";
    }
    std::string out = clean;
    for (int n = 2; !used.insert(out).second; ++n) {
        const std::string number = std::to_string(n);
        out = clean.substr(0, limits.name_chars - number.size()) + number;
    }
    return out;
}

/// The base of the makers of sampler disks. It finds the sounds, decodes them and fits them to the sampler. A derived
/// class gives the limits and makes the disk.
class SamplerMaker : public DiskMaker {
public:
    /// Sampler disks have no folders.
    bool folders() const noexcept override { return false; }

    /// Finds the sounds of audio files, folders, E-mu banks and disk images.
    Result<Files> gather(std::span<const std::filesystem::path> sources) const override {
        Files out;
        for (const auto& source : sources) {
            std::error_code ec;
            const usize before = out.size();
            const bool folder = std::filesystem::is_directory(source, ec);
            if (auto r = folder ? add_folder_sounds(source, 0, out) : add_file_sounds(source, out); !r.ok()) {
                return r.error();
            }
            if (out.size() == before) {
                return fail(ErrorCode::not_found, path_to_utf8(source.filename()) + " has no sounds");
            }
        }
        return out;
    }

protected:
    /// Gives the limits of the sampler for a format.
    [[nodiscard]] virtual SamplerLimits limits(const DiskMakerFormat& format) const noexcept = 0;
    /// Makes the image from the sounds. Each sound has a name that the sampler takes.
    [[nodiscard]] virtual Result<std::vector<u8>> make_disk(const DiskMakerFormat& format, const std::string& label,
                                                            std::vector<SamplerSound> sounds) const = 0;

    /// Decodes the files and calls make_disk.
    Result<std::vector<u8>> make_format(const DiskMakerFormat& format, const DiskMakeRequest& request,
                                        std::vector<std::string>* notes) const final {
        const SamplerLimits limit = limits(format);
        std::vector<SamplerSound> sounds;
        std::set<std::string> names;
        for (const auto& file : request.files) {
            auto sound = make_sound(file, limit, notes);
            if (!sound.ok()) {
                return sound.error();
            }
            sound.value().sample.name = unique_name(sound.value().sample.name, limit, names);
            sounds.push_back(std::move(sound).value());
        }
        return make_disk(format, request.label, std::move(sounds));
    }
};

/// Makes the floppies of the Akai S series: one sample file for each sound.
class AkaiMaker final : public SamplerMaker {
public:
    /// Gives "akai".
    std::string_view system() const noexcept override { return "akai"; }
    /// Gives the name of the samplers.
    std::string_view title() const noexcept override { return "Akai S series sampler"; }
    /// Gives the double and high density floppies of each family.
    std::span<const DiskMakerFormat> formats() const noexcept override { return kFormats; }
    /// Tells what becomes of the sounds.
    std::string_view file_notes() const noexcept override {
        return "Takes audio files, E-mu banks and the disk images of samplers. Each sound becomes a mono sample with "
               "its loop and root key. The disk has no programs: make a program on the sampler. The label is the disk "
               "name of an S1000 or S3000 disk.";
    }

protected:
    /// The S900 and S950 have shorter names and lower rates.
    SamplerLimits limits(const DiskMakerFormat& format) const noexcept override {
        const bool s900 = kind(format).family == fs::AkaiFamily::s900;
        return {.name_chars = s900 ? formats::kAkaiS900NameChars : formats::kAkaiNameChars,
                .clean_name = akai_name,
                .max_rate = kind(format).max_rate};
    }

    /// Encodes each sound as a sample file.
    Result<std::vector<u8>> make_disk(const DiskMakerFormat& format, const std::string& label,
                                      std::vector<SamplerSound> sounds) const override {
        const Kind& k = kind(format);
        std::vector<fs::AkaiNewFile> files;
        for (const auto& s : sounds) {
            auto data = formats::encode_akai_sample(s.audio, s.sample, k.sample_family);
            if (!data.ok()) {
                return fail(data.error().code, s.sample.name + ": " + data.error().message);
            }
            files.push_back({s.sample.name, k.type, std::move(data).value()});
        }
        return fs::make_akai_image(k.family, k.high_density, files, label);
    }

private:
    /// The facts of a format.
    struct Kind {
        fs::AkaiFamily family;                    ///< The layout of the disk.
        formats::AkaiSampleFamily sample_family;  ///< The layout of the sample files.
        u8 type;                                  ///< The file type of a sample.
        bool high_density;                        ///< 1.6 MB, not 800 KB.
        u32 max_rate;                             ///< The highest sample rate.
    };
    static constexpr std::array<DiskMakerFormat, 6> kFormats{{
        {"s1000-hd", "1.6 MB, S1000 and S1100", ".img"},
        {"s1000-dd", "800 KB, S1000 and S1100", ".img"},
        {"s3000-hd", "1.6 MB, S2000, S2800, S3000 and S3200", ".img"},
        {"s3000-dd", "800 KB, S2000, S2800, S3000 and S3200", ".img"},
        {"s950-hd", "1.6 MB, S950", ".img"},
        {"s900-dd", "800 KB, S900 and S950", ".img"},
    }};
    static constexpr std::array<Kind, 6> kKinds{{
        {fs::AkaiFamily::s1000, formats::AkaiSampleFamily::s1000, fs::kAkaiS1000Sample, true, 44100},
        {fs::AkaiFamily::s1000, formats::AkaiSampleFamily::s1000, fs::kAkaiS1000Sample, false, 44100},
        {fs::AkaiFamily::s3000, formats::AkaiSampleFamily::s3000, fs::kAkaiS3000Sample, true, 44100},
        {fs::AkaiFamily::s3000, formats::AkaiSampleFamily::s3000, fs::kAkaiS3000Sample, false, 44100},
        {fs::AkaiFamily::s900, formats::AkaiSampleFamily::s900, fs::kAkaiS900Sample, true, 48000},
        {fs::AkaiFamily::s900, formats::AkaiSampleFamily::s900, fs::kAkaiS900Sample, false, 40000},
    }};

    /// Gives the facts of a format of kFormats.
    static const Kind& kind(const DiskMakerFormat& format) noexcept {
        return kKinds[static_cast<usize>(&format - kFormats.data())];
    }
};

/// Makes the floppies of the Ensoniq EPS, EPS-16 Plus and ASR: one instrument for each sound, or one instrument with a
/// sound on each key.
class EnsoniqMaker final : public SamplerMaker {
public:
    /// Gives "ensoniq".
    std::string_view system() const noexcept override { return "ensoniq"; }
    /// Gives the name of the samplers.
    std::string_view title() const noexcept override { return "Ensoniq EPS and ASR sampler"; }
    /// Gives the double and high density floppies, each with instruments or with a kit.
    std::span<const DiskMakerFormat> formats() const noexcept override { return kFormats; }
    /// Tells what becomes of the sounds.
    std::string_view file_notes() const noexcept override {
        return "Takes audio files, E-mu banks and the disk images of samplers. Each sound becomes a mono instrument "
               "with its loop and root key (at most 38). A kit is one instrument with a sound on each key from C2, at "
               "its own pitch (at most 73). The label has at most 7 characters and is also the name of the kit.";
    }

protected:
    /// The clock of the EPS gives rates up to 52 kHz.
    SamplerLimits limits(const DiskMakerFormat&) const noexcept override {
        return {.name_chars = 12, .clean_name = printable_name, .max_rate = 48000};
    }

    /// Encodes the instruments.
    Result<std::vector<u8>> make_disk(const DiskMakerFormat& format, const std::string& label,
                                      std::vector<SamplerSound> sounds) const override {
        const bool kit = format.name.ends_with("-kit");
        if (kit && sounds.size() > kKitKeys) {
            return fail(ErrorCode::invalid_argument,
                        "A kit has room for " + std::to_string(kKitKeys) + " sounds, one on each key from C2");
        }
        std::vector<formats::EnsoniqSound> zones;
        for (usize i = 0; i < sounds.size(); ++i) {
            formats::EnsoniqSound zone{std::move(sounds[i].audio), std::move(sounds[i].sample)};
            if (kit) {
                zone.low_key = zone.high_key = zone.sample.info.root_key = static_cast<u8>(kKitFirstKey + i);
            }
            zones.push_back(std::move(zone));
        }
        std::vector<fs::EnsoniqNewFile> files;
        const usize step = kit ? std::max<usize>(zones.size(), 1) : 1;
        for (usize i = 0; i < zones.size(); i += step) {
            const std::string name = !kit ? zones[i].sample.name : label.empty() ? "KIT" : text::ascii_upper(label);
            auto data = formats::encode_ensoniq_instrument(name, std::span(zones).subspan(i, step));
            if (!data.ok()) {
                return fail(data.error().code, name + ": " + data.error().message);
            }
            files.push_back({name, formats::kEnsoniqInstrumentType, std::move(data).value()});
        }
        return fs::make_ensoniq_image(files, label, format.name.starts_with("asr"));
    }

private:
    /// The first key of a kit (C2, where drum kits start) and its count of keys.
    static constexpr u8 kKitFirstKey = 36;
    static constexpr usize kKitKeys = formats::kEnsoniqHighKey - kKitFirstKey + 1;
    static constexpr std::array<DiskMakerFormat, 4> kFormats{{
        {"eps", "800 KB, EPS, EPS-16 Plus and ASR, instruments", ".img"},
        {"eps-kit", "800 KB, EPS, EPS-16 Plus and ASR, one kit", ".img"},
        {"asr", "1.6 MB, ASR-10 and ASR-88, instruments", ".img"},
        {"asr-kit", "1.6 MB, ASR-10 and ASR-88, one kit", ".img"},
    }};
};

/// Makes the 8-inch floppies of the Fairlight CMI: one voice for each sound.
class FairlightMaker final : public SamplerMaker {
public:
    /// Gives "fairlight".
    std::string_view system() const noexcept override { return "fairlight"; }
    /// Gives the name of the instrument.
    std::string_view title() const noexcept override { return "Fairlight CMI"; }
    /// Gives the disks with two sides and with one side.
    std::span<const DiskMakerFormat> formats() const noexcept override { return kFormats; }
    /// Tells what becomes of the sounds.
    std::string_view file_notes() const noexcept override {
        return "Takes audio files, E-mu banks and the disk images of samplers. Each sound becomes a mono 8-bit voice "
               "of at most 1.16 seconds, which plays at its own pitch on the key A (110 Hz). A longer sound is cut. "
               "The disk has no system: use it in the second drive. Names have at most 8 letters and digits.";
    }

protected:
    /// A voice has one rate and one length.
    SamplerLimits limits(const DiskMakerFormat&) const noexcept override {
        return {.name_chars = 8,
                .clean_name = plain_name,
                .fixed_rate = formats::kCmiSampleRate,
                .max_frames = formats::kCmiVoiceSamples};
    }

    /// Encodes each sound as a voice file.
    Result<std::vector<u8>> make_disk(const DiskMakerFormat& format, const std::string& label,
                                      std::vector<SamplerSound> sounds) const override {
        std::vector<fs::QdosNewFile> files;
        for (const auto& s : sounds) {
            auto data = formats::encode_cmi_voice(s.audio, s.sample.info);
            if (!data.ok()) {
                return fail(data.error().code, s.sample.name + ": " + data.error().message);
            }
            files.push_back({s.sample.name, "VC", 0, std::move(data).value()});
        }
        fs::QdosDiskOptions options;
        if (!label.empty()) {
            options.label = text::ascii_upper(label);
        }
        options.double_sided = format.name == "cmi-ds";
        return fs::make_qdos_image(files, options);
    }

private:
    static constexpr std::array<DiskMakerFormat, 2> kFormats{{
        {"cmi-ds", "500 KB 8-inch, two sides", ".img"},
        {"cmi-ss", "250 KB 8-inch, one side", ".img"},
    }};
};

const AkaiMaker kAkai;
const EnsoniqMaker kEnsoniq;
const FairlightMaker kFairlight;
const std::array<const DiskMaker*, 3> kSamplers{&kAkai, &kEnsoniq, &kFairlight};

}  // namespace

/// Gives the table.
std::span<const DiskMaker* const> sampler_disk_makers() noexcept {
    return kSamplers;
}

}  // namespace dc::dub::detail
