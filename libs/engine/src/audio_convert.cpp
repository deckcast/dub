// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/audio_convert.hpp"

#include "deckcast/dub/dsd_input.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dsp/dither.hpp>
#include <deckcast/dsp/dsd.hpp>
#include <deckcast/formats/aiff.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/formats/pcm.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/encoder.hpp>
#include <deckcast/tags/tags.hpp>

#include <algorithm>
#include <memory>
#include <span>
#include <system_error>
#include <utility>
#include <variant>

namespace dc::dub {

namespace {

/// The frames of one block of the conversion.
constexpr usize kBlockFrames = 8192;

/// The PCM rate of a DSD input when the settings keep the rate.
constexpr u32 kDsdInputRate = 88'200;

/// Gives the FFmpeg codec of a format that the FFmpeg encoder writes.
std::optional<media::Codec> codec_of(AudioOutput output) noexcept {
    switch (output) {
        case AudioOutput::flac: return media::Codec::flac;
        case AudioOutput::alac: return media::Codec::alac;
        case AudioOutput::mp3: return media::Codec::mp3;
        case AudioOutput::aac: return media::Codec::aac;
        case AudioOutput::opus: return media::Codec::opus;
        case AudioOutput::vorbis: return media::Codec::vorbis;
        case AudioOutput::wav:
        case AudioOutput::aiff:
        case AudioOutput::dsf:
        case AudioOutput::dsdiff: break;
    }
    return std::nullopt;
}

/// Tells if the cancel flag is set.
bool cancelled(const std::atomic<bool>* cancel) noexcept {
    return cancel != nullptr && cancel->load();
}

/// Gives the error of a cancelled file.
Error cancel_error() {
    return Error{ErrorCode::conflict, "The conversion was cancelled"};
}

/// Gives the part file of an output: "<file>.part".
std::filesystem::path part_of(const std::filesystem::path& file) {
    auto part = file;
    part += ".part";
    return part;
}

/// Tells if a rate is 1, 2, 4 or 8 times the base rate.
bool in_family(u32 rate, u32 base) noexcept {
    return rate == base || rate == base * 2 || rate == base * 4 || rate == base * 8;
}

/// Gives the PCM rate for the DSD modulator: the input rate when the modulator takes it, else 88.2 kHz or 96 kHz in
/// the family of the DSD rate.
u32 modulator_rate(u32 input_rate, u32 dsd_rate) noexcept {
    const u32 base = dsd_rate % 3'072'000 == 0 ? 48'000 : 44'100;
    return in_family(input_rate, base) ? input_rate : base * 2;
}

/// The audio source of one file: an FFmpeg decoder, or PCM in memory from a DSD file.
class Source {
public:
    /// Opens an FFmpeg decoder that gives the rate, or the input rate when rate is 0.
    static Result<Source> open_ffmpeg(const std::filesystem::path& file, u32 rate) {
        auto decoder = media::Decoder::open(file, media::DecoderOptions{rate, 0});
        if (!decoder.ok()) {
            return decoder.error();
        }
        Source s;
        s.decoder_ = std::move(decoder).value();
        const auto& info = s.decoder_->info();
        if (info.duration_s && info.sample_rate > 0) {
            s.total_ = static_cast<u64>(*info.duration_s * static_cast<f64>(s.decoder_->sample_rate()));
        }
        return s;
    }

    /// Takes PCM in memory.
    static Source from_memory(formats::PcmAudio audio) {
        Source s;
        s.total_ = audio.frames();
        s.memory_ = std::move(audio);
        return s;
    }

    /// Gives the rate of the audio.
    [[nodiscard]] u32 rate() const noexcept { return decoder_ ? decoder_->sample_rate() : memory_.sample_rate; }

    /// Gives the channels of the audio.
    [[nodiscard]] u16 channels() const noexcept { return decoder_ ? decoder_->channels() : memory_.channels; }

    /// Gives the frames of the audio, or 0 when they are not known.
    [[nodiscard]] u64 total() const noexcept { return total_; }

    /// Fills the buffer with whole frames and gives the number of frames. 0 is the end.
    Result<usize> read(std::span<f32> buffer) {
        if (decoder_) {
            return decoder_->read(buffer);
        }
        const usize ch = std::max<usize>(memory_.channels, 1);
        const usize left = memory_.samples.size() - std::min(memory_.samples.size(), at_);
        const usize n = std::min(left, buffer.size() / ch * ch);
        std::copy_n(memory_.samples.begin() + static_cast<std::ptrdiff_t>(at_), n, buffer.begin());
        at_ += n;
        return n / ch;
    }

private:
    std::unique_ptr<media::Decoder> decoder_;
    formats::PcmAudio memory_;
    usize at_{0};
    u64 total_{0};
};

/// Gives the bits of the samples of a file from its headers, or 0 when the file has none (lossy and float files).
int source_bits(const std::filesystem::path& file) {
    if (!tags::is_supported_extension(file)) {
        return 0;
    }
    auto props = tags::read_properties(file);
    return props.ok() ? props.value().bits_per_sample : 0;
}

/// Gives the dither of the settings for a number of bits and a rate.
std::optional<dsp::Dither> make_dither(AudioDither dither, int bits, u32 rate) {
    switch (dither) {
        case AudioDither::none: return std::nullopt;
        case AudioDither::tpdf: return dsp::Dither(bits, dsp::NoiseShaping::none);
        case AudioDither::shaped:
            return dsp::Dither(bits, rate == 44'100 ? dsp::NoiseShaping::lipshitz : dsp::NoiseShaping::first_order);
    }
    return std::nullopt;
}

/// Writes the blocks of a source to an output file. Each kind of output has its own sink.
class Sink {
public:
    /// Destroys the sink. A sink that did not finish leaves no output file.
    virtual ~Sink() = default;
    /// Adds interleaved frames.
    virtual Result<void> write(std::span<const f32> interleaved) = 0;
    /// Completes the file and gives it its name.
    virtual Result<void> finish() = 0;
};

/// Writes through the FFmpeg encoder of core.
class EncoderSink final : public Sink {
public:
    /// Keeps the encoder.
    explicit EncoderSink(std::unique_ptr<media::Encoder> encoder) : encoder_(std::move(encoder)) {}
    /// Encodes the frames.
    Result<void> write(std::span<const f32> interleaved) override { return encoder_->write(interleaved); }
    /// Finishes the encoder, which gives the file its name.
    Result<void> finish() override { return encoder_->finish(); }

private:
    std::unique_ptr<media::Encoder> encoder_;
};

/// Keeps the audio in memory and writes a WAV or AIFF file at the end, through a part file.
class PcmFileSink final : public Sink {
public:
    /// Keeps the file, the format and the audio facts.
    PcmFileSink(std::filesystem::path file, bool aiff, formats::SampleFormat format, u32 rate, u16 channels)
        : file_(std::move(file)), aiff_(aiff), format_(format) {
        audio_.sample_rate = rate;
        audio_.channels = channels;
        audio_.source_format = format;
    }
    /// Adds the frames to the audio in memory.
    Result<void> write(std::span<const f32> interleaved) override {
        audio_.samples.insert(audio_.samples.end(), interleaved.begin(), interleaved.end());
        return {};
    }
    /// Writes the part file, then gives it its name.
    Result<void> finish() override {
        const auto part = part_of(file_);
        auto ok = aiff_ ? formats::write_aiff(part, audio_, format_) : formats::write_wav(part, audio_, format_);
        if (!ok.ok()) {
            std::error_code ec;
            std::filesystem::remove(part, ec);
            return ok.error();
        }
        std::error_code ec;
        std::filesystem::rename(part, file_, ec);
        if (ec) {
            std::filesystem::remove(part, ec);
            return Error{ErrorCode::io, "Cannot give the file its name: " + path_to_utf8(file_)};
        }
        return {};
    }

private:
    std::filesystem::path file_;
    bool aiff_;
    formats::SampleFormat format_;
    formats::PcmAudio audio_;
};

/// Modulates PCM to DSD and writes a DSF or DSDIFF file part by part.
class DsdSink final : public Sink {
public:
    /// Makes the modulator and opens the file.
    static Result<std::unique_ptr<DsdSink>> create(const std::filesystem::path& file, bool dsdiff, u32 pcm_rate,
                                                   u32 dsd_rate, u16 channels) {
        auto modulator = dsp::PcmToDsd::make(pcm_rate, dsd_rate, channels);
        if (!modulator.ok()) {
            return Error{ErrorCode::unsupported, modulator.error().message};
        }
        formats::DsdFileFormat format;
        format.kind = dsdiff ? formats::DsdFileKind::dsdiff : formats::DsdFileKind::dsf;
        format.sample_rate = dsd_rate;
        format.channels = channels;
        auto writer = formats::DsdFileWriter::create(file, format);
        if (!writer.ok()) {
            return writer.error();
        }
        return std::unique_ptr<DsdSink>(new DsdSink(std::move(modulator).value(), std::move(writer).value(), channels));
    }
    /// Modulates the frames and writes the whole bytes of each channel.
    Result<void> write(std::span<const f32> interleaved) override {
        modulator_.process(interleaved, out_);
        return flush(false);
    }
    /// Modulates the rest, pads the last byte with DSD silence and closes the file.
    Result<void> finish() override {
        modulator_.finish(out_);
        if (auto ok = flush(true); !ok.ok()) {
            return ok;
        }
        return writer_.finish();
    }

private:
    /// Keeps the parts.
    DsdSink(dsp::PcmToDsd modulator, formats::DsdFileWriter writer, u16 channels)
        : modulator_(std::move(modulator)), writer_(std::move(writer)), out_(channels) {}

    /// Writes the bytes that each channel has. At the end, the channels are made the same length.
    Result<void> flush(bool end) {
        usize n = out_.empty() ? 0 : out_.front().size();
        for (const auto& c : out_) {
            n = end ? std::max(n, c.size()) : std::min(n, c.size());
        }
        if (n == 0) {
            return {};
        }
        std::vector<std::span<const u8>> spans;
        for (auto& c : out_) {
            if (c.size() < n) {
                c.resize(n, formats::kDsdSilence);
            }
            spans.emplace_back(c.data(), n);
        }
        auto ok = writer_.write(spans);
        for (auto& c : out_) {
            c.erase(c.begin(), c.begin() + static_cast<std::ptrdiff_t>(n));
        }
        return ok;
    }

    dsp::PcmToDsd modulator_;
    formats::DsdFileWriter writer_;
    std::vector<std::vector<u8>> out_;
};

/// Copies a DSD file to another DSD container without a change of the samples, when the rate is the rate of the
/// output. It gives no value when the input cannot go this way (for example DST, or another rate).
std::optional<Result<void>> copy_dsd(const std::filesystem::path& input, const std::filesystem::path& output,
                                     bool dsdiff, u32 dsd_rate) {
    auto dsd = formats::read_dsd(input);
    if (!dsd.ok() || dsd.value().sample_rate != dsd_rate) {
        return std::nullopt;
    }
    const auto& audio = dsd.value();
    formats::DsdFileFormat format;
    format.kind = dsdiff ? formats::DsdFileKind::dsdiff : formats::DsdFileKind::dsf;
    format.sample_rate = audio.sample_rate;
    format.channels = static_cast<u32>(audio.channel_count());
    auto writer = formats::DsdFileWriter::create(output, format);
    if (!writer.ok()) {
        return Result<void>(writer.error());
    }
    std::vector<std::span<const u8>> spans;
    for (const auto& c : audio.channels) {
        spans.emplace_back(c.data(), std::min<usize>(c.size(), static_cast<usize>((audio.samples + 7) / 8)));
    }
    if (auto ok = writer.value().write(spans); !ok.ok()) {
        return ok;
    }
    return writer.value().finish();
}

}  // namespace

/// Gives the command-line name.
const char* audio_output_key(AudioOutput output) noexcept {
    switch (output) {
        case AudioOutput::flac: return "flac";
        case AudioOutput::alac: return "alac";
        case AudioOutput::wav: return "wav";
        case AudioOutput::aiff: return "aiff";
        case AudioOutput::mp3: return "mp3";
        case AudioOutput::aac: return "aac";
        case AudioOutput::opus: return "opus";
        case AudioOutput::vorbis: return "vorbis";
        case AudioOutput::dsf: return "dsf";
        case AudioOutput::dsdiff: return "dsdiff";
    }
    return "flac";
}

/// Gives the window name.
const char* audio_output_name(AudioOutput output) noexcept {
    switch (output) {
        case AudioOutput::flac: return "FLAC";
        case AudioOutput::alac: return "Apple Lossless (ALAC)";
        case AudioOutput::wav: return "WAV";
        case AudioOutput::aiff: return "AIFF";
        case AudioOutput::mp3: return "MP3";
        case AudioOutput::aac: return "AAC";
        case AudioOutput::opus: return "Opus";
        case AudioOutput::vorbis: return "Ogg Vorbis";
        case AudioOutput::dsf: return "DSF (DSD)";
        case AudioOutput::dsdiff: return "DSDIFF (DSD)";
    }
    return "FLAC";
}

/// Gives the extension with the dot.
const char* audio_output_extension(AudioOutput output) noexcept {
    switch (output) {
        case AudioOutput::flac: return ".flac";
        case AudioOutput::alac: return ".m4a";
        case AudioOutput::wav: return ".wav";
        case AudioOutput::aiff: return ".aiff";
        case AudioOutput::mp3: return ".mp3";
        case AudioOutput::aac: return ".m4a";
        case AudioOutput::opus: return ".opus";
        case AudioOutput::vorbis: return ".ogg";
        case AudioOutput::dsf: return ".dsf";
        case AudioOutput::dsdiff: return ".dff";
    }
    return ".flac";
}

/// Compares the key with the key of each format.
Result<AudioOutput> parse_audio_output(std::string_view key) {
    for (const auto o : kAudioOutputs) {
        if (key == audio_output_key(o)) {
            return o;
        }
    }
    if (key == "dff") {
        return AudioOutput::dsdiff;
    }
    return Error{ErrorCode::invalid_argument,
                 "Unknown audio format: " + std::string(key) +
                     " (use flac, alac, wav, aiff, mp3, aac, opus, vorbis, dsf or dsdiff)"};
}

/// FLAC, ALAC, WAV and AIFF.
bool is_lossless_pcm(AudioOutput output) noexcept {
    return output == AudioOutput::flac || output == AudioOutput::alac || output == AudioOutput::wav ||
           output == AudioOutput::aiff;
}

/// DSF and DSDIFF.
bool is_dsd_output(AudioOutput output) noexcept {
    return output == AudioOutput::dsf || output == AudioOutput::dsdiff;
}

/// The formats without an FFmpeg codec are always there.
bool can_write(AudioOutput output) noexcept {
    const auto codec = codec_of(output);
    return !codec || media::has_encoder(*codec);
}

/// Gives the command-line name of a dither.
const char* audio_dither_key(AudioDither dither) noexcept {
    switch (dither) {
        case AudioDither::none: return "none";
        case AudioDither::tpdf: return "tpdf";
        case AudioDither::shaped: return "shaped";
    }
    return "tpdf";
}

/// Compares the key with the three names.
Result<AudioDither> parse_audio_dither(std::string_view key) {
    for (const auto d : {AudioDither::none, AudioDither::tpdf, AudioDither::shaped}) {
        if (key == audio_dither_key(d)) {
            return d;
        }
    }
    return Error{ErrorCode::invalid_argument, "Unknown dither: " + std::string(key) + " (use none, tpdf or shaped)"};
}

/// Counts the results that are not ok.
usize AudioConvertReport::failed() const noexcept {
    return static_cast<usize>(std::count_if(files.begin(), files.end(), [](const auto& f) { return !f.ok; }));
}

/// Puts the name of the input with the new extension in the output folder.
std::filesystem::path audio_output_path(const std::filesystem::path& input, const AudioConvertSettings& settings) {
    const auto folder = settings.output_dir.empty() ? input.parent_path() : settings.output_dir;
    const std::string ext = audio_output_extension(settings.format);
    auto out = folder / (path_to_utf8(input.stem()) + ext);
    std::error_code ec;
    if (out == input || std::filesystem::equivalent(out, input, ec)) {
        out = folder / (path_to_utf8(input.stem()) + " (converted)" + ext);
    }
    return out;
}

/// Opens the source, selects the rate and the bits, writes the output block by block, then copies the tags.
Result<AudioFileResult> convert_audio_file(const std::filesystem::path& input, const std::filesystem::path& output,
                                           const AudioConvertSettings& settings,
                                           const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    if (!can_write(settings.format)) {
        return Error{ErrorCode::unsupported,
                     std::string("This build cannot write ") + audio_output_name(settings.format)};
    }
    std::error_code ec;
    if (std::filesystem::exists(output, ec) && !settings.overwrite) {
        return Error{ErrorCode::conflict, "The file exists: " + path_to_utf8(output)};
    }
    if (std::filesystem::equivalent(input, output, ec)) {
        return Error{ErrorCode::invalid_argument, "The output is the input: " + path_to_utf8(input)};
    }
    if (!output.parent_path().empty()) {
        std::filesystem::create_directories(output.parent_path(), ec);
    }

    AudioFileResult result;
    result.input = input;
    result.output = output;
    const bool dsd_in = is_dsd_file(input);
    const bool dsd_out = is_dsd_output(settings.format);

    // DSD to DSD at the same rate keeps the samples as they are.
    if (dsd_in && dsd_out) {
        if (std::filesystem::exists(output, ec)) {
            std::filesystem::remove(output, ec);
        }
        if (auto copied = copy_dsd(input, output, settings.format == AudioOutput::dsdiff, settings.dsd_rate)) {
            if (!copied->ok()) {
                return copied->error();
            }
            result.ok = true;
            result.sample_rate = settings.dsd_rate;
            if (progress) {
                progress(1.0);
            }
            if (settings.keep_tags && settings.format == AudioOutput::dsf) {
                if (auto tags = tags::read_tags(input); tags.ok()) {
                    result.tags_copied = tags::write_tags(output, tags.value()).ok();
                }
            }
            return result;
        }
    }

    // The PCM rate of the source.
    u32 rate = settings.sample_rate;
    std::optional<Source> source;
    if (dsd_in) {
        if (rate == 0) {
            rate = dsd_out ? modulator_rate(kDsdInputRate, settings.dsd_rate) : kDsdInputRate;
        }
        auto pcm = read_dsd_as_pcm(input, rate, cancel);
        if (!pcm.ok()) {
            return pcm.error();
        }
        source = Source::from_memory(std::move(pcm).value().audio);
    } else {
        if (rate == 0 && dsd_out) {
            auto probe = media::Decoder::open(input);
            if (!probe.ok()) {
                return probe.error();
            }
            rate = modulator_rate(probe.value()->sample_rate(), settings.dsd_rate);
        }
        auto opened = Source::open_ffmpeg(input, rate);
        if (!opened.ok()) {
            return opened.error();
        }
        source = std::move(opened).value();
    }
    if (cancelled(cancel)) {
        return cancel_error();
    }
    const u32 pcm_rate = source->rate();
    const u16 channels = source->channels();
    if (pcm_rate == 0 || channels == 0) {
        return Error{ErrorCode::parse, "The file has no audio: " + path_to_utf8(input)};
    }

    // The bits of a lossless PCM output, and the dither when the samples lose bits.
    int bits = 0;
    std::optional<dsp::Dither> dither;
    if (is_lossless_pcm(settings.format)) {
        const int in_bits = dsd_in ? 0 : source_bits(input);
        bits = settings.bits != 0 ? settings.bits : (in_bits == 16 ? 16 : 24);
        if (bits == 32 && settings.format != AudioOutput::wav) {
            return Error{ErrorCode::unsupported, "Only WAV files take 32-bit float samples"};
        }
        if (bits != 16 && bits != 24 && bits != 32) {
            return Error{ErrorCode::invalid_argument, "The bits must be 16, 24 or 32"};
        }
        const bool resampled = !dsd_in && settings.sample_rate != 0;
        if (bits < 32 && (in_bits == 0 || in_bits > bits || resampled)) {
            dither = make_dither(settings.dither, bits, pcm_rate);
        }
    }

    // The sink of the output format.
    std::unique_ptr<Sink> sink;
    if (dsd_out) {
        auto made =
            DsdSink::create(output, settings.format == AudioOutput::dsdiff, pcm_rate, settings.dsd_rate, channels);
        if (!made.ok()) {
            return made.error();
        }
        sink = std::move(made).value();
    } else if (settings.format == AudioOutput::wav || settings.format == AudioOutput::aiff) {
        const auto format = bits == 16   ? formats::SampleFormat::int16
                            : bits == 24 ? formats::SampleFormat::int24
                                         : formats::SampleFormat::float32;
        sink = std::make_unique<PcmFileSink>(output, settings.format == AudioOutput::aiff, format, pcm_rate, channels);
    } else {
        media::EncoderOptions options;
        options.codec = *codec_of(settings.format);
        options.sample_rate = pcm_rate;
        options.channels = channels;
        options.bit_rate = s64{settings.bit_rate_kbps} * 1000;
        options.bits_per_sample = bits == 0 ? 16 : bits;
        auto encoder = media::Encoder::create(output, options);
        if (!encoder.ok()) {
            return encoder.error();
        }
        sink = std::make_unique<EncoderSink>(std::move(encoder).value());
    }

    // The blocks.
    std::vector<f32> block(kBlockFrames * channels);
    u64 done = 0;
    for (;;) {
        if (cancelled(cancel)) {
            return cancel_error();
        }
        auto n = source->read(block);
        if (!n.ok()) {
            return n.error();
        }
        if (n.value() == 0) {
            break;
        }
        const std::span<f32> part(block.data(), n.value() * channels);
        if (dither) {
            dither->process(part, channels);
        }
        if (auto ok = sink->write(part); !ok.ok()) {
            return ok.error();
        }
        done += n.value();
        if (progress && source->total() > 0) {
            progress(std::min(1.0, static_cast<f64>(done) / static_cast<f64>(source->total())));
        }
    }
    if (std::filesystem::exists(output, ec)) {
        std::filesystem::remove(output, ec);
    }
    if (auto ok = sink->finish(); !ok.ok()) {
        return ok.error();
    }
    sink.reset();
    result.ok = true;
    result.sample_rate = dsd_out ? settings.dsd_rate : pcm_rate;
    result.bits = bits;

    // The tags and the pictures.
    if (settings.keep_tags && tags::is_supported_extension(input) && tags::is_supported_extension(output)) {
        if (auto tags = tags::read_tags(input); tags.ok()) {
            result.tags_copied = tags::write_tags(output, tags.value()).ok();
        }
    }
    if (progress) {
        progress(1.0);
    }
    return result;
}

/// Checks the settings, then converts each file and keeps its result.
Result<AudioConvertReport> convert_audio(const AudioConvertSettings& settings, const AudioConvertProgress& progress,
                                         const std::atomic<bool>* cancel) {
    if (settings.inputs.empty()) {
        return Error{ErrorCode::invalid_argument, "Give one or more audio files"};
    }
    if (!can_write(settings.format)) {
        return Error{ErrorCode::unsupported,
                     std::string("This build cannot write ") + audio_output_name(settings.format)};
    }
    if (is_dsd_output(settings.format) && !in_family(settings.dsd_rate, 2'822'400) &&
        !in_family(settings.dsd_rate, 3'072'000)) {
        return Error{ErrorCode::invalid_argument, "The DSD rate must be DSD64 to DSD512"};
    }
    AudioConvertReport report;
    const auto count = static_cast<f64>(settings.inputs.size());
    for (usize i = 0; i < settings.inputs.size(); ++i) {
        if (cancelled(cancel)) {
            return cancel_error();
        }
        const auto& input = settings.inputs[i];
        const auto output = audio_output_path(input, settings);
        if (progress) {
            progress(i, static_cast<f64>(i) / count);
        }
        auto one = convert_audio_file(
            input, output, settings,
            [&](f64 f) {
                if (progress) {
                    progress(i, (static_cast<f64>(i) + f) / count);
                }
            },
            cancel);
        if (!one.ok() && cancelled(cancel)) {
            return cancel_error();
        }
        if (one.ok()) {
            report.files.push_back(std::move(one).value());
        } else {
            AudioFileResult failed;
            failed.input = input;
            failed.output = output;
            failed.error = one.error().message;
            report.files.push_back(std::move(failed));
        }
    }
    if (progress) {
        progress(settings.inputs.size(), 1.0);
    }
    return report;
}

}  // namespace dc::dub
