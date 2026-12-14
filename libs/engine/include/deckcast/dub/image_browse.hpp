// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The image browser: opens the file system of a disc image of each container that core reads (ISO, BIN/CUE,
/// CloneCD, Alcohol, Nero, DiscJuggler, Toast, CDR, DMG and EnCase E01 and Ex01), lists its folders and extracts
/// files and folders. It reads UDF, ISO 9660, Joliet, Rock Ridge and HFS, and the files of EnCase logical evidence
/// (L01, Lx01). On a disc with more than one session it opens the last session that
/// has a data track, because that session holds the files of the earlier sessions too. The browser never changes the
/// image. Run the extract on a worker thread. open_drive_browser() does the same for the disc in a drive.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::cd {
class Drive;
}  // namespace dc::cd

namespace dc::fs {
class BlockSource;
class IsoVolume;
class UdfVolume;
}  // namespace dc::fs

namespace dc::dub {

/// The file systems that the browser reads.
enum class BrowseFileSystem {
    iso9660,     ///< ISO 9660 names (8.3 or level 2 and 3 names in upper case).
    joliet,      ///< The Joliet names (Unicode, up to 64 characters) of an ISO 9660 volume.
    rock_ridge,  ///< The Rock Ridge names, modes and symbolic links of an ISO 9660 volume.
    udf,         ///< UDF 1.02 to 2.60.
    hfs,         ///< HFS (Mac OS Standard), alone or on a hybrid Mac and PC disc.
    logical,     ///< The files and folders of EnCase logical evidence (L01, Lx01).
};

/// Gives the name of a file system, for example "Rock Ridge".
[[nodiscard]] const char* to_string(BrowseFileSystem file_system) noexcept;

/// The options of open_image_browser().
struct BrowseOptions {
    std::optional<int> session;  ///< The session to open (1 for the first). Empty opens the last data session.
    bool prefer_iso{false};      ///< Open ISO 9660 (with Joliet or Rock Ridge) when the volume also has UDF.
    bool prefer_hfs{false};      ///< Open HFS when the volume also has ISO 9660 or UDF (a hybrid Mac and PC disc).
    std::string password;        ///< The password of an encrypted image (DMG). Empty for other images.
};

/// The facts of an open file system.
struct BrowseInfo {
    fs::ImageFormat format{fs::ImageFormat::unknown};         ///< The container of the image.
    BrowseFileSystem file_system{BrowseFileSystem::iso9660};  ///< The file system that the browser reads.
    std::string label;                                        ///< The volume label.
    int session{1};                                           ///< The session of the file system.
    int sessions{1};                                          ///< The sessions of the image.
    int track{1};                                             ///< The data track of the file system.
    u64 blocks{0};                                            ///< The size of the volume in 2048-byte blocks.
    bool has_udf{false};                                      ///< The volume has UDF.
    bool has_iso{false};                                      ///< The volume has ISO 9660.
    bool has_hfs{false};                                      ///< The volume has HFS.
    bool disc{false};  ///< The file system is on a disc in a drive, not in an image file.
    /// The track layout was made from the sectors of a container whose descriptor dc_fs does not read
    /// (fs::DiscLayout::estimated).
    bool estimated{false};
};

/// The data track to open with open_source_browser(). The sector numbers are absolute (LBA).
struct BrowseTrack {
    int session{1};    ///< The session of the track.
    int sessions{1};   ///< The sessions of the disc.
    int track{1};      ///< The number of the track.
    u64 start{0};      ///< The first sector of the track.
    u64 end{0};        ///< The sector after the last sector that the volume can use.
    bool disc{false};  ///< The source is a disc in a drive (BrowseInfo::disc).
};

/// One entry of a folder.
struct BrowseEntry {
    std::string name;       ///< The name in UTF-8.
    bool folder{false};     ///< True for a folder.
    bool hidden{false};     ///< The writer asked to hide the entry.
    u64 size{0};            ///< The size in bytes of a file.
    fs::DateTime modified;  ///< The modification date, when the file system has it.
    std::string link;       ///< The target of a symbolic link (Rock Ridge), or empty.
    u32 mode{0};            ///< The POSIX mode (Rock Ridge), or 0.
};

/// The result of an extract.
struct ExtractReport {
    u64 files{0};                     ///< The files written.
    u64 folders{0};                   ///< The folders made.
    u64 links{0};                     ///< The symbolic links written as small text files (see extract()).
    u64 bytes{0};                     ///< The bytes of the files written.
    std::vector<std::string> failed;  ///< The paths that could not be read or written, with the reason.
};

/// The progress of an extract: the bytes done, the bytes of all files, and the path of the current file.
using ExtractProgress = std::function<void(u64 done, u64 total, const std::string& path)>;

/// An open file system of a disc image. It keeps the image open. Use one browser from one thread at a time.
class ImageBrowser {
public:
    /// Closes the image.
    ~ImageBrowser();
    ImageBrowser(const ImageBrowser&) = delete;
    ImageBrowser& operator=(const ImageBrowser&) = delete;

    /// Gives the facts of the file system.
    [[nodiscard]] const BrowseInfo& info() const noexcept { return info_; }

    /// Lists a folder from its path, for example "/" or "/PHOTOS/2026". Folders come first, then files, each by
    /// name. The list has no "." and ".." entries.
    [[nodiscard]] Result<std::vector<BrowseEntry>> list(std::string_view path);

    /// Gives the entry of a path. "/" gives the root folder.
    [[nodiscard]] Result<BrowseEntry> stat(std::string_view path);

    /// Writes a file or a folder (with all that it holds) into the folder to. The folder is made when it does not
    /// exist. A file that exists is replaced. A symbolic link becomes a small file that holds its target, because
    /// not each system can make links. An entry that fails goes into the report, and the extract goes on; a write
    /// error of the destination stops it. A cancel stops it with ErrorCode::conflict.
    [[nodiscard]] Result<ExtractReport> extract(std::string_view path, const std::filesystem::path& to,
                                                const ExtractProgress& progress = {},
                                                const std::atomic<bool>* cancel = nullptr);

    /// Reads bytes of a file from a byte offset. The read stops at the end of the file; the result is the number
    /// of bytes read.
    [[nodiscard]] Result<usize> read(std::string_view path, u64 offset, std::span<u8> out);

private:
    /// Lets open_image_browser() fill the browser.
    friend Result<std::unique_ptr<ImageBrowser>> open_image_browser(const std::filesystem::path& image,
                                                                    const BrowseOptions& options);
    /// Lets open_source_browser() fill the browser.
    friend Result<std::unique_ptr<ImageBrowser>> open_source_browser(std::unique_ptr<fs::BlockSource> source,
                                                                     const BrowseTrack& track,
                                                                     const BrowseOptions& options);
    /// Lets open_drive_browser() fill the browser.
    friend Result<std::unique_ptr<ImageBrowser>> open_drive_browser(std::unique_ptr<cd::Drive> drive,
                                                                    const BrowseOptions& options);
    struct Volume;

    /// Makes an empty browser; the open functions fill it.
    ImageBrowser();

    /// Opens UDF, ISO 9660 or HFS on source_ for the data track that starts at sector start (absolute).
    [[nodiscard]] Result<void> open_volume(u64 start, const BrowseOptions& options);

    /// Opens the files and folders of logical evidence (L01, Lx01). The browser has no source_ then.
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_logical_browser(const std::filesystem::path& image);

    /// Opens the HFS volume of source_.
    [[nodiscard]] Result<void> open_hfs_volume();

    /// Finds the entry of a path in the open volume.
    [[nodiscard]] Result<fs::Entry> find(std::string_view path);

    /// Lists a folder entry of the open volume.
    [[nodiscard]] Result<std::vector<fs::Entry>> list_entry(const fs::Entry& folder);

    /// Reads bytes of a file entry of the open volume.
    [[nodiscard]] Result<usize> read_entry(const fs::Entry& file, u64 offset, std::span<u8> out);

    BrowseInfo info_;
    std::unique_ptr<cd::Drive> drive_;  // Before source_: a drive source reads through it until the end.
    std::unique_ptr<fs::DiscImage> image_;
    std::unique_ptr<fs::BlockSource> source_;
    std::unique_ptr<Volume> volume_;
};

/// Opens the file system of a disc image. It fails with not_found when the image has no data track, and with
/// unsupported when the data track has no file system that the browser reads (for example HFS).
[[nodiscard]] Result<std::unique_ptr<ImageBrowser>> open_image_browser(const std::filesystem::path& image,
                                                                       const BrowseOptions& options = {});

/// Opens the file system of a data track on a source of 2048-byte sectors, where block N is sector (LBA) N. The
/// browser keeps the source. The tests and the demo drive of the window use it.
[[nodiscard]] Result<std::unique_ptr<ImageBrowser>> open_source_browser(std::unique_ptr<fs::BlockSource> source,
                                                                        const BrowseTrack& track,
                                                                        const BrowseOptions& options = {});

/// Opens the file system of the disc in a drive (CD, DVD or BD). The browser keeps the drive. It reads the full TOC
/// when the drive gives it (all sessions); otherwise it reads the session information (READ TOC format 1) and opens
/// the last session. It fails with not_found for a blank disc or a disc with no data track, and with unsupported for
/// a session other than the last when the drive gives no full TOC.
[[nodiscard]] Result<std::unique_ptr<ImageBrowser>> open_drive_browser(std::unique_ptr<cd::Drive> drive,
                                                                       const BrowseOptions& options = {});

/// Gives a name of an image that is safe as one part of a path on this system: "." and ".." and an empty name become
/// "_", and the characters "/", "\\", ":", "*", "?", "\"", "<", ">", "|" and the control characters become "_". An
/// image can hold such names (damaged or hostile images), and the extract must not write outside its folder.
[[nodiscard]] std::string safe_file_name(std::string_view name);

}  // namespace dc::dub
