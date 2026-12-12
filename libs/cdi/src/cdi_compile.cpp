// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dub/cdi_compile.hpp>

#include <deckcast/formats/cdi_image.hpp>
#include <deckcast/formats/os9_module.hpp>
#include <deckcast/fs/cdi_plan.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace dc::dub {
namespace {

/// The video coding bytes of the picture codings (cdi-format.md 8.1).
u8 video_coding(CdiPictureCoding c) {
    switch (c) {
        case CdiPictureCoding::dyuv: return 5;
        case CdiPictureCoding::clut7: return 1;
        case CdiPictureCoding::rl7: return 4;
    }
    return 5;
}

/// The value for "no coding" and "no scene" in the scene table.
constexpr u8 kNone8 = 0xFF;
/// The value for "no scene" in the scene table.
constexpr u16 kNone16 = 0xFFFF;

/// Appends a big-endian 16-bit value.
void put16(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v >> 8));
    out.push_back(static_cast<u8>(v));
}

/// Appends a big-endian 32-bit value.
void put32(std::vector<u8>& out, u32 v) {
    put16(out, v >> 16);
    put16(out, v & 0xFFFFU);
}

/// An action with next and previous resolved: the kind (none, go_to or quit) and a scene number.
struct Resolved {
    CdiActionKind kind{CdiActionKind::none};  ///< none, go_to or quit.
    u16 target{kNone16};                      ///< The scene number for go_to.
};

/// Resolves an action of the scene with number index.
Resolved resolve(const CdiProject& p, usize index, const CdiAction& a) {
    switch (a.kind) {
        case CdiActionKind::go_to: {
            const s64 t = find_cdi_scene(p, a.target);
            return t < 0 ? Resolved{} : Resolved{CdiActionKind::go_to, static_cast<u16>(t)};
        }
        case CdiActionKind::next:
            return index + 1 < p.scenes.size() ? Resolved{CdiActionKind::go_to, static_cast<u16>(index + 1)}
                                               : Resolved{};
        case CdiActionKind::previous:
            return index > 0 ? Resolved{CdiActionKind::go_to, static_cast<u16>(index - 1)} : Resolved{};
        case CdiActionKind::quit: return {CdiActionKind::quit, kNone16};
        case CdiActionKind::none: break;
    }
    return {};
}

/// An encoded picture: the pixel bytes and the values that the record header holds.
struct EncodedPicture {
    std::vector<u8> pixels;     ///< The bytes for the video sectors.
    std::vector<u8> side_data;  ///< DYUV start values (3 per line) or the colour table (128 × 3).
};

/// Encodes a picture that already has the screen size.
Result<EncodedPicture> encode_picture(const std::vector<u8>& rgb, u32 w, u32 h, CdiPictureCoding coding,
                                      bool transparent_first) {
    EncodedPicture out;
    if (coding == CdiPictureCoding::dyuv) {
        auto d = formats::encode_dyuv(rgb, w, h);
        if (!d) {
            return d.error();
        }
        out.pixels = std::move(d.value().pixels);
        for (const auto& s : d.value().starts) {
            out.side_data.insert(out.side_data.end(), s.begin(), s.end());
        }
        return out;
    }
    auto palette = formats::make_palette(rgb, 128);
    auto idx = formats::map_to_palette(rgb, palette);
    if (transparent_first && !idx.empty() && idx[0] != 0) {
        // The colour of the top-left pixel becomes index 0, which the player shows as transparent.
        const u8 t = idx[0];
        std::swap(palette[0], palette[t]);
        for (auto& v : idx) {
            v = v == t ? u8{0} : (v == 0 ? t : v);
        }
    }
    palette.resize(128);
    for (const auto& c : palette) {
        out.side_data.insert(out.side_data.end(), {c.r, c.g, c.b});
    }
    auto bytes = formats::encode_clut(
        idx, w, h, coding == CdiPictureCoding::rl7 ? formats::CdiClutCoding::rl7 : formats::CdiClutCoding::clut7);
    if (!bytes) {
        return bytes.error();
    }
    out.pixels = std::move(bytes).value();
    return out;
}

/// Encodes the audio of a scene to sound blocks of 2324 bytes (2304 of audio and 20 zero bytes).
Result<std::vector<std::vector<u8>>> encode_audio(CdiAssetSource& assets, const CdiScene& s) {
    const auto& f = s.audio_format;
    const u16 channels = f.stereo ? 2 : 1;
    auto pcm = assets.audio(s.audio, f.sample_rate(), channels);
    if (!pcm) {
        return pcm.error();
    }
    if (pcm.value().sample_rate != f.sample_rate() || pcm.value().channels != channels) {
        return fail(ErrorCode::invalid_argument, "The audio source gave the wrong rate or channel count.");
    }
    const auto& src = pcm.value().samples;
    std::vector<s16> ints(src.size());
    for (usize i = 0; i < src.size(); ++i) {
        ints[i] = static_cast<s16>(std::lround(std::clamp(src[i], -1.0F, 1.0F) * 32767.0F));
    }
    formats::CdiAdpcmEncoder enc(f);
    const usize per = static_cast<usize>(f.samples_per_sector()) * channels;
    std::vector<std::vector<u8>> blocks;
    for (usize at = 0; at < ints.size(); at += per) {
        std::vector<u8> block(fs::kCdiForm2Bytes, 0);
        const usize n = std::min(per, ints.size() - at);
        enc.encode(std::span<const s16>(ints).subspan(at, n),
                   std::span<u8, formats::kCdiAudioBlock>(block.data(), formats::kCdiAudioBlock));
        blocks.push_back(std::move(block));
    }
    return blocks;
}

/// The code of the player program, built by player/cdi/build.py. The entry point is at offset 0.
constexpr u8 kPlayerCode[] = {
#include "cdi_player_code.inc"
};

/// Tells how the built-in player shows the transition of a scene when it differs from the
/// preview, or gives nullptr.
const char* player_transition_note(const CdiScene& s) {
    switch (s.transition) {
        case CdiTransition::dissolve:
        case CdiTransition::mosaic:
        case CdiTransition::wipe_left:
        case CdiTransition::wipe_right: return "The player shows this transition as a fade through black.";
        case CdiTransition::wipe_up:
        case CdiTransition::wipe_down:
            return s.coding == CdiPictureCoding::dyuv
                       ? "The player wipes only from a DYUV picture. From other pictures it cuts."
                       : "The player wipes only between DYUV pictures. This scene cuts in.";
        case CdiTransition::cut: break;
    }
    return nullptr;
}

/// Makes the player program module from the built-in player code.
Result<std::vector<u8>> built_in_player() {
    formats::Os9ProgramSpec spec;
    spec.name = "cdi_dcplay";
    spec.code.assign(std::begin(kPlayerCode), std::end(kPlayerCode));
    spec.stack_size = 4096;
    return formats::make_os9_program(spec);
}

}  // namespace

/// Scales with bilinear filtering into the centre of a black screen.
std::vector<u8> fit_cdi_picture(const CdiSourcePicture& picture, u32 width, u32 height) {
    std::vector<u8> out(static_cast<usize>(width) * height * 3, 0);
    if (picture.width == 0 || picture.height == 0 ||
        picture.rgb.size() < static_cast<usize>(picture.width) * picture.height * 3) {
        return out;
    }
    const f64 scale = std::min(static_cast<f64>(width) / picture.width, static_cast<f64>(height) / picture.height);
    const u32 dw = std::max<u32>(1, static_cast<u32>(std::lround(picture.width * scale)));
    const u32 dh = std::max<u32>(1, static_cast<u32>(std::lround(picture.height * scale)));
    const u32 ox = (width - std::min(dw, width)) / 2;
    const u32 oy = (height - std::min(dh, height)) / 2;
    for (u32 y = 0; y < std::min(dh, height); ++y) {
        const f64 sy = std::clamp((y + 0.5) / scale - 0.5, 0.0, static_cast<f64>(picture.height - 1));
        const u32 y0 = static_cast<u32>(sy);
        const u32 y1 = std::min(y0 + 1, picture.height - 1);
        const f64 fy = sy - y0;
        for (u32 x = 0; x < std::min(dw, width); ++x) {
            const f64 sx = std::clamp((x + 0.5) / scale - 0.5, 0.0, static_cast<f64>(picture.width - 1));
            const u32 x0 = static_cast<u32>(sx);
            const u32 x1 = std::min(x0 + 1, picture.width - 1);
            const f64 fx = sx - x0;
            for (u32 c = 0; c < 3; ++c) {
                const auto at = [&](u32 px, u32 py) {
                    return static_cast<f64>(picture.rgb[(static_cast<usize>(py) * picture.width + px) * 3 + c]);
                };
                const f64 top = at(x0, y0) * (1 - fx) + at(x1, y0) * fx;
                const f64 bottom = at(x0, y1) * (1 - fx) + at(x1, y1) * fx;
                out[(static_cast<usize>(oy + y) * width + ox + x) * 3 + c] =
                    static_cast<u8>(std::lround(top * (1 - fy) + bottom * fy));
            }
        }
    }
    return out;
}

/// Writes the header, then one 32-byte entry and the 12-byte hotspots of each scene.
std::vector<u8> make_cdi_scene_table(const CdiProject& project) {
    std::vector<u8> t{'D', 'C', 'P', 'L'};
    put16(t, 1);
    put16(t, static_cast<u32>(project.scenes.size()));
    const s64 first = find_cdi_scene(project, project.first_scene);
    put16(t, first < 0 ? 0U : static_cast<u32>(first));
    t.push_back(project.screen == CdiScreen::pal ? 0 : 1);
    t.push_back(0);
    put32(t, 0);
    for (usize i = 0; i < project.scenes.size(); ++i) {
        const auto& s = project.scenes[i];
        put16(t, static_cast<u32>(i));
        t.push_back(video_coding(s.coding));
        t.push_back(s.overlay.empty() ? kNone8 : video_coding(s.overlay_coding));
        t.push_back(static_cast<u8>(s.transition));
        t.push_back(s.audio.empty() ? kNone8 : s.audio_format.coding());
        put16(t, std::min<u32>(s.transition_ms, 0xFFFF));
        put32(t, s.hold_ms);
        const auto end = resolve(project, i, s.on_end);
        t.push_back(static_cast<u8>(end.kind));
        t.push_back(0);
        put16(t, end.target);
        put16(t, static_cast<u32>(s.hotspots.size()));
        put16(t, 0);
        const auto name = cdi_scene_record_name(i);
        for (usize k = 0; k < 12; ++k) {
            t.push_back(k < name.size() ? static_cast<u8>(name[k]) : u8{0});
        }
        for (const auto& hs : s.hotspots) {
            put16(t, static_cast<u16>(hs.area.x));
            put16(t, static_cast<u16>(hs.area.y));
            put16(t, static_cast<u16>(hs.area.width));
            put16(t, static_cast<u16>(hs.area.height));
            const auto a = resolve(project, i, hs.action);
            t.push_back(static_cast<u8>(a.kind));
            t.push_back(0);
            put16(t, a.target);
        }
    }
    return t;
}

/// Formats the scene number from 1 with three digits.
std::string cdi_scene_record_name(usize scene) {
    char name[16];
    std::snprintf(name, sizeof name, "s%03u.rtf", static_cast<unsigned>((scene + 1) % 1000));
    return name;
}

/// Encodes each scene, plans its record, adds the files and builds the track.
Result<CdiCompiledDisc> compile_cdi_project(const CdiProject& project, CdiAssetSource& assets, fs::BlockSink& sink,
                                            const CdiCompileOptions& options) {
    if (const auto issues = validate_cdi_project(project); !issues.empty()) {
        return fail(ErrorCode::invalid_argument, "The CD-i project has problems: " + issues.front().message);
    }
    CdiCompiledDisc out;
    fs::CdiBuilder builder;
    const u32 w = cdi_screen_width(project.screen);
    const u32 h = cdi_screen_height(project.screen);
    const u32 deadline = std::max<u32>(1, options.picture_deadline_ms * fs::kCdiSectorsPerSecond / 1000);

    for (usize i = 0; i < project.scenes.size(); ++i) {
        const auto& s = project.scenes[i];
        auto src = assets.picture(s.picture);
        if (!src) {
            return fail(src.error().code, "Scene " + s.id + ": " + src.error().message);
        }
        auto pic = encode_picture(fit_cdi_picture(src.value(), w, h), w, h, s.coding, false);
        if (!pic) {
            return fail(pic.error().code, "Scene " + s.id + ": " + pic.error().message);
        }
        EncodedPicture overlay;
        if (!s.overlay.empty()) {
            auto osrc = assets.picture(s.overlay);
            if (!osrc) {
                return fail(osrc.error().code, "Scene " + s.id + ": " + osrc.error().message);
            }
            auto enc = encode_picture(fit_cdi_picture(osrc.value(), w, h), w, h, s.overlay_coding, true);
            if (!enc) {
                return fail(enc.error().code, "Scene " + s.id + ": " + enc.error().message);
            }
            overlay = std::move(enc).value();
        }

        // The record header: what the player needs before the pixels arrive.
        fs::CdiPayload head;
        head.kind = fs::CdiPayloadKind::data;
        head.label = "header";
        auto& hb = head.bytes;
        hb = {'D', 'C', 'S', 'C'};
        put16(hb, 1);
        hb.push_back(video_coding(s.coding));
        hb.push_back(s.overlay.empty() ? kNone8 : video_coding(s.overlay_coding));
        put16(hb, w);
        put16(hb, h);
        put32(hb, static_cast<u32>(pic.value().pixels.size()));
        put32(hb, static_cast<u32>(overlay.pixels.size()));
        hb.insert(hb.end(), pic.value().side_data.begin(), pic.value().side_data.end());
        hb.insert(hb.end(), overlay.side_data.begin(), overlay.side_data.end());

        std::vector<fs::CdiPayload> payloads{head};
        fs::CdiPayload video;
        video.kind = fs::CdiPayloadKind::video;
        video.form2 = true;
        video.coding = video_coding(s.coding);
        video.deadline = deadline;
        video.label = "picture";
        video.bytes = std::move(pic.value().pixels);
        video.trigger = s.overlay.empty();
        payloads.push_back(std::move(video));
        if (!s.overlay.empty()) {
            fs::CdiPayload ov;
            ov.kind = fs::CdiPayloadKind::video;
            ov.form2 = true;
            ov.channel = 1;
            ov.coding = video_coding(s.overlay_coding);
            ov.deadline = deadline;
            ov.label = "overlay";
            ov.bytes = std::move(overlay.pixels);
            ov.trigger = true;
            payloads.push_back(std::move(ov));
        }

        std::vector<fs::CdiAudioStream> audio;
        if (!s.audio.empty()) {
            auto blocks = encode_audio(assets, s);
            if (!blocks) {
                return fail(blocks.error().code, "Scene " + s.id + ": " + blocks.error().message);
            }
            fs::CdiAudioStream a;
            a.coding = s.audio_format.coding();
            a.interleave = s.audio_format.sector_interleave();
            a.first = 1;
            a.sectors = std::move(blocks).value();
            audio.push_back(std::move(a));
        }

        auto plan = fs::plan_cdi_record(audio, payloads);
        if (!plan) {
            return fail(plan.error().code, "Scene " + s.id + ": " + plan.error().message);
        }
        for (const auto& late : plan.value().late) {
            char text[200];
            std::snprintf(text, sizeof text,
                          "The %s needs %.2f s to load, but the limit is %.2f s. Use RL7, a lower audio "
                          "level or mono audio.",
                          late.label.c_str(), static_cast<f64>(late.last_sector + 1) / fs::kCdiSectorsPerSecond,
                          static_cast<f64>(late.deadline) / fs::kCdiSectorsPerSecond);
            out.warnings.push_back({s.id, text});
        }
        if (options.player.empty()) {
            if (auto note = player_transition_note(s)) {
                out.warnings.push_back({s.id, note});
            }
        }
        out.play_seconds += plan.value().seconds();
        auto added = builder.add_realtime_file(std::string("/CDI/") + cdi_scene_record_name(i),
                                               std::move(plan.value().record), 1, options.date);
        if (!added) {
            return added.error();
        }
    }

    auto table = make_cdi_scene_table(project);
    const auto table_size = table.size();
    if (auto r = builder.add_file(std::string("/") + kCdiSceneTablePath, table_size, options.date,
                                  fs::bytes_reader(std::move(table)));
        !r) {
        return r.error();
    }
    std::vector<u8> player = options.player;
    if (player.empty()) {
        auto made = built_in_player();
        if (!made) {
            return made.error();
        }
        player = std::move(made).value();
    } else if (auto info = formats::read_os9_module(player);
               !info || info.value().type != formats::Os9ModuleType::program) {
        return fail(ErrorCode::invalid_argument, "The player program is not an OS-9 program module.");
    }
    const auto player_size = player.size();
    if (auto r = builder.add_file(std::string("/") + kCdiPlayerPath, player_size, options.date,
                                  fs::bytes_reader(std::move(player)), fs::cdi_attr::read_all | fs::cdi_attr::exec_all);
        !r) {
        return r.error();
    }

    fs::CdiBuildOptions bo;
    bo.header.label = project.title;
    bo.header.publisher = project.publisher;
    bo.header.preparer = project.preparer.empty() ? "DeckCast Dub" : project.preparer;
    bo.header.created = options.date;
    bo.header.modified = options.date;
    bo.application = kCdiPlayerPath;
    auto built = builder.build(sink, bo);
    if (!built) {
        return built.error();
    }
    out.build = built.value();
    return out;
}

/// Gives one FILE line and one TRACK line with index 1 at 00:00:00.
std::string cdi_cue_sheet(const std::string& bin_file_name) {
    return "FILE \"" + bin_file_name + "\" BINARY\n  TRACK 01 CDI/2352\n    INDEX 01 00:00:00\n";
}

}  // namespace dc::dub
