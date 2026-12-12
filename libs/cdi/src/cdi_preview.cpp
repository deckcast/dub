// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dub/cdi_compile.hpp>
#include <deckcast/dub/cdi_preview.hpp>

#include <deckcast/formats/cdi_audio.hpp>
#include <deckcast/formats/cdi_image.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace dc::dub {
namespace {

/// Reads a big-endian 16-bit value.
u16 be16(std::span<const u8> b, usize at) {
    return static_cast<u16>((b[at] << 8) | b[at + 1]);
}

/// Reads a big-endian 32-bit value.
u32 be32(std::span<const u8> b, usize at) {
    return (static_cast<u32>(be16(b, at)) << 16) | be16(b, at + 2);
}

/// Gives the CLUT coding of a video coding byte, or false for DYUV and unknown values.
bool clut_coding(u8 video, formats::CdiClutCoding& out) {
    if (video == 1) {
        out = formats::CdiClutCoding::clut7;
        return true;
    }
    if (video == 4) {
        out = formats::CdiClutCoding::rl7;
        return true;
    }
    return false;
}

/// Decodes a picture from its pixel bytes and its side data to RGB. For a CLUT picture it also
/// gives the indexes, so that the caller can find the transparent pixels.
Result<std::vector<u8>> decode_picture(u8 coding, std::span<const u8> pixels, std::span<const u8> side, u32 w, u32 h,
                                       std::vector<u8>* indexes) {
    if (coding == 5) {
        if (side.size() < static_cast<usize>(h) * 3 || pixels.size() < static_cast<usize>(w) * h) {
            return fail(ErrorCode::parse, "The DYUV picture of the record is too short.");
        }
        formats::CdiDyuvImage img;
        img.width = w;
        img.height = h;
        img.pixels.assign(pixels.begin(), pixels.begin() + static_cast<std::ptrdiff_t>(w) * h);
        for (u32 y = 0; y < h; ++y) {
            img.starts.push_back({side[y * 3], side[y * 3 + 1], side[y * 3 + 2]});
        }
        return formats::decode_dyuv(img);
    }
    formats::CdiClutCoding c{};
    if (!clut_coding(coding, c) || side.size() < 128 * 3) {
        return fail(ErrorCode::parse, "The picture coding of the record is not known.");
    }
    auto idx = formats::decode_clut(pixels, w, h, c);
    if (!idx) {
        return idx.error();
    }
    std::vector<u8> rgb(static_cast<usize>(w) * h * 3);
    for (usize i = 0; i < idx.value().size(); ++i) {
        const usize k = static_cast<usize>(idx.value()[i] & 0x7F) * 3;
        rgb[i * 3] = side[k];
        rgb[i * 3 + 1] = side[k + 1];
        rgb[i * 3 + 2] = side[k + 2];
    }
    if (indexes != nullptr) {
        *indexes = std::move(idx).value();
    }
    return rgb;
}

/// Gives the side data size of a coding: 3 per line for DYUV, 384 for a colour table.
usize side_size(u8 coding, u32 height) {
    return coding == 5 ? static_cast<usize>(height) * 3 : 128 * 3;
}

/// Copies a block-averaged (mosaic) copy of a picture into out.
void mosaic(std::span<const u8> in, u32 w, u32 h, u32 block, std::span<u8> out) {
    block = std::max<u32>(1, block);
    for (u32 by = 0; by < h; by += block) {
        for (u32 bx = 0; bx < w; bx += block) {
            const u32 ey = std::min(h, by + block);
            const u32 ex = std::min(w, bx + block);
            std::array<u32, 3> sum{};
            for (u32 y = by; y < ey; ++y) {
                for (u32 x = bx; x < ex; ++x) {
                    for (u32 c = 0; c < 3; ++c) {
                        sum[c] += in[(static_cast<usize>(y) * w + x) * 3 + c];
                    }
                }
            }
            const u32 n = (ey - by) * (ex - bx);
            for (u32 y = by; y < ey; ++y) {
                for (u32 x = bx; x < ex; ++x) {
                    for (u32 c = 0; c < 3; ++c) {
                        out[(static_cast<usize>(y) * w + x) * 3 + c] = static_cast<u8>(sum[c] / n);
                    }
                }
            }
        }
    }
}

}  // namespace

/// Checks the header, then reads each scene entry and its hotspots.
Result<CdiSceneTable> parse_cdi_scene_table(std::span<const u8> b) {
    if (b.size() < 16 || b[0] != 'D' || b[1] != 'C' || b[2] != 'P' || b[3] != 'L') {
        return fail(ErrorCode::parse, "The scene table has no DCPL header.");
    }
    if (be16(b, 4) != 1) {
        return fail(ErrorCode::unsupported, "The scene table version is not known.");
    }
    CdiSceneTable t;
    const u16 count = be16(b, 6);
    t.first = be16(b, 8);
    t.ntsc = b[10] == 1;
    usize at = 16;
    for (u16 i = 0; i < count; ++i) {
        if (at + 32 > b.size()) {
            return fail(ErrorCode::parse, "The scene table is too short.");
        }
        CdiTableScene s;
        s.coding = b[at + 2];
        s.overlay_coding = b[at + 3];
        s.transition = b[at + 4];
        s.audio_coding = b[at + 5];
        s.transition_ms = be16(b, at + 6);
        s.hold_ms = be32(b, at + 8);
        s.end_action = b[at + 12];
        s.end_target = be16(b, at + 14);
        const u16 hotspots = be16(b, at + 16);
        for (usize k = 0; k < 12 && b[at + 20 + k] != 0; ++k) {
            s.record.push_back(static_cast<char>(b[at + 20 + k]));
        }
        at += 32;
        if (at + static_cast<usize>(hotspots) * 12 > b.size()) {
            return fail(ErrorCode::parse, "The scene table is too short.");
        }
        for (u16 k = 0; k < hotspots; ++k, at += 12) {
            CdiTableHotspot h;
            h.x = static_cast<s16>(be16(b, at));
            h.y = static_cast<s16>(be16(b, at + 2));
            h.width = static_cast<s16>(be16(b, at + 4));
            h.height = static_cast<s16>(be16(b, at + 6));
            h.action = b[at + 8];
            h.target = be16(b, at + 10);
            s.hotspots.push_back(h);
        }
        t.scenes.push_back(std::move(s));
    }
    const auto bad = [&](u8 action, u16 target) { return action == 1 && target >= t.scenes.size(); };
    if (t.scenes.empty() || t.first >= t.scenes.size()) {
        return fail(ErrorCode::parse, "The scene table has no first scene.");
    }
    for (const auto& s : t.scenes) {
        if (bad(s.end_action, s.end_target) ||
            std::any_of(s.hotspots.begin(), s.hotspots.end(), [&](const auto& h) { return bad(h.action, h.target); })) {
            return fail(ErrorCode::parse, "The scene table has an action to a scene that does not exist.");
        }
    }
    return t;
}

/// Opens the volume, reads the scene table and loads the first scene.
Result<std::unique_ptr<CdiPreview>> CdiPreview::open(fs::BlockSource& source) {
    auto v = fs::open_cdi(source);
    if (!v) {
        return v.error();
    }
    std::unique_ptr<CdiPreview> p(new CdiPreview(std::move(v).value()));
    auto entry = p->volume_.find(std::string("/") + kCdiSceneTablePath);
    if (!entry) {
        return fail(ErrorCode::not_found, "The disc has no Dub scene table.");
    }
    auto bytes = p->volume_.read(entry.value());
    if (!bytes) {
        return bytes.error();
    }
    auto table = parse_cdi_scene_table(bytes.value());
    if (!table) {
        return table.error();
    }
    p->table_ = std::move(table).value();
    p->height_ = p->table_.ntsc ? 240 : 280;
    p->previous_.assign(static_cast<usize>(p->width_) * p->height_ * 3, 0);
    if (auto r = p->load(p->table_.first); !r) {
        return r.error();
    }
    return p;
}

/// Reads the sectors of the record: the header, the video of channels 0 and 1, and the audio.
Result<void> CdiPreview::load(usize scene) {
    const auto& s = table_.scenes[scene];
    auto entry = volume_.find("/CDI/" + s.record);
    if (!entry) {
        return fail(ErrorCode::not_found, "The record " + s.record + " is not on the disc.");
    }
    auto sectors = volume_.read_sectors(entry.value());
    if (!sectors) {
        return sectors.error();
    }
    std::vector<u8> head;
    std::vector<u8> pixels;
    std::vector<u8> overlay;
    std::vector<std::vector<u8>> blocks;
    u8 audio_coding = 0;
    for (const auto& sec : sectors.value()) {
        const u8 m = sec.sub.submode;
        if ((m & fs::cdi_submode::data) != 0) {
            head.insert(head.end(), sec.data.begin(), sec.data.end());
        } else if ((m & fs::cdi_submode::video) != 0) {
            auto& dst = sec.sub.channel == 1 ? overlay : pixels;
            dst.insert(dst.end(), sec.data.begin(), sec.data.end());
        } else if ((m & fs::cdi_submode::audio) != 0) {
            blocks.push_back(sec.data);
            audio_coding = sec.sub.coding;
        }
    }
    if (head.size() < 20 || head[0] != 'D' || head[1] != 'C' || head[2] != 'S' || head[3] != 'C') {
        return fail(ErrorCode::parse, "The record " + s.record + " has no DCSC header.");
    }
    const u8 coding = head[6];
    const u8 ov_coding = head[7];
    const u32 w = be16(head, 8);
    const u32 h = be16(head, 10);
    const u32 pic_bytes = be32(head, 12);
    const u32 ov_bytes = be32(head, 16);
    if (w != width_ || h != height_ || pixels.size() < pic_bytes || overlay.size() < ov_bytes) {
        return fail(ErrorCode::parse, "The record " + s.record + " does not match the screen.");
    }
    const usize side = side_size(coding, h);
    const usize ov_side = ov_coding == 0xFF ? 0 : side_size(ov_coding, h);
    if (head.size() < 20 + side + ov_side) {
        return fail(ErrorCode::parse, "The record header of " + s.record + " is too short.");
    }
    pixels.resize(pic_bytes);
    auto pic = decode_picture(coding, pixels, std::span<const u8>(head).subspan(20, side), w, h, nullptr);
    if (!pic) {
        return pic.error();
    }
    picture_ = std::move(pic).value();
    if (ov_coding != 0xFF) {
        overlay.resize(ov_bytes);
        std::vector<u8> idx;
        auto ov = decode_picture(ov_coding, overlay, std::span<const u8>(head).subspan(20 + side, ov_side), w, h, &idx);
        if (!ov) {
            return ov.error();
        }
        for (usize i = 0; i < idx.size(); ++i) {
            if ((idx[i] & 0x7F) != 0) {  // Colour 0 is transparent.
                std::copy_n(ov.value().begin() + static_cast<std::ptrdiff_t>(i * 3), 3,
                            picture_.begin() + static_cast<std::ptrdiff_t>(i * 3));
            }
        }
    }
    audio_.clear();
    audio_rate_ = 0;
    if (!blocks.empty()) {
        auto f = formats::cdi_audio_format(audio_coding);
        if (!f) {
            return f.error();
        }
        formats::CdiAdpcmDecoder dec(f.value());
        audio_channels_ = f.value().stereo ? 2 : 1;
        audio_rate_ = f.value().sample_rate();
        std::vector<s16> one(static_cast<usize>(f.value().samples_per_sector()) * audio_channels_);
        for (const auto& b : blocks) {
            if (b.size() < formats::kCdiAudioBlock) {
                return fail(ErrorCode::parse, "An audio sector of " + s.record + " is too short.");
            }
            dec.decode(std::span<const u8, formats::kCdiAudioBlock>(b.data(), formats::kCdiAudioBlock), one);
            audio_.insert(audio_.end(), one.begin(), one.end());
        }
    }
    scene_ = scene;
    time_ = 0;
    return {};
}

/// Keeps the current picture for the transition and loads the new scene.
Result<void> CdiPreview::go_to(usize scene) {
    if (scene >= table_.scenes.size()) {
        return fail(ErrorCode::invalid_argument, "The scene does not exist.");
    }
    previous_ = frame();
    return load(scene);
}

/// Does a go-to or a quit; other values do nothing.
Result<void> CdiPreview::act(u8 action, u16 target) {
    if (action == 1) {
        return go_to(target);
    }
    if (action == 4) {
        finished_ = true;
    }
    return {};
}

/// Adds the time, then ends the scene at its hold time, or at the end of its audio.
Result<void> CdiPreview::advance(f64 seconds) {
    if (finished_) {
        return {};
    }
    time_ += std::max(0.0, seconds);
    const auto& s = table_.scenes[scene_];
    f64 length = 0;
    if (s.hold_ms != 0) {
        length = s.hold_ms / 1000.0;
    } else if (audio_rate_ != 0) {
        length = static_cast<f64>(audio_.size()) / audio_channels_ / audio_rate_;
    }
    if (length > 0 && time_ >= length) {
        if (s.end_action == 0) {
            time_ = length;
            return {};
        }
        return act(s.end_action, s.end_target);
    }
    return {};
}

/// Tests the hotspots from the last to the first, as the last one is on top.
Result<bool> CdiPreview::click(s32 x, s32 y) {
    if (finished_) {
        return false;
    }
    const auto& hs = table_.scenes[scene_].hotspots;
    for (auto it = hs.rbegin(); it != hs.rend(); ++it) {
        if (x >= it->x && y >= it->y && x < it->x + it->width && y < it->y + it->height) {
            const u8 action = it->action;
            const u16 target = it->target;
            if (auto r = act(action, target); !r) {
                return r.error();
            }
            return true;
        }
    }
    return false;
}

/// Mixes the previous picture and the scene picture while the transition runs.
const std::vector<u8>& CdiPreview::frame() {
    const auto& s = table_.scenes[scene_];
    frame_.resize(picture_.size());
    const f64 length = s.transition_ms / 1000.0;
    const f64 progress = s.transition == 0 || length <= 0 ? 1.0 : std::clamp(time_ / length, 0.0, 1.0);
    if (previous_.size() != picture_.size()) {
        previous_.assign(picture_.size(), 0);
    }
    cdi_transition_frame(s.transition, progress, previous_, picture_, width_, height_, frame_);
    return frame_;
}

/// Gives each pixel from one picture, the other, or a mix, by the kind of transition.
void cdi_transition_frame(u8 transition, f64 progress, std::span<const u8> from, std::span<const u8> to, u32 width,
                          u32 height, std::span<u8> out) {
    const usize n = static_cast<usize>(width) * height * 3;
    if (from.size() < n || to.size() < n || out.size() < n) {
        return;
    }
    progress = std::clamp(progress, 0.0, 1.0);
    if (progress >= 1.0 || transition == 0) {
        std::copy_n(to.begin(), n, out.begin());
        return;
    }
    if (transition == 1) {  // Dissolve.
        // Integer weights in 1/256 steps, rounded to the nearest value.
        const auto a = static_cast<u32>(std::lround(progress * 256));
        for (usize i = 0; i < n; ++i) {
            out[i] = static_cast<u8>((from[i] * (256 - a) + to[i] * a + 128) >> 8);
        }
        return;
    }
    if (transition == 6) {  // Mosaic: the old picture breaks up, then the new one comes together.
        const bool first = progress < 0.5;
        const f64 d = first ? progress * 2 : (1 - progress) * 2;
        mosaic(first ? from : to, width, height, 1 + static_cast<u32>(d * 31), out);
        return;
    }
    const u32 edge_x = static_cast<u32>(std::lround(width * progress));
    const u32 edge_y = static_cast<u32>(std::lround(height * progress));
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            bool next = false;
            switch (transition) {
                case 2:  // Wipe left: the new picture comes in from the right edge.
                    next = x >= width - edge_x;
                    break;
                case 3:  // Wipe right: from the left edge.
                    next = x < edge_x;
                    break;
                case 4:  // Wipe up: from the bottom edge.
                    next = y >= height - edge_y;
                    break;
                case 5:  // Wipe down: from the top edge.
                    next = y < edge_y;
                    break;
                default: next = true; break;
            }
            const usize at = (static_cast<usize>(y) * width + x) * 3;
            const auto& src = next ? to : from;
            out[at] = src[at];
            out[at + 1] = src[at + 1];
            out[at + 2] = src[at + 2];
        }
    }
}

}  // namespace dc::dub
