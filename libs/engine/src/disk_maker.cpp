// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/disk_maker.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/fs/adfs.hpp>
#include <deckcast/fs/amiga.hpp>
#include <deckcast/fs/apple2.hpp>
#include <deckcast/fs/cpm.hpp>
#include <deckcast/fs/d64.hpp>
#include <deckcast/fs/volume_header.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <fstream>
#include <system_error>

namespace dc::dub {
namespace {

/// Compares two texts without case.
bool same_text(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               /// Compares one pair of characters as capitals.
               return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
           });
}

/// Gives a text in capitals.
std::string upper(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](char c) {
        /// Makes one character a capital.
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    return out;
}

/// Splits the last name of a path into the name and its extension (with the dot, in lower case). A name that starts
/// with the dot has no extension.
std::pair<std::string, std::string> split_extension(std::string_view path) {
    const auto slash = path.rfind('/');
    const auto dot = path.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || (slash != std::string_view::npos && dot <= slash + 1)) {
        return {std::string(path), {}};
    }
    std::string ext(path.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) {
        /// Makes one character small.
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return {std::string(path.substr(0, dot)), ext};
}

/// Reads all bytes of a file, or fails with io.
Result<std::vector<u8>> read_bytes(const std::filesystem::path& file) {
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

/// Adds a file or folder of the computer to the list, with the path in the image under a folder of the image.
Result<void> gather_one(const std::filesystem::path& source, const std::string& folder, bool folders, bool top,
                        std::vector<DiskMakerFile>& out) {
    std::error_code ec;
    const std::string name = path_to_utf8(source.filename());
    const std::string path = folder.empty() ? name : folder + "/" + name;
    if (std::filesystem::is_directory(source, ec)) {
        if (!folders && !top) {
            return fail(ErrorCode::invalid_argument,
                        "The disk has no folders, and " + path_to_utf8(source) + " is a folder in a folder");
        }
        std::string inner = folder;
        if (folders) {
            out.push_back({path, true, {}});
            inner = path;
        }
        std::vector<std::filesystem::path> children;
        for (const auto& item : std::filesystem::directory_iterator(source, ec)) {
            children.push_back(item.path());
        }
        if (ec) {
            return fail(ErrorCode::io, "Cannot read the folder " + path_to_utf8(source));
        }
        std::sort(children.begin(), children.end());
        for (const auto& child : children) {
            if (auto r = gather_one(child, inner, folders, false, out); !r.ok()) {
                return r;
            }
        }
        return {};
    }
    if (!std::filesystem::is_regular_file(source, ec)) {
        return fail(ErrorCode::not_found, path_to_utf8(source) + " is not a file or a folder");
    }
    auto data = read_bytes(source);
    if (!data.ok()) {
        return data.error();
    }
    out.push_back({path, false, std::move(data).value()});
    return {};
}

/// Gives the centiseconds from 1 January 1900 to a date (the RISC OS time stamp).
u64 riscos_centiseconds(const fs::DateTime& date) {
    using namespace std::chrono;
    const sys_days day{year{date.year} / month{static_cast<unsigned>(date.month)} /
                       std::chrono::day{static_cast<unsigned>(date.day)}};
    const sys_days start{year{1900} / January / 1};
    const auto seconds = (day - start).count() * 86400LL + date.hour * 3600LL + date.minute * 60LL + date.second;
    return seconds < 0 ? 0 : static_cast<u64>(seconds) * 100;
}

/// Makes Amiga ADF images with the OFS or FFS file system.
class AmigaMaker final : public DiskMaker {
public:
    /// Gives "amiga".
    std::string_view system() const noexcept override { return "amiga"; }
    /// Gives the name of the computer.
    std::string_view title() const noexcept override { return "Commodore Amiga"; }
    /// Gives the double and high density formats with FFS and OFS.
    std::span<const DiskMakerFormat> formats() const noexcept override { return kFormats; }
    /// Amiga disks have folders.
    bool folders() const noexcept override { return true; }
    /// Tells the rules of the names.
    std::string_view file_notes() const noexcept override {
        return "Names have at most 30 characters, without : and /. The label is the volume name (Empty).";
    }

protected:
    /// Converts the files and calls make_adf_image.
    Result<std::vector<u8>> make_format(const DiskMakerFormat& format, const DiskMakeRequest& request) const override {
        fs::AdfOptions options;
        options.label = request.label.empty() ? "Empty" : request.label;
        options.ffs = format.name.ends_with("ffs");
        options.high_density = format.name.starts_with("1760k");
        options.date = request.date;
        std::vector<fs::AmigaNewFile> files;
        for (const auto& f : request.files) {
            files.push_back({f.path, f.folder, f.data, {}});
        }
        return fs::make_adf_image(options, files);
    }

private:
    static constexpr std::array<DiskMakerFormat, 4> kFormats{{
        {"880k-ffs", "880 KB double density, Fast File System", ".adf"},
        {"880k-ofs", "880 KB double density, Old File System", ".adf"},
        {"1760k-ffs", "1.76 MB high density, Fast File System", ".adf"},
        {"1760k-ofs", "1.76 MB high density, Old File System", ".adf"},
    }};
};

/// Makes Acorn ADFS images (BBC Micro, Master and Archimedes).
class AcornMaker final : public DiskMaker {
public:
    /// Gives "acorn".
    std::string_view system() const noexcept override { return "acorn"; }
    /// Gives the name of the computers.
    std::string_view title() const noexcept override { return "Acorn (ADFS)"; }
    /// Gives the ADFS formats S, M, L, D and E.
    std::span<const DiskMakerFormat> formats() const noexcept override { return kFormats; }
    /// ADFS disks have folders.
    bool folders() const noexcept override { return true; }
    /// Tells the rules of the names and the RISC OS file type suffix.
    std::string_view file_notes() const noexcept override {
        return "Names have at most 10 characters. A name that ends with ,xxx (for example Game,ff8) gives the RISC OS "
               "file type xxx; other files are data (FFD).";
    }

protected:
    /// Converts the files (with the ,xxx type suffix) and calls make_adfs_image.
    Result<std::vector<u8>> make_format(const DiskMakerFormat& format, const DiskMakeRequest& request) const override {
        static constexpr std::array<fs::AdfsFormat, 5> kKinds{fs::AdfsFormat::s, fs::AdfsFormat::m, fs::AdfsFormat::l,
                                                              fs::AdfsFormat::d, fs::AdfsFormat::e};
        const auto index = static_cast<usize>(&format - kFormats.data());
        const u64 stamp = riscos_centiseconds(request.date);
        std::vector<fs::AdfsNewFile> files;
        for (const auto& f : request.files) {
            fs::AdfsNewFile n{f.path, f.folder, f.data, 0xFFD, stamp};
            const auto comma = n.path.rfind(',');
            const auto slash = n.path.rfind('/');
            if (!f.folder && comma != std::string::npos && n.path.size() - comma == 4 &&
                (slash == std::string::npos || comma > slash)) {
                const std::string hex = n.path.substr(comma + 1);
                if (std::all_of(hex.begin(), hex.end(), [](char c) {
                        /// Tells if a character is a hex digit.
                        return std::isxdigit(static_cast<unsigned char>(c)) != 0;
                    })) {
                    n.file_type = static_cast<u32>(std::stoul(hex, nullptr, 16));
                    n.path.resize(comma);
                }
            }
            files.push_back(std::move(n));
        }
        return fs::make_adfs_image(kKinds[index], request.label.empty() ? "Dub" : request.label, files);
    }

private:
    static constexpr std::array<DiskMakerFormat, 5> kFormats{{
        {"adfs-s", "160 KB, 40 tracks, 1 side (ADFS S)", ".adf"},
        {"adfs-m", "320 KB, 80 tracks, 1 side (ADFS M)", ".adf"},
        {"adfs-l", "640 KB, 80 tracks, 2 sides (ADFS L)", ".adl"},
        {"adfs-d", "800 KB, Archimedes (ADFS D)", ".adf"},
        {"adfs-e", "800 KB, Archimedes new map (ADFS E)", ".adf"},
    }};
};

/// Makes Commodore 1541 D64 images (Commodore 64).
class C64Maker final : public DiskMaker {
public:
    /// Gives "c64".
    std::string_view system() const noexcept override { return "c64"; }
    /// Gives the name of the computer.
    std::string_view title() const noexcept override { return "Commodore 64 (1541)"; }
    /// Gives the 35-track D64 format.
    std::span<const DiskMakerFormat> formats() const noexcept override { return kFormats; }
    /// D64 disks have no folders.
    bool folders() const noexcept override { return false; }
    /// Tells the rules of the names and the types.
    std::string_view file_notes() const noexcept override {
        return "Names have at most 16 characters. The extension .prg, .seq or .usr gives the type and is removed; "
               "other files are PRG. A label NAME,ID gives the disk name and the two-character ID.";
    }

protected:
    /// Converts the files (the extension gives the type) and calls make_d64_image.
    Result<std::vector<u8>> make_format(const DiskMakerFormat&, const DiskMakeRequest& request) const override {
        std::vector<fs::D64NewFile> files;
        for (const auto& f : request.files) {
            auto [name, ext] = split_extension(f.path);
            u8 type = 0x82;
            if (ext == ".seq") {
                type = 0x81;
            } else if (ext == ".usr") {
                type = 0x83;
            } else if (ext != ".prg") {
                name = f.path;
            }
            files.push_back({std::move(name), type, f.data});
        }
        std::string label = request.label.empty() ? std::string("DUB") : request.label;
        std::string id = "DC";
        if (const auto comma = label.rfind(','); comma != std::string::npos) {
            id = label.substr(comma + 1);
            label.resize(comma);
        }
        return fs::make_d64_image(upper(label), upper(id), files);
    }

private:
    static constexpr std::array<DiskMakerFormat, 1> kFormats{{
        {"d64", "170 KB, 35 tracks (1541)", ".d64"},
    }};
};

/// Makes Apple II images with DOS 3.3 or ProDOS.
class Apple2Maker final : public DiskMaker {
public:
    /// Gives "apple2".
    std::string_view system() const noexcept override { return "apple2"; }
    /// Gives the name of the computer.
    std::string_view title() const noexcept override { return "Apple II"; }
    /// Gives DOS 3.3 and ProDOS on 5.25-inch and 3.5-inch disks.
    std::span<const DiskMakerFormat> formats() const noexcept override { return kFormats; }
    /// ProDOS has folders. A folder on a DOS 3.3 disk fails in the core maker.
    bool folders() const noexcept override { return true; }
    /// Tells the rules of the names and the types.
    std::string_view file_notes() const noexcept override {
        return "DOS 3.3: .txt files are text (T), .bas files are Applesoft (A, the length is added), other files are "
               "binary (B, load address 2000h, the address and length are added). ProDOS: names have at most 15 "
               "letters, digits and periods; .txt is TXT, .bas is BAS, .sys is SYS, other files are BIN. The label is "
               "the ProDOS volume name (DUB). Names become capitals.";
    }

protected:
    /// Converts the files (the extension gives the type) and calls make_dos33_image or make_prodos_image.
    Result<std::vector<u8>> make_format(const DiskMakerFormat& format, const DiskMakeRequest& request) const override {
        std::vector<fs::Apple2NewFile> files;
        const bool dos = format.name == "dos33";
        for (const auto& f : request.files) {
            fs::Apple2NewFile n;
            n.path = upper(f.path);
            n.folder = f.folder;
            n.data = f.data;
            const auto ext = split_extension(f.path).second;
            if (dos) {
                if (ext == ".txt") {
                    n.type = 0;
                } else if (ext == ".bas") {
                    n.type = 2;
                    n.data.insert(n.data.begin(),
                                  {static_cast<u8>(f.data.size()), static_cast<u8>(f.data.size() >> 8U)});
                } else {
                    n.type = 4;
                    n.data.insert(n.data.begin(),
                                  {0x00, 0x20, static_cast<u8>(f.data.size()), static_cast<u8>(f.data.size() >> 8U)});
                }
            } else if (ext == ".txt") {
                n.type = 0x04;
            } else if (ext == ".bas") {
                n.type = 0xFC;
                n.aux_type = 0x0801;
            } else if (ext == ".sys") {
                n.type = 0xFF;
                n.aux_type = 0x2000;
            } else {
                n.type = 0x06;
                n.aux_type = 0x2000;
            }
            files.push_back(std::move(n));
        }
        if (dos) {
            return fs::make_dos33_image(254, files);
        }
        const std::string label = upper(request.label.empty() ? std::string_view("DUB") : request.label);
        return fs::make_prodos_image(label, format.name == "prodos-800k" ? 1600 : 280, files, request.date);
    }

private:
    static constexpr std::array<DiskMakerFormat, 3> kFormats{{
        {"dos33", "140 KB 5.25-inch, DOS 3.3 (DOS order)", ".dsk"},
        {"prodos-140k", "140 KB 5.25-inch, ProDOS (ProDOS order)", ".po"},
        {"prodos-800k", "800 KB 3.5-inch, ProDOS", ".po"},
    }};
};

/// Makes CP/M images of the known CP/M formats.
class CpmMaker final : public DiskMaker {
public:
    /// Gives "cpm".
    std::string_view system() const noexcept override { return "cpm"; }
    /// Gives the name of the system.
    std::string_view title() const noexcept override { return "CP/M"; }
    /// Gives the formats of fs::cpm_formats() with short names.
    std::span<const DiskMakerFormat> formats() const noexcept override { return kFormats; }
    /// CP/M disks have no folders.
    bool folders() const noexcept override { return false; }
    /// Tells the rules of the names.
    std::string_view file_notes() const noexcept override {
        return "Names are 8.3 and become capitals. All files are in user area 0. The label is a CP/M 3 disk label "
               "(none when empty). The last record of a file is filled with CTRL-Z.";
    }

protected:
    /// Finds the core format of the short name and calls make_cpm_image.
    Result<std::vector<u8>> make_format(const DiskMakerFormat& format, const DiskMakeRequest& request) const override {
        const auto index = static_cast<usize>(&format - kFormats.data());
        const auto* core = fs::find_cpm_format(kCoreNames[index]);
        if (core == nullptr) {
            return fail(ErrorCode::not_found, "No CP/M format " + std::string(kCoreNames[index]));
        }
        std::vector<fs::CpmNewFile> files;
        for (const auto& f : request.files) {
            files.push_back({0, f.path, false, false, f.data});
        }
        return fs::make_cpm_image(*core, files, request.label);
    }

private:
    static constexpr std::array<DiskMakerFormat, 6> kFormats{{
        {"cpc-data", "180 KB Amstrad CPC data", ".dsk"},
        {"cpc-system", "180 KB Amstrad CPC system", ".dsk"},
        {"pcw-180k", "180 KB Amstrad PCW and Spectrum +3", ".dsk"},
        {"pcw-720k", "720 KB Amstrad PCW", ".dsk"},
        {"pcw16", "1.44 MB Amstrad PCW16", ".dsk"},
        {"ibm-8in", "250 KB IBM 8-inch single density", ".img"},
    }};
    static constexpr std::array<std::string_view, 6> kCoreNames{"Amstrad CPC data",      "Amstrad CPC system",
                                                                "Amstrad PCW 180 KB",    "Amstrad PCW 720 KB",
                                                                "Amstrad PCW16 1.44 MB", "IBM 8-inch single density"};
};

const AmigaMaker kAmiga;
const AcornMaker kAcorn;
const C64Maker kC64;
const Apple2Maker kApple2;
const CpmMaker kCpm;
const std::array<const DiskMaker*, 5> kMakers{&kAmiga, &kAcorn, &kC64, &kApple2, &kCpm};

}  // namespace

/// Looks for the name in formats().
const DiskMakerFormat* DiskMaker::find_format(std::string_view name) const noexcept {
    for (const auto& f : formats()) {
        if (same_text(f.name, name)) {
            return &f;
        }
    }
    return nullptr;
}

/// Finds the format, checks the folders, sets the date and calls make_format.
Result<std::vector<u8>> DiskMaker::make(const DiskMakeRequest& request) const {
    const DiskMakerFormat* format = request.format.empty() ? formats().data() : find_format(request.format);
    if (format == nullptr) {
        return fail(ErrorCode::not_found, std::string(title()) + " has no format " + request.format);
    }
    if (!folders()) {
        for (const auto& f : request.files) {
            if (f.folder || f.path.find('/') != std::string::npos) {
                return fail(ErrorCode::invalid_argument, std::string(title()) + " disks have no folders: " + f.path);
            }
        }
    }
    if (request.date.valid()) {
        return make_format(*format, request);
    }
    DiskMakeRequest dated = request;
    dated.date = fs::now_local();
    return make_format(*format, dated);
}

/// Gives the table.
std::span<const DiskMaker* const> disk_makers() noexcept {
    return kMakers;
}

/// Looks for the name in the table.
const DiskMaker* find_disk_maker(std::string_view system) noexcept {
    for (const auto* m : kMakers) {
        if (same_text(m->system(), system)) {
            return m;
        }
    }
    return nullptr;
}

/// Adds each source with gather_one.
Result<std::vector<DiskMakerFile>> gather_disk_files(std::span<const std::filesystem::path> sources, bool folders) {
    std::vector<DiskMakerFile> out;
    for (const auto& source : sources) {
        if (auto r = gather_one(source, {}, folders, true, out); !r.ok()) {
            return r.error();
        }
    }
    return out;
}

/// Makes the bytes, then writes them.
Result<void> make_disk_image_file(const DiskMaker& maker, const DiskMakeRequest& request,
                                  const std::filesystem::path& file, bool overwrite) {
    std::error_code ec;
    if (!overwrite && std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::conflict, path_to_utf8(file) + " is there already");
    }
    auto bytes = maker.make(request);
    if (!bytes.ok()) {
        return bytes.error();
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.value().data()), static_cast<std::streamsize>(bytes.value().size()));
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    return {};
}

}  // namespace dc::dub
