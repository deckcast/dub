// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/vcd_cdi.hpp"

#include <deckcast/formats/os9_module.hpp>

#include <iterator>
#include <string>
#include <utility>

namespace dc::dub {

namespace {

/// The machine code of the player, made by player/vcd/build.py.
// NOLINTNEXTLINE(*-avoid-c-arrays): the size comes from the include file.
constexpr u8 kPlayerCode[] = {
#include "vcd_player_code.inc"
};

/// The sizes of the parts of the index.
constexpr usize kHeaderBytes = 16;
constexpr usize kItemBytes = 40;
constexpr usize kListBytes = 24;
constexpr usize kNameBytes = 24;

/// Adds a big-endian 16-bit number.
void put16(std::vector<u8>& out, u16 v) {
    out.push_back(static_cast<u8>(v >> 8));
    out.push_back(static_cast<u8>(v & 0xFF));
}

/// Adds a big-endian 32-bit number.
void put32(std::vector<u8>& out, u32 v) {
    put16(out, static_cast<u16>(v >> 16));
    put16(out, static_cast<u16>(v & 0xFFFF));
}

/// Gives true when a path is 1 to 24 characters of A-Z, 0-9, '_', '.' and '/', with no '/'
/// at the start or the end.
bool good_file(std::string_view file) {
    if (file.empty() || file.size() > kNameBytes || file.front() == '/' || file.back() == '/') {
        return false;
    }
    for (const char c : file) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '/';
        if (!ok) {
            return false;
        }
    }
    return true;
}

/// Gives true when a channel is 0 to 31 or kVcdNoChannel.
bool good_channel(u8 channel) {
    return channel < 32 || channel == kVcdNoChannel;
}

/// Gives true when a link is kVcdNone or less than count.
bool good_link(u16 link, usize count) {
    return link == kVcdNone || link < count;
}

/// Checks one list of a plan. Gives an empty string, or the reason that it is not correct.
std::string check_list(const VcdCdiPlan& plan, const VcdCdiList& list) {
    const usize lists = plan.lists.size();
    const usize items = plan.items.size();
    if (list.kind != VcdCdiListKind::play && list.kind != VcdCdiListKind::selection &&
        list.kind != VcdCdiListKind::end) {
        return "has an unknown kind";
    }
    if (list.refs.size() > 255) {
        return "has more than 255 references";
    }
    for (const u16 link : {list.previous, list.next, list.return_list, list.default_list, list.timeout_list}) {
        if (!good_link(link, lists)) {
            return "links to a list that does not exist";
        }
    }
    if (!good_link(list.background, items)) {
        return "shows an item that does not exist";
    }
    for (const u16 ref : list.refs) {
        const bool ok = list.kind == VcdCdiListKind::play ? ref < items : ref < lists;
        if (!ok) {
            return list.kind == VcdCdiListKind::play ? "plays an item that does not exist"
                                                     : "selects a list that does not exist";
        }
    }
    return {};
}

}  // namespace

/// Gives the bytes of the include file.
std::span<const u8> vcd_player_code() noexcept {
    return kPlayerCode;
}

/// Puts the code into a program module with an empty data area and an 8 KiB stack. The player
/// gets its memory with F$SRqMem.
Result<std::vector<u8>> vcd_player_module() {
    formats::Os9ProgramSpec spec;
    spec.name = std::string(kVcdPlayerModule);
    spec.code.assign(std::begin(kPlayerCode), std::end(kPlayerCode));
    spec.entry = 0;
    spec.data_size = 0;
    spec.stack_size = 8192;
    return formats::make_os9_program(spec);
}

/// Checks the plan, then writes the header, the items, the lists and the references.
Result<std::vector<u8>> vcd_cdi_index(const VcdCdiPlan& plan) {
    if (plan.items.empty()) {
        return fail(ErrorCode::invalid_argument, "The Video CD has no items to play");
    }
    if (plan.items.size() >= kVcdNone || plan.lists.size() >= kVcdNone) {
        return fail(ErrorCode::invalid_argument, "The Video CD has too many items or lists");
    }
    if (!good_link(plan.first_list, plan.lists.size())) {
        return fail(ErrorCode::invalid_argument, "The first list of the Video CD does not exist");
    }
    usize refs = 0;
    for (usize i = 0; i < plan.lists.size(); ++i) {
        const std::string why = check_list(plan, plan.lists[i]);
        if (!why.empty()) {
            return fail(ErrorCode::invalid_argument, "List " + std::to_string(i) + " " + why);
        }
        refs += plan.lists[i].refs.size();
    }
    for (usize i = 0; i < plan.items.size(); ++i) {
        const VcdCdiItem& item = plan.items[i];
        if (!good_file(item.file)) {
            return fail(ErrorCode::invalid_argument,
                        "Item " + std::to_string(i) + " has a bad file name: " + item.file);
        }
        if (!good_channel(item.video_channel) || !good_channel(item.audio_channel)) {
            return fail(ErrorCode::invalid_argument, "Item " + std::to_string(i) + " has a bad channel");
        }
    }
    const usize size = kHeaderBytes + plan.items.size() * kItemBytes + plan.lists.size() * kListBytes + refs * 2;
    if (refs >= kVcdNone || size > kVcdIndexMaxBytes) {
        return fail(ErrorCode::invalid_argument, "The play index of the Video CD is too large for the CD-i player");
    }

    std::vector<u8> out{'D', 'C', 'V', 'C'};
    out.reserve(size);
    put16(out, 1);
    put16(out, static_cast<u16>(plan.items.size()));
    put16(out, static_cast<u16>(plan.lists.size()));
    put16(out, plan.first_list);
    put16(out, static_cast<u16>(refs));
    put16(out, static_cast<u16>(plan.standard));
    for (const VcdCdiItem& item : plan.items) {
        const usize at = out.size();
        out.insert(out.end(), item.file.begin(), item.file.end());
        out.resize(at + kNameBytes, 0);
        put32(out, item.first_sector);
        put32(out, item.sectors);
        out.push_back(item.video_channel);
        out.push_back(item.audio_channel);
        out.push_back(item.still ? 1 : 0);
        out.push_back(0);
        put16(out, item.track);
        put16(out, 0);
    }
    usize first_ref = 0;
    for (const VcdCdiList& list : plan.lists) {
        out.push_back(static_cast<u8>(list.kind));
        out.push_back(static_cast<u8>(list.refs.size()));
        put16(out, list.previous);
        put16(out, list.next);
        put16(out, list.return_list);
        put16(out, list.default_list);
        put16(out, list.timeout_list);
        put16(out, list.wait_seconds);
        put16(out, list.base_number);
        put16(out, list.background);
        put16(out, static_cast<u16>(first_ref));
        put32(out, 0);
        first_ref += list.refs.size();
    }
    for (const VcdCdiList& list : plan.lists) {
        for (const u16 ref : list.refs) {
            put16(out, ref);
        }
    }
    return out;
}

/// Makes the module and the index.
Result<std::vector<VcdCdiFile>> vcd_cdi_folder(const VcdCdiPlan& plan) {
    auto index = vcd_cdi_index(plan);
    if (!index.ok()) {
        return index.error();
    }
    auto module = vcd_player_module();
    if (!module.ok()) {
        return module.error();
    }
    std::vector<VcdCdiFile> files;
    files.push_back({std::string(kVcdPlayerFile), std::move(module.value())});
    files.push_back({std::string(kVcdPlayIndexFile), std::move(index.value())});
    return files;
}

}  // namespace dc::dub
