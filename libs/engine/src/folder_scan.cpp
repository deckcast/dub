// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "deckcast/dub/folder_scan.hpp"

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <set>
#include <string_view>
#include <system_error>

namespace dc::dub {

namespace {

/// The bytes of a DVD sector.
constexpr u64 kSector = 2048;

/// Gives a text in ASCII upper case.
std::string upper(std::string text) {
    for (auto& c : text) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return text;
}

/// Gives the extension of a file in lower case, without the dot.
std::string extension(const std::filesystem::path& file) {
    std::string ext = path_to_utf8(file.extension());
    if (!ext.empty()) {
        ext.erase(0, 1);
    }
    for (auto& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return ext;
}

/// Tells if an extension is in a list.
bool is_one_of(const std::string& ext, std::initializer_list<std::string_view> list) {
    return std::find(list.begin(), list.end(), ext) != list.end();
}

/// Tells if a file is audio.
bool is_audio(const std::string& ext) {
    return is_one_of(ext, {"flac", "wav", "mp3", "m4a", "aac", "alac", "ogg", "oga", "opus", "aif", "aiff", "dsf",
                           "dff", "wv", "ape", "wma"});
}

/// Tells if a file is video.
bool is_video(const std::string& ext) {
    return is_one_of(ext,
                     {"mp4", "m4v", "mkv", "mpg", "mpeg", "avi", "mov", "wmv", "m2ts", "mts", "ts", "vob", "webm"});
}

/// Tells if a file goes with audio or a CD image and does not make the folder a data folder: covers, playlists,
/// logs, checksums and the files that systems make.
bool is_side_file(const std::filesystem::path& file, const std::string& ext) {
    const std::string name = path_to_utf8(file.filename());
    if (!name.empty() && name.front() == '.') {
        return true;
    }
    if (upper(name) == "THUMBS.DB" || upper(name) == "DESKTOP.INI") {
        return true;
    }
    return is_one_of(ext, {"jpg",  "jpeg", "png", "gif", "bmp", "webp",    "txt", "nfo", "log", "m3u",
                           "m3u8", "pls",  "md5", "sfv", "ffp", "accurip", "pdf", "cdt", "sub", "cdg"});
}

/// Gives the names of the entries of a folder, in upper case, with their paths.
std::map<std::string, std::filesystem::path> entries_of(const std::filesystem::path& folder) {
    std::map<std::string, std::filesystem::path> out;
    std::error_code error;
    for (const auto& e : std::filesystem::directory_iterator(folder, error)) {
        out.emplace(upper(path_to_utf8(e.path().filename())), e.path());
    }
    return out;
}

/// Reads a 32-bit big-endian value.
u32 get32(const std::array<u8, 0x100>& b, usize at) {
    return (u32{b[at]} << 24U) | (u32{b[at + 1]} << 16U) | (u32{b[at + 2]} << 8U) | u32{b[at + 3]};
}

/// Gives the size of a file, or 0 when it is not there.
u64 size_of(const std::map<std::string, std::filesystem::path>& files, const std::string& name) {
    const auto found = files.find(name);
    if (found == files.end()) {
        return 0;
    }
    std::error_code error;
    const auto size = std::filesystem::file_size(found->second, error);
    return error ? 0 : size;
}

/// Gives the sector count of a size as text.
std::string sectors(u64 bytes) {
    return std::to_string(bytes / kSector) + " sectors";
}

/// Checks one IFO file of a VIDEO_TS folder: its id, its size, its BUP, its menu VOB and, for a title set, its
/// title VOBs. stem is "VIDEO_TS" or "VTS_nn".
VideoTsCheck check_ifo(const std::map<std::string, std::filesystem::path>& files, const std::string& stem,
                       bool manager) {
    VideoTsCheck check;
    check.name = stem + (manager ? ".IFO" : "_0.IFO");
    const auto& ifo = files.at(check.name);
    std::array<u8, 0x100> b{};
    std::ifstream in(ifo, std::ios::binary);
    in.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(b.size()));
    if (in.gcount() != static_cast<std::streamsize>(b.size())) {
        check.problem = "The IFO file is too short";
        return check;
    }
    const std::string_view id(reinterpret_cast<const char*>(b.data()), 12);
    if (id != (manager ? "DVDVIDEO-VMG" : "DVDVIDEO-VTS")) {
        check.problem = "The IFO file has no DVD-Video identifier";
        return check;
    }
    const u64 last = get32(b, 0x0C);
    const u64 ifo_sectors = u64{get32(b, 0x1C)} + 1;
    const u64 menu_start = get32(b, 0xC0);
    const u64 title_start = manager ? 0 : get32(b, 0xC4);
    const u64 ifo_bytes = size_of(files, check.name);
    const std::string bup = stem + (manager ? ".BUP" : "_0.BUP");
    if (ifo_bytes != ifo_sectors * kSector) {
        check.problem =
            "The IFO file has " + sectors(ifo_bytes) + ", and its table gives " + sectors(ifo_sectors * kSector);
        return check;
    }
    if (size_of(files, bup) != ifo_bytes) {
        check.problem = bup + " is not there or does not have the size of the IFO file";
        return check;
    }
    if (last + 1 < 2 * ifo_sectors || (menu_start != 0 && menu_start < ifo_sectors) ||
        (title_start != 0 && title_start < std::max(ifo_sectors, menu_start))) {
        check.problem = "The sector values of the IFO table are not in order";
        return check;
    }
    const u64 end_of_vobs = last + 1 - ifo_sectors;  // The BUP file is at the end of the set.
    const std::string menu = stem + (manager ? ".VOB" : "_0.VOB");
    const u64 menu_bytes = size_of(files, menu);
    if (menu_start != 0) {
        const u64 menu_end = manager || title_start == 0 ? end_of_vobs : title_start;
        if (menu_bytes != (menu_end - menu_start) * kSector) {
            check.problem = menu + " has " + sectors(menu_bytes) + ", and the IFO table gives " +
                            sectors((menu_end - menu_start) * kSector);
            return check;
        }
    } else if (menu_bytes != 0) {
        check.problem = "The IFO table has no menu, but " + menu + " has data";
        return check;
    }
    if (!manager) {
        u64 title_bytes = 0;
        for (int part = 1; part <= 9; ++part) {
            title_bytes += size_of(files, stem + "_" + std::to_string(part) + ".VOB");
        }
        const u64 expected = title_start == 0 ? 0 : (end_of_vobs - title_start) * kSector;
        if (title_bytes != expected) {
            check.problem =
                "The title VOB files have " + sectors(title_bytes) + ", and the IFO table gives " + sectors(expected);
            return check;
        }
    }
    return check;
}

/// Tells if a folder has an AOB file.
bool has_aob(const std::filesystem::path& audio_ts) {
    for (const auto& [name, path] : entries_of(audio_ts)) {
        if (name.size() > 4 && name.substr(name.size() - 4) == ".AOB") {
            return true;
        }
    }
    return false;
}

/// Gives a disc label of d-characters: upper case letters, digits and '_'.
std::string disc_label(const std::string& name) {
    std::string label = upper(name);
    for (auto& c : label) {
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
            c = '_';
        }
    }
    return label;
}

}  // namespace

/// Gives the name of a kind.
const char* folder_kind_name(FolderKind kind) noexcept {
    switch (kind) {
        case FolderKind::empty: return "Empty folder";
        case FolderKind::dvd_video: return "DVD-Video";
        case FolderKind::dvd_audio: return "DVD-Audio";
        case FolderKind::bluray: return "Blu-ray";
        case FolderKind::cd_image: return "CD image";
        case FolderKind::audio: return "Audio";
        case FolderKind::video: return "Video";
        case FolderKind::data: return "Data";
    }
    return "Data";
}

/// Gives the label of an offer.
const char* folder_offer_label(FolderOffer offer) noexcept {
    switch (offer) {
        case FolderOffer::burn: return "Burn as it is";
        case FolderOffer::image: return "Make an image";
        case FolderOffer::data_project: return "Open as a data disc";
        case FolderOffer::open_cue: return "Open the CUE sheet";
        case FolderOffer::usb: return "Write to a USB drive";
    }
    return "";
}

/// Tells if no check found a problem.
bool FolderScan::video_ts_ok() const noexcept {
    return std::all_of(video_ts.begin(), video_ts.end(), [](const VideoTsCheck& c) { return c.problem.empty(); });
}

/// Checks the video manager, then each title set that the folder has.
Result<std::vector<VideoTsCheck>> check_video_ts(const std::filesystem::path& video_ts) {
    const auto files = entries_of(video_ts);
    if (files.find("VIDEO_TS.IFO") == files.end()) {
        return fail(ErrorCode::not_found, "The VIDEO_TS folder has no VIDEO_TS.IFO");
    }
    std::vector<VideoTsCheck> checks;
    checks.push_back(check_ifo(files, "VIDEO_TS", true));
    usize sets = 0;
    for (const auto& [name, path] : files) {
        if (name.size() == 12 && name.rfind("VTS_", 0) == 0 && name.substr(6) == "_0.IFO") {
            checks.push_back(check_ifo(files, name.substr(0, 6), false));
            ++sets;
        }
    }
    // The video manager gives the number of title sets at 3Eh.
    std::array<u8, 0x100> b{};
    std::ifstream in(files.at("VIDEO_TS.IFO"), std::ios::binary);
    in.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(b.size()));
    const usize declared = (usize{b[0x3E]} << 8U) | b[0x3F];
    if (checks.front().problem.empty() && declared != sets) {
        checks.front().problem = "VIDEO_TS.IFO gives " + std::to_string(declared) + " title sets, and the folder has " +
                                 std::to_string(sets);
    }
    return checks;
}

/// Walks the folder, counts the files by type, then finds the disc structures at the top.
Result<FolderScan> scan_folder(const std::filesystem::path& folder) {
    std::error_code error;
    if (!std::filesystem::is_directory(folder, error)) {
        return fail(ErrorCode::not_found, "Cannot find the folder " + path_to_utf8(folder));
    }
    FolderScan scan;
    scan.folder = folder;
    const std::string own = upper(path_to_utf8(folder.filename()));
    if (own == "VIDEO_TS" || own == "AUDIO_TS" || own == "BDMV") {
        scan.folder = folder.parent_path();
        scan.notes.push_back("Dub uses the folder above " + own + ", because a disc has " + own + " in its root");
    }
    usize data_files = 0;
    for (auto it = std::filesystem::recursive_directory_iterator(
             scan.folder, std::filesystem::directory_options::skip_permission_denied, error);
         !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
        if (!it->is_regular_file(error)) {
            continue;
        }
        ++scan.files;
        scan.bytes += it->file_size(error);
        const std::string ext = extension(it->path());
        if (ext == "cue") {
            scan.cue_sheets.push_back(it->path());
        } else if (is_audio(ext)) {
            ++scan.audio_files;
        } else if (is_video(ext)) {
            ++scan.video_files;
        } else if (!is_side_file(it->path(), ext) && ext != "bin" && ext != "img") {
            ++data_files;
        }
    }
    if (error) {
        return fail(ErrorCode::io, "Cannot read the folder " + path_to_utf8(scan.folder) + ": " + error.message());
    }
    std::sort(scan.cue_sheets.begin(), scan.cue_sheets.end());

    const auto top = entries_of(scan.folder);
    const auto has = [&top](const char* name) {
        const auto found = top.find(name);
        std::error_code e;
        return found != top.end() && std::filesystem::is_directory(found->second, e);
    };
    using O = FolderOffer;
    if (scan.files == 0) {
        scan.kind = FolderKind::empty;
    } else if (has("BDMV") && has("CERTIFICATE")) {
        scan.kind = FolderKind::bluray;
        scan.offers = {O::burn, O::image, O::data_project};
        scan.notes.push_back("Dub writes a Blu-ray folder as UDF 2.50, to a BD");
    } else if (has("VIDEO_TS")) {
        scan.kind = FolderKind::dvd_video;
        auto checks = check_video_ts(top.at("VIDEO_TS"));
        if (!checks.ok()) {
            scan.notes.push_back(checks.error().message);
            scan.offers = {O::data_project, O::image};
        } else {
            scan.video_ts = std::move(checks).value();
            if (scan.video_ts_ok()) {
                scan.offers = {O::burn, O::image, O::data_project};
                scan.notes.push_back("The IFO tables and the VOB files agree (" + std::to_string(scan.video_ts.size()) +
                                     " IFO files)");
            } else {
                scan.offers = {O::image, O::data_project};
                scan.notes.push_back("The IFO tables and the VOB files do not agree: a player may not play the disc");
            }
        }
        scan.notes.push_back(
            "Dub writes a DVD-Video folder as UDF 1.02 with ISO 9660, as players need. A DVD-Video "
            "project comes in milestone 7");
    } else if (has("AUDIO_TS") && has_aob(top.at("AUDIO_TS"))) {
        scan.kind = FolderKind::dvd_audio;
        scan.offers = {O::burn, O::image, O::data_project};
        scan.notes.push_back("Dub writes a DVD-Audio folder as UDF 1.02 with ISO 9660");
    } else if (!scan.cue_sheets.empty() && scan.video_files == 0 && data_files == 0) {
        scan.kind = FolderKind::cd_image;
        scan.offers = {O::open_cue, O::data_project};
    } else if (scan.audio_files > 0 && scan.video_files == 0 && data_files == 0) {
        scan.kind = FolderKind::audio;
        scan.offers = {O::data_project, O::image};
        scan.notes.push_back(
            "An Audio CD project comes in milestone 6. Until then, Dub makes a data disc of the files");
    } else if (scan.video_files > 0) {
        scan.kind = FolderKind::video;
        scan.offers = {O::data_project, O::image, O::usb};
        scan.notes.push_back(
            "A DVD-Video project comes in milestone 7. Until then, Dub makes a data disc of the files");
    } else {
        scan.kind = FolderKind::data;
        scan.offers = {O::data_project, O::burn, O::image, O::usb};
    }
    return scan;
}

/// Uses the file systems that players of the kind read.
DataBuildSettings folder_build_settings(const FolderScan& scan) {
    DataBuildSettings s;
    s.sources = {scan.folder};
    std::string label = path_to_utf8(scan.folder.filename());
    switch (scan.kind) {
        case FolderKind::dvd_video:
        case FolderKind::dvd_audio:
            s.systems = FileSystems::iso9660_udf;
            s.udf = fs::UdfRevision::r1_02;
            label = disc_label(label);
            break;
        case FolderKind::bluray:
            s.systems = FileSystems::udf;
            s.udf = fs::UdfRevision::r2_50;
            label = disc_label(label);
            break;
        default:
            s.systems = FileSystems::iso9660_joliet_udf;
            s.udf = fs::UdfRevision::r1_02;
            break;
    }
    s.label = label.substr(0, std::min<usize>(label.size(), 32));
    return s;
}

}  // namespace dc::dub
