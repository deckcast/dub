// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
//
// The CD-i part of a new Video CD: the original Dub player program and its play index, in the
// CDI folder. A CD-i player with the Digital Video Cartridge starts the player from the
// application identifier of the disc. The player plays the MPEG files of the disc and follows
// the playback control (PBC) lists that the index gives. The formats are in
// docs/vcd-cdi-player.md.
#pragma once

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The path of the player on the disc, which is also the application identifier of the volume.
inline constexpr std::string_view kVcdPlayerPath = "CDI/CDI_DCVC.APP";

/// The file name of the player in the CDI folder.
inline constexpr std::string_view kVcdPlayerFile = "CDI_DCVC.APP";

/// The name of the OS-9 module of the player.
inline constexpr std::string_view kVcdPlayerModule = "cdi_dcvc";

/// The file name of the play index in the CDI folder.
inline constexpr std::string_view kVcdPlayIndexFile = "VCDPLAY.DAT";

/// The number that means "no list", "no item" or "no channel" in the index.
inline constexpr u16 kVcdNone = 0xFFFF;

/// The number that means "no channel" in an item.
inline constexpr u8 kVcdNoChannel = 0xFF;

/// The maximum size of the index, in bytes. The player reads no more.
inline constexpr usize kVcdIndexMaxBytes = 32768;

/// The video standard of the disc. It sets the size of the MPEG picture on the screen.
enum class VcdStandard : u8 {
    ntsc = 0,  ///< 352 x 240 pictures.
    pal = 1,   ///< 352 x 288 pictures.
};

/// One play item: a part of an MPEG file of the disc that the player can play.
struct VcdCdiItem {
    std::string file;     ///< The path from the root, for example "MPEGAV/AVSEQ01.DAT" (1 to 24 characters).
    u32 first_sector{0};  ///< The first sector to play, from the start of the file.
    u32 sectors{0};       ///< The number of sectors to play. 0: to the end of the file.
    u8 video_channel{1};  ///< The channel of the video sectors (0 to 31, or kVcdNoChannel).
    u8 audio_channel{1};  ///< The channel of the audio sectors (0 to 31, or kVcdNoChannel).
    bool still{false};    ///< True for a still picture (a menu background).
    u16 track{0};         ///< The track number that the player shows. 0: none.
};

/// The kind of a playback control list.
enum class VcdCdiListKind : u8 {
    play = 1,       ///< Plays its items in order.
    selection = 2,  ///< Shows a background item and lets the user choose a number.
    end = 3,        ///< Stops the player.
};

/// One playback control list. The links are list numbers (from 0) or kVcdNone.
struct VcdCdiList {
    VcdCdiListKind kind{VcdCdiListKind::play};
    u16 previous{kVcdNone};      ///< The list for the "previous" key.
    u16 next{kVcdNone};          ///< The list for the "next" key, and after a play list.
    u16 return_list{kVcdNone};   ///< The list for the "return" key.
    u16 default_list{kVcdNone};  ///< The list for the "default" key (selection lists).
    u16 timeout_list{kVcdNone};  ///< The list after the wait time of a selection list.
    u16 wait_seconds{0};  ///< Play list: the wait after the last item. Selection list: the time before the timeout.
                          ///< kVcdNone: no limit.
    u16 base_number{1};   ///< The number of the first selection (selection lists).
    u16 background{kVcdNone};  ///< The item that a selection list shows (selection lists).
    std::vector<u16> refs;     ///< Play list: item numbers. Selection list: the list for each selection. At most 255.
};

/// All that the player needs to play a disc. Without lists (first_list is kVcdNone), the
/// player plays the items that are not stills one after the other.
struct VcdCdiPlan {
    std::vector<VcdCdiItem> items;
    std::vector<VcdCdiList> lists;
    u16 first_list{kVcdNone};
    VcdStandard standard{VcdStandard::ntsc};
};

/// One file of the CDI folder.
struct VcdCdiFile {
    std::string name;      ///< The file name in the CDI folder.
    std::vector<u8> data;  ///< The bytes of the file.
};

/// Gives the 68000 machine code of the player, from player/vcd. The entry point is at offset 0.
[[nodiscard]] std::span<const u8> vcd_player_code() noexcept;

/// Gives the player as an OS-9 program module, for the CDI folder.
[[nodiscard]] Result<std::vector<u8>> vcd_player_module();

/// Gives the bytes of the play index (docs/vcd-cdi-player.md). It fails with invalid_argument
/// when the plan has no items, too many items, lists or references, a bad file name, a bad
/// channel, or a link to a list or item that does not exist.
[[nodiscard]] Result<std::vector<u8>> vcd_cdi_index(const VcdCdiPlan& plan);

/// Gives the files of the CDI folder of a Video CD: the player and the play index. Put the
/// folder on the disc with the application identifier kVcdPlayerPath.
[[nodiscard]] Result<std::vector<VcdCdiFile>> vcd_cdi_folder(const VcdCdiPlan& plan);

}  // namespace dc::dub
